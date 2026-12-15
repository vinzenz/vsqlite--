#include "test_common.hpp"

#include <sqlite/backup.hpp>
#include <sqlite/connection_pool.hpp>
#include <sqlite/execute.hpp>
#include <sqlite/query.hpp>
#include <sqlite/session.hpp>
#include <sqlite/transaction.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace testhelpers;

TEST(ConnectionPoolTest, BlocksUntilConnectionReturns) {
    auto factory = sqlite::connection_pool::make_factory(":memory:");
    sqlite::connection_pool pool(1, factory);

    auto first = pool.acquire();
    auto fut   = std::async(std::launch::async, [&]() {
        auto second = pool.acquire();
        sqlite::execute(*second, "SELECT 1;", true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    first = {};
    fut.wait();
}

TEST(ConnectionPoolTest, ReturnsConnectionAfterSharedAlias) {
    auto factory = sqlite::connection_pool::make_factory(":memory:");
    sqlite::connection_pool pool(1, factory);

    auto lease  = pool.acquire();
    auto shared = lease.shared();
    EXPECT_EQ(pool.idle_count(), 0u);

    lease = {};
    EXPECT_EQ(pool.idle_count(), 0u);

    sqlite::execute(*shared, "SELECT 1;", true);

    shared.reset();
    EXPECT_EQ(pool.idle_count(), 1u);
}

TEST(ConnectionPoolTest, SharedAliasCanOutlivePool) {
    std::shared_ptr<sqlite::connection> shared;
    {
        auto factory = sqlite::connection_pool::make_factory(":memory:");
        sqlite::connection_pool pool(1, factory);
        auto lease = pool.acquire();
        shared     = lease.shared();
    }

    ASSERT_NE(shared, nullptr);
    EXPECT_NO_THROW(sqlite::execute(*shared, "SELECT 1;", true));
    EXPECT_NO_THROW(shared.reset());
}

namespace {
int count_items(sqlite::connection &conn) {
    sqlite::query q(conn, "SELECT COUNT(*) FROM items;");
    auto res = q.get_result();
    return res->next_row() ? res->get<int>(0) : -1;
}
} // namespace

TEST(ConnectionPoolTest, FactoryReturningNullThrowsAndFreesTheSlot) {
    int calls = 0;
    sqlite::connection_pool pool(1, [&calls]() -> std::shared_ptr<sqlite::connection> {
        if (++calls == 1) {
            return nullptr;
        }
        return std::make_shared<sqlite::connection>(":memory:");
    });
    // A null connection used to be wrapped into a lease that crashed on use,
    // and its slot was never given back.
    EXPECT_THROW(pool.acquire(), sqlite::database_exception);
    EXPECT_EQ(pool.created_count(), 0u);
    auto lease = pool.acquire();
    ASSERT_TRUE(lease.valid());
    EXPECT_NO_THROW(sqlite::execute(*lease, "SELECT 1;", true));
    EXPECT_EQ(pool.created_count(), 1u);
}

TEST(ConnectionPoolTest, ThrowingFactoryFreesTheSlot) {
    int calls = 0;
    sqlite::connection_pool pool(1, [&calls]() -> std::shared_ptr<sqlite::connection> {
        if (++calls == 1) {
            throw std::runtime_error("factory failure");
        }
        return std::make_shared<sqlite::connection>(":memory:");
    });
    EXPECT_THROW(pool.acquire(), std::runtime_error);
    EXPECT_EQ(pool.created_count(), 0u);
    EXPECT_TRUE(pool.acquire().valid());
}

TEST(ConnectionPoolTest, OpenTransactionIsRolledBackWhenTheLeaseEnds) {
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    {
        auto lease = pool.acquire();
        sqlite::execute(*lease, "CREATE TABLE items(id INTEGER PRIMARY KEY);", true);
    }
    {
        auto lease = pool.acquire();
        sqlite::execute(*lease, "BEGIN IMMEDIATE;", true);
        sqlite::execute(*lease, "INSERT INTO items DEFAULT VALUES;", true);
        // The borrower forgets to commit or roll back.
    }
    EXPECT_EQ(pool.idle_count(), 1u);
    auto lease = pool.acquire();
    // The next borrower must start outside any transaction, and must not see
    // (or be able to commit) the previous borrower's uncommitted row.
    EXPECT_EQ(count_items(*lease), 0);
    EXPECT_NO_THROW(sqlite::execute(*lease, "BEGIN;", true));
    EXPECT_NO_THROW(sqlite::execute(*lease, "COMMIT;", true));
}

TEST(ConnectionPoolTest, ReturnedConnectionKeepsCommittedWork) {
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    {
        auto lease = pool.acquire();
        sqlite::execute(*lease, "CREATE TABLE items(id INTEGER PRIMARY KEY);", true);
        sqlite::transaction txn(*lease);
        sqlite::execute(*lease, "INSERT INTO items DEFAULT VALUES;", true);
        txn.commit();
    }
    auto lease = pool.acquire();
    EXPECT_EQ(count_items(*lease), 1);
}

TEST(ConnectionPoolTest, TryAcquireDoesNotWait) {
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    auto first = pool.try_acquire();
    ASSERT_TRUE(first);
    auto second = pool.try_acquire();
    EXPECT_FALSE(second);
    EXPECT_THROW(*second, sqlite::database_exception);
    EXPECT_THROW(second->set_busy_timeout(std::chrono::milliseconds(1)),
                 sqlite::database_exception);
    EXPECT_EQ(second.shared(), nullptr);
    first = {};
    EXPECT_TRUE(pool.try_acquire());
}

TEST(ConnectionPoolTest, TryAcquireForWaitsForAReturnedConnection) {
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    auto first = pool.acquire();

    auto start   = std::chrono::steady_clock::now();
    auto timeout = pool.try_acquire_for(std::chrono::milliseconds(30));
    EXPECT_FALSE(timeout);
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(30));

    auto waiter = std::async(std::launch::async, [&pool]() {
        return pool.try_acquire_for(std::chrono::seconds(30)).valid();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    first = {};
    EXPECT_TRUE(waiter.get());
}

TEST(ConnectionPoolTest, TryAcquireForWithAnUnboundedTimeoutWaits) {
    // now() + milliseconds::max() overflowed, so the call gave up immediately.
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    auto first    = pool.acquire();
    auto releaser = std::async(std::launch::async, [lease = std::move(first)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        lease = {};
    });
    auto second   = pool.try_acquire_for(std::chrono::milliseconds::max());
    EXPECT_TRUE(second.valid());
    releaser.get();
}

TEST(ConnectionPoolTest, SessionKeepsItsConnectionLeased) {
    VSQLITE_REQUIRE_SESSIONS_SUPPORTED();
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    std::unique_ptr<sqlite::session> tracker;
    {
        auto lease = pool.acquire();
        sqlite::execute(*lease, "CREATE TABLE items(id INTEGER PRIMARY KEY);", true);
        tracker = std::make_unique<sqlite::session>(*lease);
        tracker->attach_all();
    }
    // The session still records changes on the connection, so it must not be
    // handed to another borrower, whose writes would end up in the changeset.
    EXPECT_FALSE(pool.try_acquire());
    EXPECT_TRUE(tracker->changeset().empty());
    tracker.reset();
    EXPECT_TRUE(pool.try_acquire());
}

TEST(ConnectionPoolTest, BackupKeepsItsConnectionsLeasedUntilFinished) {
    sqlite::connection_pool pool(1, sqlite::connection_pool::make_factory(":memory:"));
    sqlite::connection target(":memory:");
    std::unique_ptr<sqlite::backup> job;
    {
        auto lease = pool.acquire();
        sqlite::execute(*lease, "CREATE TABLE items(id INTEGER PRIMARY KEY);", true);
        job = std::make_unique<sqlite::backup>(target, *lease);
    }
    EXPECT_FALSE(pool.try_acquire());
    while (job->step(1)) {
    }
    job->finish();
    // A finished backup no longer uses the connection.
    EXPECT_TRUE(pool.try_acquire());
    job.reset();
    sqlite::query q(target, "SELECT COUNT(*) FROM sqlite_schema WHERE name = 'items';");
    auto res = q.get_result();
    ASSERT_TRUE(res->next_row());
    EXPECT_EQ(res->get<int>(0), 1);
}
