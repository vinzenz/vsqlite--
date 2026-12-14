/*##############################################################################
 VSQLite++ - virtuosic bytes SQLite3 C++ wrapper

 Copyright (c) 2006-2014 Vinzenz Feenstra vinzenz.feenstra@gmail.com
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

#include <array>
#include <cctype>
#include <sqlite/database_exception.hpp>
#include <sqlite/command.hpp>
#include <sqlite/detail/conversion.hpp>
#include <sqlite/private/private_accessor.hpp>
#include <sqlite3.h>

namespace sqlite {
inline namespace v2 {

    null_type nil = null_type();

    namespace {
        std::string_view trim_left(std::string const &sql) {
            auto view = std::string_view(sql);
            auto pos  = view.find_first_not_of(" \t\r\n");
            if (pos == std::string_view::npos) {
                return {};
            }
            view.remove_prefix(pos);
            return view;
        }

        std::string first_token_upper(std::string const &sql) {
            auto view = trim_left(sql);
            std::string token;
            for (char ch : view) {
                if (std::isspace(static_cast<unsigned char>(ch)) || ch == ';' || ch == '(') {
                    break;
                }
                token.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
            }
            return token;
        }

        bool is_schema_changing_statement(std::string const &sql) {
            static constexpr std::array<const char *, 5> keywords = {"ATTACH", "DETACH", "CREATE",
                                                                     "DROP", "ALTER"};
            auto token                                            = first_token_upper(sql);
            if (token.empty()) {
                return false;
            }
            for (auto keyword : keywords) {
                if (token == keyword) {
                    return true;
                }
            }
            return false;
        }
    } // namespace

    command::command(connection &con, std::string const &sql) :
        m_con(con), m_sql(sql), stmt(0), last_arg_idx(0) {
        private_accessor::acccess_check(con);
        prepare();
    }

    struct command::statement_handle {
        statement_handle(std::shared_ptr<connection_state> owner_state,
                         std::shared_ptr<void> lease_keep_alive, std::string sql_text,
                         sqlite3_stmt *statement, bool should_cache) :
            state(std::move(owner_state)), keep_alive(std::move(lease_keep_alive)),
            sql(std::move(sql_text)), stmt(statement), cacheable(should_cache) {
            state->live_statements.fetch_add(1, std::memory_order_relaxed);
        }

        statement_handle(statement_handle const &)            = delete;
        statement_handle &operator=(statement_handle const &) = delete;
        statement_handle(statement_handle &&)                 = delete;
        statement_handle &operator=(statement_handle &&)      = delete;

        // Retaining the shared connection_state lets a result outlive both
        // its query object and the connection facade: the native handle, the
        // statement cache, and the filesystem adapter stay alive until the
        // last dependent is destroyed. keep_alive retains a pooled
        // connection's lease token for the same duration, so the connection
        // returns to its pool only after this handle is gone.
        std::shared_ptr<connection_state> state;
        std::shared_ptr<void> keep_alive;
        std::string sql;
        sqlite3_stmt *stmt = nullptr;
        bool cacheable     = false;

        ~statement_handle() {
            if (stmt && cacheable) {
                // noexcept by contract: a failed reset is reported through the
                // connection's statement cache error hook, and every failure
                // path (cache disabled, duplicate, eviction trouble, failed
                // bookkeeping) finalizes the statement itself.
                private_accessor::release_cached_statement(*state, sql, stmt);
            } else if (stmt) {
                sqlite3_finalize(stmt);
            }
            // Release the statement before dropping out of the live count, so
            // a close() that observes zero also observes the statement back
            // in the cache (or finalized).
            state->live_statements.fetch_sub(1, std::memory_order_release);
        }
    };

    command::~command() {
        // Destruction must stay safe when the connection facade is already
        // gone (deferred cleanup keeps the state alive through stmt_owner_):
        // release the owning statement handle without consulting the facade.
        stmt = nullptr;
        stmt_owner_.reset();
    }

    void command::finalize() {
        access_check();
        stmt = nullptr;
        stmt_owner_.reset();
    }

    void command::clear() {
        access_check();
        int err = sqlite3_reset(stmt);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
        err = sqlite3_clear_bindings(stmt);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
        last_arg_idx = 0;
    }

    void command::reset_statement() {
        access_check();
        int err = sqlite3_reset(stmt);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::prepare() {
        private_accessor::acccess_check(m_con);
        auto state = private_accessor::state(m_con);
        // A statement created from a pooled connection retains the lease
        // token, so the connection cannot return to its pool while the
        // statement (or a result reading from it) is still alive.
        auto lease_token   = private_accessor::keep_alive(m_con);
        bool schema_change = is_schema_changing_statement(m_sql);
        if (schema_change) {
            private_accessor::clear_statement_cache(m_con);
        }
        if (stmt)
            finalize();
        bool cacheable = !schema_change;
        if (cacheable) {
            auto *cached = private_accessor::acquire_cached_statement(m_con, m_sql);
            if (cached) {
                stmt_owner_ = std::make_shared<statement_handle>(
                    std::move(state), std::move(lease_token), m_sql, cached, true);
                stmt = cached;
                return;
            }
        }
        const char *tail       = 0;
        sqlite3_stmt *prepared = nullptr;
        int err = sqlite3_prepare_v2(get_handle(), m_sql.c_str(), -1, &prepared, &tail);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
        stmt_owner_ = std::make_shared<statement_handle>(std::move(state), std::move(lease_token),
                                                         m_sql, prepared, cacheable);
        stmt        = prepared;
    }

    bool command::step_once() {
        return step();
    }

    bool command::step() {
        access_check();
        int err = sqlite3_step(stmt);
        switch (err) {
        case SQLITE_ROW:
            return true;
        case SQLITE_DONE:
            return false;
        case SQLITE_MISUSE:
            throw database_misuse_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
        default:
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
        }
        return false;
    }

    bool command::operator()() {
        bool result  = step();
        last_arg_idx = 0;
        return result;
    }

    void command::bind(int idx) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_null();
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, int v) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_int(v);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, std::int64_t v) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_int64(v);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, double v) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_double(v);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind_text_impl(int idx, std::string_view v) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_text(v);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, void const *v, size_t vn) {
        // The raw pointer overload intentionally bypasses the shared
        // empty-value rule: a null pointer binds NULL, matching the
        // historical contract of this lowest-level overload.
        access_check();
        int err =
            sqlite3_bind_blob64(stmt, idx, v, static_cast<sqlite3_uint64>(vn), SQLITE_TRANSIENT);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, std::vector<unsigned char> const &v) {
        bind(idx, std::span<const unsigned char>(v.data(), v.size()));
    }

    void command::bind(int idx, std::span<const unsigned char> v) {
        access_check();
        int err = detail::conversion::bind_adapter{stmt, idx}.bind_blob(v);
        if (err != SQLITE_OK)
            throw database_exception_code(sqlite3_errmsg(get_handle()), err, m_sql);
    }

    void command::bind(int idx, std::span<const std::byte> v) {
        auto data = std::as_bytes(v);
        auto ptr  = std::span<const unsigned char>(
            reinterpret_cast<unsigned char const *>(data.data()), data.size());
        bind(idx, ptr);
    }

    int command::parameter_index(std::string_view name) const {
        access_check();
        std::string owned(name);
        auto idx = sqlite3_bind_parameter_index(stmt, owned.c_str());
        if (idx == 0) {
            throw database_exception("no such parameter: " + owned);
        }
        return idx;
    }

    void command::access_check() const {
        private_accessor::acccess_check(m_con);
        if (!stmt)
            throw database_exception("command was not prepared or is invalid");
    }

    command &command::operator%(null_type const &) {
        bind(++last_arg_idx);
        return *this;
    }

    command &command::operator%(int v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    command &command::operator%(std::int64_t v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    command &command::operator%(double v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    command &command::operator%(std::vector<unsigned char> const &v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    command &command::operator%(std::span<const unsigned char> v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    command &command::operator%(std::span<const std::byte> v) {
        bind(++last_arg_idx, v);
        return *this;
    }

    struct sqlite3 *command::get_handle() {
        return private_accessor::get_handle(m_con);
    }

    std::shared_ptr<command::statement_handle> command::shared_statement() const {
        return stmt_owner_;
    }

    std::string const &command::sql_text() const noexcept {
        return m_sql;
    }
} // namespace v2
} // namespace sqlite
