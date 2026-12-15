#include "test_common.hpp"

#include <sqlite/command.hpp>
#include <sqlite/connection_pool.hpp>
#include <sqlite/execute.hpp>
#include <sqlite/transaction.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

TEST(ConnectionThreadSafetyTest, StatementCacheConcurrentAccess) {
    sqlite::connection con(":memory:");
    sqlite::execute(con, "CREATE TABLE concurrency(value INTEGER);", true);

    constexpr int kThreads    = 4;
    constexpr int kIterations = 64;

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t] {
            for (int i = 0; i < kIterations; ++i) {
                sqlite::command insert(con, "INSERT INTO concurrency(value) VALUES (?);");
                insert % (t * kIterations + i);
                insert();

                sqlite::command query(con, "SELECT COUNT(*) FROM concurrency WHERE value = ?;");
                query % (t * kIterations + i);
                query();
            }
        });
    }

    for (auto &worker : workers) {
        worker.join();
    }

    EXPECT_EQ(testhelpers::count_rows(con, "concurrency"), kThreads * kIterations);
}

// The supported threading model is one connection per thread. Statements of
// unrelated connections are returned to their caches concurrently; nothing the
// caches share process-wide may race (run under ThreadSanitizer).
TEST(ConnectionThreadSafetyTest, PerThreadConnectionsReturnStatementsConcurrently) {
    constexpr int kThreads    = 6;
    constexpr int kIterations = 200;

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    std::atomic<int> failures{0};
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&] {
            try {
                sqlite::connection con(":memory:");
                sqlite::execute(con, "CREATE TABLE t(v INTEGER UNIQUE);", true);
                for (int i = 0; i < kIterations; ++i) {
                    sqlite::command insert(con, "INSERT INTO t(v) VALUES (?);");
                    insert % i;
                    insert();
                    // A failing evaluation exercises the reset-error return path.
                    try {
                        sqlite::command dup(con, "INSERT INTO t(v) VALUES (?);");
                        dup % i;
                        dup();
                        failures.fetch_add(1);
                    } catch (sqlite::database_exception const &) {
                    }
                    sqlite::query q(con, "SELECT v FROM t WHERE v <= ?;");
                    q % i;
                    auto res = q.get_result();
                    res->next_row(); // returned mid-cursor
                }
                if (testhelpers::count_rows(con, "t") != kIterations) {
                    failures.fetch_add(1);
                }
            } catch (...) {
                failures.fetch_add(1);
            }
        });
    }
    for (auto &worker : workers) {
        worker.join();
    }
    EXPECT_EQ(failures.load(), 0);
}

// Reconfiguring the cache while another thread checks statements in and out of
// it must neither race nor lose statements.
TEST(ConnectionThreadSafetyTest, ReconfigureStatementCacheUnderLoad) {
    sqlite::connection con(":memory:");
    sqlite::execute(con, "CREATE TABLE t(v INTEGER);", true);

    std::atomic<bool> stop{false};
    std::atomic<int> inserted{0};
    std::atomic<int> failures{0};
    std::thread user([&] {
        try {
            while (!stop.load()) {
                sqlite::command insert(con, "INSERT INTO t(v) VALUES (?);");
                insert % (inserted.load() + 1);
                insert();
                inserted.fetch_add(1);
            }
        } catch (...) {
            failures.fetch_add(1);
        }
    });
    // Keep reconfiguring until the worker made real progress, so the two
    // threads overlap even when an optimized build would finish the loop
    // before the worker inserted its first row.
    for (int i = 0; failures.load() == 0 && (i < 200 || inserted.load() < 200); ++i) {
        con.configure_statement_cache(
            {.capacity = static_cast<std::size_t>(i % 4), .enabled = (i % 3) != 0});
        (void)con.statement_cache_settings();
        con.clear_statement_cache();
    }
    stop.store(true);
    user.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(testhelpers::count_rows(con, "t"), inserted.load());
    EXPECT_GE(inserted.load(), 200);
}

// Pool contract under contention: a connection returns to the pool only after
// the lease and every statement or result created from it are gone, even when
// a result is handed to another thread and outlives the lease object. Each
// connection must therefore never have two concurrent users.
TEST(ConnectionThreadSafetyTest, PoolNeverSharesALeasedConnection) {
    testhelpers::TempFile db("pool_contention");
    {
        sqlite::connection setup(db.string());
        sqlite::execute(setup, "PRAGMA journal_mode=WAL;", true);
        sqlite::execute(setup, "CREATE TABLE t(v INTEGER);", true);
    }
    sqlite::connection_pool pool(3, sqlite::connection_pool::make_factory(db.string()));

    std::mutex users_mutex;
    std::map<sqlite::connection *, int> users;
    auto enter = [&](sqlite::connection *con) {
        std::lock_guard<std::mutex> lock(users_mutex);
        return ++users[con];
    };
    auto leave = [&](sqlite::connection *con) {
        std::lock_guard<std::mutex> lock(users_mutex);
        --users[con];
    };

    constexpr int kThreads    = 8;
    constexpr int kIterations = 40;
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t] {
            try {
                for (int i = 0; i < kIterations; ++i) {
                    auto lease              = pool.acquire();
                    sqlite::connection *con = &*lease;
                    if (enter(con) != 1) {
                        failures.fetch_add(1);
                    }
                    con->set_busy_timeout(std::chrono::seconds(30));
                    {
                        sqlite::transaction tx(*con, sqlite::transaction_type::immediate);
                        sqlite::command insert(*con, "INSERT INTO t(v) VALUES (?);");
                        insert % (t * kIterations + i);
                        insert();
                        tx.commit();
                    }
                    sqlite::query q(*con, "SELECT v FROM t ORDER BY v;");
                    auto res = q.get_result();
                    if ((i % 2) == 0) {
                        // Hand the live cursor to another thread; the lease object and
                        // the query are destroyed first, the cursor keeps the
                        // connection out of the pool.
                        auto reader = std::async(std::launch::async,
                                                 [res = std::move(res), con, &leave]() mutable {
                                                     int rows = 0;
                                                     while (res->next_row()) {
                                                         ++rows;
                                                     }
                                                     leave(con);
                                                     res.reset();
                                                     return rows;
                                                 });
                        lease       = {};
                        if (reader.get() <= 0) {
                            failures.fetch_add(1);
                        }
                    } else {
                        res->next_row();
                        leave(con);
                    }
                }
            } catch (std::exception const &ex) {
                ADD_FAILURE() << ex.what();
                failures.fetch_add(1);
            }
        });
    }
    for (auto &worker : workers) {
        worker.join();
    }
    EXPECT_EQ(failures.load(), 0);
    EXPECT_LE(pool.created_count(), 3u);
    auto lease = pool.acquire();
    EXPECT_EQ(testhelpers::count_rows(*lease, "t"), kThreads * kIterations);
}
