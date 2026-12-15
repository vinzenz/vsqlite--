#include <sqlite/threading.hpp>

#include <atomic>
#include <cstddef>
#include <mutex>
#include <sqlite3.h>

#include "threading_internal.hpp"

namespace sqlite {
inline namespace v2 {

    namespace {
        // The mode SQLite starts in is the compile-time SQLITE_THREADSAFE setting.
        threading_mode build_default_mode() noexcept {
            switch (sqlite3_threadsafe()) {
            case 0:
                return threading_mode::single_thread;
            case 2:
                return threading_mode::multi_thread;
            default:
                return threading_mode::serialized;
            }
        }

        // Constant-initialized, so it is valid even for calls made while other translation
        // units are still being initialized: -1 means "not configured, use the default".
        std::atomic<int> configured_mode_value{-1};

        threading_mode active_mode() noexcept {
            int value = configured_mode_value.load(std::memory_order_relaxed);
            return value < 0 ? build_default_mode() : static_cast<threading_mode>(value);
        }
        // Never destroyed, so connections closed during static destruction can still
        // unregister themselves.
        std::mutex &threading_mutex() {
            static auto *mutex = new std::mutex();
            return *mutex;
        }
        bool threading_locked               = false;
        std::size_t open_native_connections = 0; // guarded by threading_mutex
    } // namespace

    namespace detail {
        void register_native_connection() {
            std::lock_guard<std::mutex> guard(threading_mutex());
            ++open_native_connections;
        }

        void unregister_native_connection() noexcept {
            std::lock_guard<std::mutex> guard(threading_mutex());
            --open_native_connections;
        }
    } // namespace detail

    bool configure_threading(threading_mode mode) {
        std::lock_guard<std::mutex> guard(threading_mutex());
        if (threading_locked) {
            return active_mode() == mode;
        }
        if (open_native_connections != 0) {
            // Reconfiguring needs sqlite3_shutdown(), which is undefined behaviour while
            // connections are open. Report whether the active mode already matches.
            return active_mode() == mode;
        }
        int flag = SQLITE_CONFIG_SERIALIZED;
        switch (mode) {
        case threading_mode::single_thread:
            flag = SQLITE_CONFIG_SINGLETHREAD;
            break;
        case threading_mode::multi_thread:
            flag = SQLITE_CONFIG_MULTITHREAD;
            break;
        case threading_mode::serialized:
        default:
            flag = SQLITE_CONFIG_SERIALIZED;
            break;
        }

        sqlite3_shutdown();
        int rc = sqlite3_config(flag);
        if (rc != SQLITE_OK) {
            sqlite3_initialize();
            return false;
        }
        rc = sqlite3_initialize();
        if (rc == SQLITE_OK) {
            configured_mode_value.store(static_cast<int>(mode), std::memory_order_relaxed);
            threading_locked = true;
            return true;
        }
        return false;
    }

    threading_mode current_threading_mode() {
        return active_mode();
    }

} // namespace v2
} // namespace sqlite
