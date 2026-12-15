/*##############################################################################
 VSQLite++ - virtuosic bytes SQLite3 C++ wrapper

 Copyright (c) 2024
 All rights reserved.

 Redistribution and use in source and binary forms, with or without modification,
 are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
 * Neither the name of virtuosic bytes nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 POSSIBILITY OF SUCH DAMAGE.

##############################################################################*/
#ifndef GUARD_SQLITE_CONNECTION_POOL_HPP_INCLUDED
#define GUARD_SQLITE_CONNECTION_POOL_HPP_INCLUDED

#include <condition_variable>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <sqlite/connection.hpp>

/**
 * @file sqlite/connection_pool.hpp
 * @brief Cooperative pool that multiplexes a bounded number of `sqlite::connection` instances.
 *
 * The pool hands out scoped leases that automatically return the connection to the pool when
 * destroyed, allowing applications to share a small set of connections across many callers.
 * Statements, results, sessions, and backups created from a leased connection retain the lease
 * internally, so the connection returns to the pool only after the lease and every dependent
 * operation finished.
 *
 * A connection is used by one thread at a time: the pool never hands a connection to a second
 * caller while a lease, an alias from lease::shared(), or a dependent statement, result,
 * session, or backup still refers to it. Before a returned connection becomes available again, a
 * transaction the borrower left open is rolled back; a connection that cannot be rolled back is
 * closed and replaced.
 */
namespace sqlite {
inline namespace v2 {

    /// Thread-safe pool for leasing reusable SQLite connections.
    class connection_pool {
        struct pool_state;

    public:
        using connection_factory = std::function<std::shared_ptr<connection>()>;

        /// Scoped handle returned by @ref connection_pool::acquire that returns the connection on
        /// destruction. A default-constructed or moved-from lease is empty.
        class lease {
        public:
            lease() = default;
            /// Wraps @p conn so that it returns to @p pool once the lease and every dependent is
            /// gone. Normally created by connection_pool::acquire(); an empty lease results if
            /// either argument is null.
            lease(connection_pool *pool, std::shared_ptr<connection> conn);
            lease(lease &&other) noexcept;
            lease &operator=(lease &&other) noexcept;
            lease(lease const &)            = delete;
            lease &operator=(lease const &) = delete;
            ~lease();

            /// Returns the leased connection. \throws database_exception if the lease is empty.
            connection &operator*() const;
            /// Returns the leased connection. \throws database_exception if the lease is empty.
            connection *operator->() const;
            /// Returns the leased connection. \throws database_exception if the lease is empty.
            connection *get() const;
            /// Returns a shared alias that keeps the connection leased until the alias and the
            /// lease are both gone; empty for an empty lease.
            std::shared_ptr<connection> shared() const;

            /// \c true if the lease holds a connection.
            bool valid() const noexcept {
                return connection_ != nullptr;
            }
            explicit operator bool() const noexcept {
                return valid();
            }

        private:
            struct shared_state;
            void release();
            std::shared_ptr<shared_state> state_;
            std::shared_ptr<connection> connection_;
        };

        /**
         * @brief Constructs a pool with a maximum @p capacity and a @p factory used to create new
         * connections.
         *
         * Connections are created lazily, on demand, by the thread that acquires them.
         * \throws database_exception if @p capacity is zero or @p factory is empty.
         */
        connection_pool(std::size_t capacity, connection_factory factory);

        /**
         * @brief Helper that captures the parameters for creating connections inside a pool
         * factory.
         */
        static connection_factory make_factory(std::string db,
                                               open_mode mode = open_mode::open_or_create,
                                               filesystem_adapter_ptr fs = {});

        /**
         * @brief Blocks until a connection is available and returns a scoped lease.
         *
         * An idle connection is reused when there is one; otherwise a new connection is created
         * with the factory while fewer than capacity() exist, and the call waits otherwise.
         * \throws database_exception if the factory returns no connection; any exception the
         * factory throws is propagated. Either way the slot stays available for a later attempt.
         */
        lease acquire();

        /**
         * @brief Like acquire(), but returns an empty lease instead of waiting when every
         * connection is in use.
         */
        lease try_acquire();

        /**
         * @brief Like acquire(), but waits at most @p timeout for a connection and returns an
         * empty lease if none became available in time. A zero or negative timeout behaves
         * like try_acquire(); a timeout beyond the range of std::chrono::steady_clock (such as
         * std::chrono::milliseconds::max()) waits like acquire().
         */
        lease try_acquire_for(std::chrono::milliseconds timeout);

        /// Maximum number of concurrent connections the pool will create.
        std::size_t capacity() const;

        /// Number of idle connections currently waiting in the pool.
        std::size_t idle_count() const;

        /// Number of connections that have been created so far.
        std::size_t created_count() const;

    private:
        friend class lease;
        void release(std::shared_ptr<connection> conn);
        lease acquire_until(std::optional<std::chrono::steady_clock::time_point> deadline);

        std::shared_ptr<pool_state> state_;
    };

} // namespace v2
} // namespace sqlite

#endif
