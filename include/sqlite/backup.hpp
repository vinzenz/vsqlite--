#ifndef GUARD_SQLITE_BACKUP_HPP_INCLUDED
#define GUARD_SQLITE_BACKUP_HPP_INCLUDED

#include <memory>
#include <sqlite/connection.hpp>

/**
 * @file sqlite/backup.hpp
 * @brief Declares the `sqlite::backup` helper that drives SQLite's incremental backup API.
 *
 * The wrapper exposes a minimal RAII interface for copying database pages between two
 * `sqlite::connection` instances, allowing applications to checkpoint or snapshot data
 * without dropping down to the raw `sqlite3_backup` C primitives.
 *
 * A backup keeps the native handles of both connections alive until it is destroyed, so it
 * stays safe to use even if a connection facade is destroyed first. Connections leased from
 * `sqlite::connection_pool` stay leased until the backup is finished or destroyed.
 */

struct sqlite3_backup;

namespace sqlite {
inline namespace v2 {
    /** \brief \a backup is a class for representing SQLite backup operations
     * of the \c main database. An object of this class is not copyable.
     *
     * Like the connections it uses, a backup must not be used from two threads at once.
     */
    struct backup {
        /** \brief \a backup constructor
         * \param conn_to takes a reference to the \a connection object
         *        of the destination database
         * \param conn_from takes a reference to the \a connection object
         *        of the source database
         */
        backup(connection &conn_to, connection &conn_from);
        backup(backup const &)            = delete;
        backup &operator=(backup const &) = delete;

        /** \brief \a backup destructor. The backup operation is automatically
         *        finished after the object destructed.
         */
        ~backup();

        /** \brief Do a backup step
         * \param nPage the number of pages to copy in this step. If a
         *        negative integer is given, all remaining pages are copied. If this
         *        parameter is omitted, -1 is used.
         * \return \c true if more pages remain to be copied, \c false once the
         *         backup is complete.
         * \throws database_exception_code if SQLite reports an error, including
         *         SQLITE_BUSY or SQLITE_LOCKED when a database is in use; such steps
         *         can be retried later.
         */
        bool step(int nPage = -1);

        /** \brief Finish the backup operation
         *        This is used for flushing current backup operation. After
         *        this call, the backup object should not be used anymore.
         */
        void finish();

    private:
        sqlite3 *get_to_handle() const;

    private:
        sqlite3_backup *m_pBackup;
        std::shared_ptr<connection_state> m_to;   ///< keeps the destination handle alive
        std::shared_ptr<connection_state> m_from; ///< keeps the source handle alive
        std::shared_ptr<void> m_to_lease;         ///< keeps a pooled destination leased
        std::shared_ptr<void> m_from_lease;       ///< keeps a pooled source leased
    };
} // namespace v2
} // namespace sqlite
#endif // #ifndef GUARD_SQLITE_BACKUP_HPP_INCLUDED
