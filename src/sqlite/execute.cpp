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
#include <sqlite/database_exception.hpp>
#include <sqlite/execute.hpp>
#include <sqlite/private/private_accessor.hpp>

#include <sqlite3.h>

#include <memory>
#include <string>

#include "sql_text.hpp"

namespace sqlite {
inline namespace v2 {
    execute::execute(connection &con, std::string const &sql, bool immediately) :
        command(con, sql) {
        if (immediately)
            step_once();
    }

    execute::~execute() {}

    void execute_script(connection &con, std::string_view sql) {
        private_accessor::acccess_check(con);
        if (sql.find('\0') != std::string_view::npos) {
            throw database_exception("SQL script contains a NUL character.");
        }
        sqlite3 *db = private_accessor::get_handle(con);
        // Prepare from one NUL-terminated copy with a length of -1. With an explicit
        // length SQLite copies, and checks against SQLITE_LIMIT_SQL_LENGTH, the entire
        // remaining text for every statement, which is quadratic in the script size and
        // rejects long scripts made of short statements.
        std::string const script(sql);
        struct finalizer {
            void operator()(sqlite3_stmt *stmt) const noexcept {
                sqlite3_finalize(stmt);
            }
        };

        char const *cursor = script.c_str();
        char const *end    = cursor + script.size();
        while (cursor < end) {
            sqlite3_stmt *raw = nullptr;
            char const *tail  = nullptr;
            int err           = sqlite3_prepare_v2(db, cursor, -1, &raw, &tail);
            std::unique_ptr<sqlite3_stmt, finalizer> stmt(raw);
            if (err != SQLITE_OK) {
                // After a failed prepare the end of the statement is unknown, so the
                // context is the rest of the script, starting at the failing statement.
                throw database_exception_code(
                    sqlite3_errmsg(db), err,
                    std::string(detail::skip_sql_trivia(
                        std::string_view(cursor, static_cast<std::size_t>(end - cursor)))));
            }
            if (tail == nullptr || tail <= cursor || tail > end) {
                tail = end; // never loop without progress
            }
            std::string_view text(cursor, static_cast<std::size_t>(tail - cursor));
            cursor = tail;
            if (!stmt) {
                continue; // only whitespace, separators, or comments
            }
            if (detail::is_schema_changing_statement(text)) {
                // Same rule as for commands: cached statements are dropped before the
                // schema changes.
                private_accessor::clear_statement_cache(con);
            }
            while ((err = sqlite3_step(stmt.get())) == SQLITE_ROW) {
            }
            if (err != SQLITE_DONE) {
                throw database_exception_code(sqlite3_errmsg(db), err,
                                              std::string(detail::skip_sql_trivia(text)));
            }
        }
    }
} // namespace v2
} // namespace sqlite
