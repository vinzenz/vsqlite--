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
#ifndef GUARD_SQLITE_EXECUTE_HPP_INCLUDED
#define GUARD_SQLITE_EXECUTE_HPP_INCLUDED

#include <sqlite/command.hpp>

#include <string_view>

/**
 * @file sqlite/execute.hpp
 * @brief Simple helper derived from `sqlite::command` for fire-and-forget statements.
 *
 * Creating an `sqlite::execute` object optionally runs the SQL immediately and keeps the prepared
 * statement alive for repeated calls to `step_once()` or `operator()`. Like every command, it
 * runs exactly one statement; `sqlite::execute_script()` runs SQL text with several statements.
 */
namespace sqlite {
inline namespace v2 {

    /** \brief execute can be used for SQL commands which should executed
     * the constructor is defined in a way that it can be used like a function
     * An object of this class is not copyable
     */
    struct execute : command {
        /** \brief constructor
         * \param con reference to the connection object which should be used
         * \param sql the SQL statement which should be executed (a single statement; a
         *        trailing ';' and comments are fine)
         * \param immediately if it is true the sql command will be immediately
         *        executed if it is false the command will be executed after an
         *        step_once or operator() call
         * \throws database_exception_code if the statement cannot be prepared, if \p sql
         *        holds more than one statement, or if the immediate execution fails.
         */
        execute(connection &con, std::string const &sql, bool immediately = false);

        /** \brief destructor
         *
         */
        virtual ~execute();
    };

    /** \brief Runs every statement in \p sql, in order, like the sqlite3 shell runs a script.
     *
     * Use it for schema setup or migrations kept as SQL text with several statements. The
     * statements take no parameters, rows returned by queries are discarded, and the statements
     * bypass the statement cache. Execution stops at the first failing statement; statements
     * before it stay executed, so wrap the call in a transaction when the script must apply
     * atomically (scripts that contain BEGIN/COMMIT manage their own transactions).
     *
     * \throws database_exception_code with the SQLite result code if a statement cannot be
     *         prepared or run. Its sql() holds the failing statement, or for a statement that
     *         does not compile, the rest of the script starting at it. Each statement is
     *         subject to SQLite's own statement length limit (SQLITE_LIMIT_SQL_LENGTH).
     * \throws database_exception if \p sql contains a NUL character.
     */
    void execute_script(connection &con, std::string_view sql);
} // namespace v2
} // namespace sqlite

#endif // GUARD_SQLITE_EXECUTE_HPP_INCLUDED
