#include "test_common.hpp"

#include <sqlite/connection.hpp>
#include <sqlite/execute.hpp>
#include <sqlite/threading.hpp>

#include <sqlite3.h>

TEST(ThreadingTest, ConfigureSerializedMode) {
    EXPECT_TRUE(sqlite::configure_threading(sqlite::threading_mode::serialized));
    EXPECT_EQ(sqlite::current_threading_mode(), sqlite::threading_mode::serialized);
    EXPECT_TRUE(sqlite::configure_threading(sqlite::threading_mode::serialized));
    EXPECT_FALSE(sqlite::configure_threading(sqlite::threading_mode::single_thread));
    EXPECT_EQ(sqlite::current_threading_mode(), sqlite::threading_mode::serialized);
}

TEST(ThreadingTest, ReportsTheBuildDefaultAndRefusesWhileConnectionsAreOpen) {
    // The reported mode used to be hard-coded to serialized, whatever SQLite
    // was built with.
    auto expected = sqlite3_threadsafe() == 0   ? sqlite::threading_mode::single_thread
                    : sqlite3_threadsafe() == 2 ? sqlite::threading_mode::multi_thread
                                                : sqlite::threading_mode::serialized;
    EXPECT_EQ(sqlite::current_threading_mode(), expected);

    // While a connection is open, configure_threading() must not shut SQLite
    // down; it only reports whether the active mode matches.
    sqlite::connection conn(":memory:");
    auto other = expected == sqlite::threading_mode::multi_thread
                     ? sqlite::threading_mode::serialized
                     : sqlite::threading_mode::multi_thread;
    EXPECT_FALSE(sqlite::configure_threading(other));
    EXPECT_EQ(sqlite::current_threading_mode(), expected);
    EXPECT_NO_THROW(sqlite::execute(conn, "SELECT 1;", true));
}
