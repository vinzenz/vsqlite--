/*##############################################################################
 VSQLite++ - virtuosic bytes SQLite3 C++ wrapper

 Copyright (c) 2006-2024 Vinzenz Feenstra
                         and contributors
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
#include <sqlite/statement_cache.hpp>

#include <sqlite/private/statement_cache_seam.hpp>
#include <sqlite3.h>

#include <atomic>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {
// Composes the text handed to the error hook when a returned statement reports an
// error while it is reset. The error describes the statement's last evaluation,
// which sqlite3_reset reports again while rewinding it.
std::string describe_reset_failure(sqlite3_stmt *stmt, int error_code, std::string_view sql) {
    sqlite3 *db         = sqlite3_db_handle(stmt);
    std::string message = "sqlite3_reset failed with error ";
    message += std::to_string(error_code);
    if (db != nullptr) {
        message += " (";
        message += sqlite3_errmsg(db);
        message += ')';
    }
    message += " while returning: ";
    message.append(sql);
    return message;
}

// The hook is plain diagnostics: it must never turn a cache return into a
// failure, so exceptions escaping it are swallowed.
void report_reset_failure(sqlite::statement_cache_error_hook const &hook,
                          std::string message) noexcept {
    try {
        hook(std::move(message));
    } catch (...) { // NOLINT(bugprone-empty-catch): diagnostics must not fail a return
    }
}

// Finalizes statements that were detached from the bookkeeping while the cache
// lock was held. SQLite takes the connection mutex inside sqlite3_finalize, so
// this always runs after the cache lock has been released.
void finalize_all(std::vector<sqlite3_stmt *> const &statements) noexcept {
    for (sqlite3_stmt *stmt : statements) {
        sqlite3_finalize(stmt);
    }
}
} // namespace

namespace sqlite {
inline namespace v2 {
    namespace statement_cache_seam {
        namespace {
            // Atomic because every statement return on every thread consults the slot.
            std::atomic<insertion_failure> pending{insertion_failure::none};
        } // namespace

        void fail_next_insertion(insertion_failure point) {
            pending.store(point, std::memory_order_relaxed);
        }

        insertion_failure take_pending_insertion_failure() {
            // Fast path: only write to the shared slot when a failure is armed, so
            // returns on unrelated connections do not contend for one cache line.
            if (pending.load(std::memory_order_relaxed) == insertion_failure::none) {
                return insertion_failure::none;
            }
            return pending.exchange(insertion_failure::none, std::memory_order_relaxed);
        }
    } // namespace statement_cache_seam

    statement_cache::statement_cache(statement_cache_config cfg) : config_(cfg) {}

    sqlite3_stmt *statement_cache::acquire(sqlite3 *db, std::string_view sql) {
        sqlite3_stmt *stmt = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!config_.enabled || config_.capacity == 0) {
                return nullptr;
            }
            auto it = map_.find(sql);
            if (it == map_.end()) {
                return nullptr;
            }
            stmt = it->second->stmt;
            lru_.erase(it->second);
            map_.erase(it);
        }
        // Stored statements were reset and cleared when they were returned, so they
        // can be handed out as they are. A cache belongs to exactly one connection;
        // the owner check only guards against misuse of the cache object itself.
        if (sqlite3_db_handle(stmt) != db) {
            sqlite3_finalize(stmt);
            return nullptr;
        }
        return stmt;
    }

    void statement_cache::release(std::string_view sql, sqlite3_stmt *stmt) noexcept {
        if (stmt == nullptr) {
            return;
        }
        statement_cache_seam::insertion_failure const injected =
            statement_cache_seam::take_pending_insertion_failure();

        // The returning thread owns the checked-out statement exclusively, so it is
        // rewound outside the cache lock: SQLite takes the connection mutex here, and
        // the cache lock must never be held while it does (see the class comment).
        //
        // A statement parked at SQLITE_ROW keeps its implicit read transaction open
        // and would block writers on other connections; resetting it releases those
        // locks. When the last evaluation failed, sqlite3_reset reports that error
        // again but still rewinds the statement, so it stays eligible for reuse.
        int const reset_result = sqlite3_reset(stmt);
        std::string reset_error;
        if (reset_result != SQLITE_OK) {
            try {
                reset_error = describe_reset_failure(stmt, reset_result, sql);
            } catch (...) { // NOLINT(bugprone-empty-catch): report without details
            }
        }
        sqlite3_clear_bindings(stmt);
        bool const reusable = sqlite3_stmt_busy(stmt) == 0;

        sqlite3_stmt *discard = stmt; // finalized below unless the cache retains it
        sqlite3_stmt *evicted = nullptr;
        statement_cache_error_hook hook;
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            if (reset_result != SQLITE_OK && error_hook_) {
                hook = error_hook_; // copied under the lock, invoked after it
            }
            bool const retain = reusable && config_.enabled && config_.capacity != 0 &&
                                map_.find(sql) == map_.end(); // a duplicate is discarded
            if (retain) {
                if (lru_.size() >= config_.capacity) {
                    auto &back = lru_.back();
                    evicted    = back.stmt;
                    map_.erase(back.sql);
                    lru_.pop_back();
                }
                if (injected == statement_cache_seam::insertion_failure::before_bookkeeping) {
                    // Test seam: behaves like a map allocation failure below.
                    throw std::bad_alloc();
                }
                // Insert the map node first so a failed list insertion can be rolled
                // back: on any allocation failure the statement is finalized, never
                // cached-but-unreachable or owned twice.
                auto [it, inserted] = map_.emplace(std::string(sql), lru_.end());
                if (inserted) {
                    try {
                        if (injected == statement_cache_seam::insertion_failure::before_retain) {
                            // Test seam: behaves like a list allocation failure.
                            throw std::bad_alloc();
                        }
                        lru_.push_front(entry{it->first, stmt});
                    } catch (...) {
                        map_.erase(it);
                        throw;
                    }
                    it->second = lru_.begin();
                    discard    = nullptr;
                }
            }
        } catch (...) { // NOLINT(bugprone-empty-catch): handled by finalizing below
            // Cache bookkeeping ran out of memory; the statement is finalized below
            // instead of leaking or propagating the failure out of a destructor.
        }
        if (evicted != nullptr) {
            sqlite3_finalize(evicted);
        }
        if (discard != nullptr) {
            sqlite3_finalize(discard);
        }
        if (hook) {
            report_reset_failure(hook, std::move(reset_error));
        }
    }

    void statement_cache::set_error_hook(statement_cache_error_hook hook) {
        std::lock_guard<std::mutex> lock(mutex_);
        error_hook_ = std::move(hook);
    }

    statement_cache_config statement_cache::config() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return config_;
    }

    void statement_cache::clear(sqlite3 *) {
        std::vector<sqlite3_stmt *> idle;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            idle.reserve(lru_.size());
            for (auto &node : lru_) {
                idle.push_back(node.stmt);
            }
            lru_.clear();
            map_.clear();
        }
        finalize_all(idle);
    }

    void statement_cache::reset(statement_cache_config cfg) {
        std::vector<sqlite3_stmt *> idle;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            idle.reserve(lru_.size());
            for (auto &node : lru_) {
                idle.push_back(node.stmt);
            }
            lru_.clear();
            map_.clear();
            config_ = cfg;
        }
        finalize_all(idle);
    }
} // namespace v2
} // namespace sqlite
