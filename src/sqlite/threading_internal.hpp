#pragma once

// Internal bookkeeping between connections and sqlite::configure_threading(). Not installed
// and not part of the public API.

namespace sqlite {
inline namespace v2 {
    namespace detail {
        /// Registers a native connection that is about to be opened. While any registered
        /// connection exists, configure_threading() refuses to shut SQLite down.
        void register_native_connection();
        /// Unregisters a native connection after it was closed (or failed to open).
        void unregister_native_connection() noexcept;
    } // namespace detail
} // namespace v2
} // namespace sqlite
