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
#ifndef GUARD_SQLITE_STATEMENT_CACHE_HPP_INCLUDED
#define GUARD_SQLITE_STATEMENT_CACHE_HPP_INCLUDED

#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

struct sqlite3;
struct sqlite3_stmt;

/**
 * @file sqlite/statement_cache.hpp
 * @brief Per-connection LRU cache for prepared statements.
 *
 * Keeping commonly used statements around avoids parse/prepare overhead and honors SQLite's
 * recommendation to reuse `sqlite3_stmt*` objects whenever possible. Every connection owns one
 * cache; `sqlite::command`, `sqlite::query`, `sqlite::execute`, and
 * `sqlite::prepared_statement` check statements out of it and return them when their last
 * owner is destroyed.
 */
namespace sqlite {
inline namespace v2 {
    struct connection;

    /// Configuration knobs for the built-in LRU statement cache.
    struct statement_cache_config {
        std::size_t capacity = 32;   ///< Maximum number of idle statements kept for reuse.
        bool enabled         = true; ///< When false, returned statements are finalized.
    };

    /// Signature of the hook that receives diagnostics when `sqlite3_reset` reports an
    /// error for a statement that is being returned to the cache. The hook receives the
    /// error text describing the statement's last evaluation, is invoked without the cache
    /// lock held, and must not throw (exceptions escaping it are ignored).
    using statement_cache_error_hook = std::function<void(std::string)>;

    /** \brief Tracks idle prepared statements by SQL text and hands them out on demand.
     *
     * Invariant: every statement stored in the cache is inactive (it reports false through
     * `sqlite3_stmt_busy()`), holds no bound parameter values, and keeps no read or write
     * transaction open. Statements are checked out exclusively: a statement handed out by
     * acquire() is no longer tracked by the cache until release() returns it.
     *
     * Thread safety: all member functions may be called concurrently. The internal mutex
     * only protects the cache bookkeeping; it is never held while SQLite itself is called,
     * so it cannot take part in a lock-order inversion with the connection mutex that SQLite
     * holds while it runs callbacks (user-defined functions, hooks).
     */
    class statement_cache {
    public:
        explicit statement_cache(statement_cache_config cfg = {});

        statement_cache(statement_cache const &)            = delete;
        statement_cache &operator=(statement_cache const &) = delete;

        /// Checks out the idle statement prepared for @p sql on @p db, or returns null when
        /// none is cached (or the cache is disabled). The statement is removed from the
        /// cache; return it through release() when the execution is over.
        sqlite3_stmt *acquire(sqlite3 *db, std::string_view sql);

        /** \brief Returns a statement to the cache.
         *
         * The statement is reset and its bindings are cleared before it is retained, so it
         * releases any locks it still held and reports inactive through
         * `sqlite3_stmt_busy()`. When `sqlite3_reset` reports the error of the statement's
         * last evaluation, the statement has still been rewound and stays eligible for
         * reuse; the error text is delivered to the error hook (if any) because a
         * destructor path cannot throw it.
         *
         * This path is noexcept because it runs from the destruction of a statement's final
         * owner: whenever the statement cannot be retained (cache disabled, duplicate SQL
         * text, or a bookkeeping allocation failure) it is finalized instead of stored.
         * When the cache is full, the least recently used statement is finalized.
         */
        void release(std::string_view sql, sqlite3_stmt *stmt) noexcept;

        /// Finalizes every idle statement. Statements currently checked out are unaffected
        /// and may be returned later.
        void clear(sqlite3 *db) noexcept;

        /// Finalizes every idle statement and installs @p cfg. Statements checked out while
        /// the cache is reconfigured are judged by the new configuration when they return.
        void reset(statement_cache_config cfg) noexcept;

        /// Returns the active configuration.
        statement_cache_config config() const;

        /// Installs the hook notified when `sqlite3_reset` reports an error for a returned
        /// statement. Without a hook such errors are ignored: the wrapper already raised the
        /// error to the caller when the failing evaluation ran.
        void set_error_hook(statement_cache_error_hook hook);

    private:
        struct entry {
            std::string sql;
            sqlite3_stmt *stmt = nullptr;
        };

        using lru_list = std::list<entry>;
        using iterator = lru_list::iterator;

        /// Heterogeneous hashing, so lookups by std::string_view do not allocate.
        struct sql_hash {
            using is_transparent = void;
            std::size_t operator()(std::string_view sql) const noexcept {
                return std::hash<std::string_view>{}(sql);
            }
        };

        statement_cache_config config_; ///< guarded by mutex_
        lru_list lru_;                  ///< guarded by mutex_
        std::unordered_map<std::string, iterator, sql_hash, std::equal_to<>>
            map_;                               ///< guarded by mutex_
        statement_cache_error_hook error_hook_; ///< guarded by mutex_
        mutable std::mutex mutex_;
    };
} // namespace v2
} // namespace sqlite

#endif // GUARD_SQLITE_STATEMENT_CACHE_HPP_INCLUDED
