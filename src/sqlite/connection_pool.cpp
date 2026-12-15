#include <sqlite/connection_pool.hpp>

#include <sqlite/database_exception.hpp>
#include <sqlite/private/private_accessor.hpp>

#include <sqlite3.h>


namespace sqlite {
inline namespace v2 {

    struct connection_pool::pool_state {
        connection_factory factory;
        std::size_t capacity = 0;
        std::size_t created  = 0;
        mutable std::mutex mutex;
        std::condition_variable cv;
        std::vector<std::shared_ptr<connection>> idle;

        void release(std::shared_ptr<connection> conn) {
            std::lock_guard<std::mutex> lock(mutex);
            idle.push_back(std::move(conn));
            cv.notify_one();
        }

        // Gives up the slot of a connection that was dropped instead of returned, so
        // a waiting caller can create a replacement.
        void forget_one() {
            std::lock_guard<std::mutex> lock(mutex);
            --created;
            cv.notify_one();
        }
    };

    namespace {
        // Brings a returned connection back to a clean state: a transaction the
        // borrower left open is rolled back, so it can never leak into (and be
        // committed by) the next borrower. Returns false when the connection cannot
        // be made clean and must be dropped instead of reused.
        bool reset_for_reuse(connection &conn) noexcept {
            sqlite3 *db = private_accessor::get_handle(conn);
            if (db == nullptr) {
                return false;
            }
            if (sqlite3_get_autocommit(db) == 0) {
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            }
            return sqlite3_get_autocommit(db) != 0;
        }
    } // namespace

    // The lease's shared state doubles as the keep-alive token the leased
    // connection retains: statement handles created while the lease is alive
    // keep a strong reference to it, so its destructor - and with it the
    // return of the connection to the pool - runs only after the public
    // lease and every dependent statement or result released it.
    struct connection_pool::lease::shared_state {
        std::weak_ptr<pool_state> pool;
        std::shared_ptr<connection> resource;

        ~shared_state() {
            if (!resource) {
                return;
            }
            auto state = pool.lock();
            if (!state) {
                return; // The pool is gone; the connection simply closes.
            }
            // No lease, alias, statement, or result refers to the connection any more,
            // so it can be cleaned up without holding the pool mutex.
            if (reset_for_reuse(*resource)) {
                state->release(std::move(resource));
            } else {
                resource.reset();
                state->forget_one();
            }
        }
    };

    connection_pool::lease::lease(connection_pool *pool, std::shared_ptr<connection> conn) {
        if (pool && conn) {
            state_           = std::make_shared<shared_state>();
            state_->pool     = pool->state_;
            state_->resource = std::move(conn);
            connection_      = std::shared_ptr<connection>(state_, state_->resource.get());
            private_accessor::set_keep_alive(*state_->resource, state_);
        }
    }

    connection_pool::lease::lease(lease &&other) noexcept = default;

    connection_pool::lease &connection_pool::lease::operator=(lease &&other) noexcept {
        if (this != &other) {
            release();
            state_      = std::move(other.state_);
            connection_ = std::move(other.connection_);
        }
        return *this;
    }

    connection_pool::lease::~lease() {
        release();
    }

    void connection_pool::lease::release() {
        connection_.reset();
        state_.reset();
    }

    connection &connection_pool::lease::operator*() const {
        return *get();
    }

    connection *connection_pool::lease::operator->() const {
        return get();
    }

    connection *connection_pool::lease::get() const {
        if (!connection_) {
            throw database_exception("connection_pool::lease does not hold a connection");
        }
        return connection_.get();
    }

    std::shared_ptr<connection> connection_pool::lease::shared() const {
        return connection_;
    }

    connection_pool::connection_pool(std::size_t capacity, connection_factory factory) :
        state_(std::make_shared<pool_state>()) {
        if (capacity == 0) {
            throw database_exception("connection_pool capacity must be greater than zero");
        }
        if (!factory) {
            throw database_exception("connection_pool requires a valid factory");
        }
        state_->factory  = std::move(factory);
        state_->capacity = capacity;
    }

    connection_pool::connection_factory
    connection_pool::make_factory(std::string db, open_mode mode, filesystem_adapter_ptr fs) {
        return [db = std::move(db), mode, fs = std::move(fs)]() mutable {
            if (fs) {
                return std::make_shared<connection>(db, mode, fs);
            }
            return std::make_shared<connection>(db, mode);
        };
    }

    connection_pool::lease connection_pool::acquire() {
        return acquire_until(std::nullopt);
    }

    connection_pool::lease connection_pool::try_acquire() {
        return acquire_until(std::chrono::steady_clock::now());
    }

    connection_pool::lease connection_pool::try_acquire_for(std::chrono::milliseconds timeout) {
        using clock = std::chrono::steady_clock;
        auto now    = clock::now();
        if (timeout <= std::chrono::milliseconds::zero()) {
            return acquire_until(now);
        }
        // now + timeout must not overflow the clock's representation; a timeout that
        // reaches beyond the clock's range is a wait without a deadline.
        auto representable =
            std::chrono::duration_cast<std::chrono::milliseconds>(clock::time_point::max() - now);
        if (timeout >= representable) {
            return acquire_until(std::nullopt);
        }
        return acquire_until(now + std::chrono::duration_cast<clock::duration>(timeout));
    }

    connection_pool::lease
    connection_pool::acquire_until(std::optional<std::chrono::steady_clock::time_point> deadline) {
        std::shared_ptr<connection> conn;
        bool needs_creation = false;
        auto state          = state_;

        {
            std::unique_lock<std::mutex> lock(state->mutex);
            while (true) {
                if (!state->idle.empty()) {
                    conn = std::move(state->idle.back());
                    state->idle.pop_back();
                    break;
                }
                if (state->created < state->capacity) {
                    ++state->created;
                    needs_creation = true;
                    break;
                }
                if (!deadline) {
                    state->cv.wait(lock);
                } else if (state->cv.wait_until(lock, *deadline) == std::cv_status::timeout &&
                           state->idle.empty() && state->created >= state->capacity) {
                    return lease();
                }
            }
        }

        if (needs_creation) {
            try {
                conn = state->factory();
                if (!conn) {
                    throw database_exception("connection_pool factory returned no connection");
                }
            } catch (...) {
                state->forget_one();
                throw;
            }
        }

        return lease(this, std::move(conn));
    }

    void connection_pool::release(std::shared_ptr<connection> conn) {
        state_->release(std::move(conn));
    }

    std::size_t connection_pool::capacity() const {
        return state_->capacity;
    }

    std::size_t connection_pool::idle_count() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->idle.size();
    }

    std::size_t connection_pool::created_count() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->created;
    }

} // namespace v2
} // namespace sqlite
