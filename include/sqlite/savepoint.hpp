/*##############################################################################
 VSQLite++ - virtuosic bytes SQLite3 C++ wrapper

 Copyright (c) 2014 mickey mickey.mouse-1985@libero.it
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
#ifndef GUARD_SQLITE_SAVEPOINT_HPP_INCLUDED
#define GUARD_SQLITE_SAVEPOINT_HPP_INCLUDED
#include <string>
#include <string_view>

/**
 * @file sqlite/savepoint.hpp
 * @brief RAII helper for SAVEPOINT/RELEASE/ROLLBACK statements and snapshot utilities.
 *
 * The `sqlite::savepoint` class manages named savepoints on a connection and optionally works
 * with `sqlite::snapshot` objects to checkpoint or restore PRAGMA wal checkpoints.
 */
namespace sqlite {
inline namespace v2 {
    struct connection;
    struct snapshot;

    /** \brief this is a helper class to handle transaction savepoints
     * within SQLite
     */
    struct savepoint {
    public:
        /** \brief Opens the savepoint \p name by executing \c SAVEPOINT.
         * \param con a reference to the connection object where the
         * transaction should be started/ended/committed or rolled back
         * \param name alias for the savepoint. It is passed to SQLite as a quoted
         * identifier, so any non-empty name works, including names with spaces,
         * quotes, or SQL keywords.
         * \throws database_exception if \p name is empty or SQLite rejects the
         * statement.
         */
        savepoint(connection &con, std::string const &name);
        savepoint(savepoint const &)            = delete;
        savepoint &operator=(savepoint const &) = delete;

        /** \brief destructor
         *
         * Releases the savepoint if it is still considered active. Cleanup is
         * best-effort and never throws: if the savepoint was already
         * invalidated outside of this object (e.g. by an enclosing
         * transaction's commit or rollback), the failing release is silently
         * ignored. Call \c release() explicitly to get error reporting.
         */
        ~savepoint() noexcept;

        /** \brief Releases a previously created savepoint
         *
         * Releasing an already released savepoint is a harmless no-op, since
         * the SQL scope was consumed by the first release call. A savepoint
         * invalidated externally (by an enclosing transaction's commit or
         * rollback) is still reported as a failure here.
         */
        void release();

        /** \brief Rolls the database back to the state it had when this
         * savepoint was opened.
         *
         * Like \c ROLLBACK \c TO in SQLite, the savepoint stays open (and
         * active) afterwards, so it can be rolled back again or released.
         */
        void rollback();

        /** \brief Reports whether the savepoint handled by this object is
         * still active.
         * \note This does not inspect SQLite's internal state: if an enclosing
         * savepoint or transaction was released, committed, or rolled back (which
         * also ends this savepoint), this method still reports it as active.
         * \return \c true if savepoint is still active, \c false otherwise
         */
        bool isActive() const {
            return m_isActive;
        }

        /** \brief Returns a string containing the current savepoint name
         * \return The alias of savepoint handled by this object
         */
        std::string const &getName() const noexcept {
            return m_name;
        }

        /** \brief Captures a snapshot of \p schema inside this savepoint.
         * \throws database_exception if the savepoint is no longer active or
         * SQLite cannot provide a snapshot (see sqlite::snapshot::take).
         */
        snapshot take_snapshot(std::string_view schema = "main");
        /** \brief Opens \p snap for \p schema inside this savepoint.
         * \throws database_exception if the savepoint is no longer active or
         * SQLite cannot open the snapshot (see sqlite::snapshot::open).
         */
        void open_snapshot(snapshot const &snap, std::string_view schema = "main");

    private:
        void exec(std::string const &);

        connection &m_con;  ///< SQLite connection handler
        std::string m_name; ///< The alias for the savepoint
        bool m_isActive;    ///< if \c true the savepoint with alias \c m_name is still active (not
                            ///< currently released)
    };
} // namespace v2
} // namespace sqlite

#endif // GUARD_SQLITE_SAVEPOINT_HPP_INCLUDED
