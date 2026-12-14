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
#include <sqlite/connection.hpp>
#include <sqlite/database_exception.hpp>
#include <sqlite/execute.hpp>
#include <sqlite/savepoint.hpp>
#include <sqlite/snapshot.hpp>

#include "sql_identifier.hpp"

namespace sqlite {
inline namespace v2 {
    savepoint::savepoint(connection &con, std::string const &name) :
        m_con(con), m_name(name), m_isActive(false) {
        if (m_name.empty()) {
            throw database_exception("Savepoint name must not be empty.");
        }
        exec("SAVEPOINT " + detail::quote_identifier(m_name));
        m_isActive = true;
    }

    savepoint::~savepoint() noexcept {
        if (m_isActive) {
            try {
                release();
            } catch (...) {
                // Destructors can't surface the error; best effort only.
                // Call release() explicitly to get error reporting.
            }
        }
    }

    void savepoint::release() {
        // Releasing an already released savepoint is a harmless no-op: the
        // SQL scope was consumed by the first release call. A savepoint that
        // was invalidated externally (by an enclosing transaction's commit or
        // rollback) still counts as active here, so releasing it keeps
        // reporting that failure.
        if (!m_isActive)
            return;
        exec("RELEASE SAVEPOINT " + detail::quote_identifier(m_name));
        m_isActive = false;
    }

    void savepoint::rollback() {
        exec("ROLLBACK TRANSACTION TO SAVEPOINT " + detail::quote_identifier(m_name));
    }

    snapshot savepoint::take_snapshot(std::string_view schema) {
        if (!m_isActive) {
            throw database_exception("Cannot capture snapshot on an inactive savepoint.");
        }
        return snapshot::take(m_con, schema);
    }

    void savepoint::open_snapshot(snapshot const &snap, std::string_view schema) {
        if (!m_isActive) {
            throw database_exception("Cannot open snapshot on a released savepoint.");
        }
        snap.open(m_con, schema);
    }

    void savepoint::exec(std::string const &cmd) {
        execute(m_con, cmd, true);
    }
} // namespace v2
} // namespace sqlite
