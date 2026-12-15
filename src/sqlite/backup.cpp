#include <sqlite/backup.hpp>
#include <sqlite/connection.hpp>
#include <sqlite/private/private_accessor.hpp>
#include <sqlite/database_exception.hpp>
#include <sqlite/private/connection_state.hpp>
#include <sqlite3.h>

namespace sqlite {
inline namespace v2 {
    backup::backup(connection &conn_to, connection &conn_from) :
        m_pBackup(NULL), m_to(private_accessor::state(conn_to)),
        m_from(private_accessor::state(conn_from)),
        m_to_lease(private_accessor::keep_alive(conn_to)),
        m_from_lease(private_accessor::keep_alive(conn_from)) {
        private_accessor::acccess_check(conn_to);
        private_accessor::acccess_check(conn_from);

        m_pBackup = sqlite3_backup_init(get_to_handle(), "main",
                                        private_accessor::get_handle(conn_from), "main");
        if (!m_pBackup) {
            throw database_exception_code(sqlite3_errmsg(get_to_handle()),
                                          sqlite3_errcode(get_to_handle()));
        }
    }

    backup::~backup() {
        try {
            finish();
        } catch (...) {
        }
    }

    bool backup::step(int nPage) {
        if (!m_pBackup) {
            throw database_exception("Backup object is already destroyed");
        }

        int err = sqlite3_backup_step(m_pBackup, nPage);
        switch (err) {
        case SQLITE_OK:
            return true;
        case SQLITE_DONE:
            return false;
        default:
            throw database_exception_code(sqlite3_errmsg(get_to_handle()), err);
        }
    }

    void backup::finish() {
        // sqlite3_backup_finish() releases the backup regardless of its return
        // code, so the handle has to be dropped before it is used again - even
        // if reporting the result ends up throwing.
        sqlite3_backup *pBackup = m_pBackup;
        m_pBackup               = NULL;
        if (!pBackup) {
            return;
        }

        int err = sqlite3_backup_finish(pBackup);
        // The backup no longer uses either connection, so pooled ones may return now.
        m_to_lease.reset();
        m_from_lease.reset();
        if (err != SQLITE_OK) {
            throw database_exception_code(sqlite3_errmsg(get_to_handle()), err);
        }
    }

    sqlite3 *backup::get_to_handle() const {
        return m_to->handle;
    }
} // namespace v2
} // namespace sqlite
