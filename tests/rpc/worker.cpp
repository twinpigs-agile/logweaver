// File: tests/rpc/worker.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "worker.hpp"
#include <sqlite3.h>

namespace logweaver::impl::query
{
    // Only the test adapter installs progress hooks. Each reader stays on one thread.
    struct SQLiteReaderTestAccess {
        static sqlite3* connection(SQLiteQueryExecutor& e)
        {
            return e.db_.get();
        }
    };
} // namespace logweaver::impl::query
namespace logweaver::impl::rpc
{
    Pool::Pool(std::filesystem::path file, Limits config, std::function<void()> probe)
        : limits(config), progressProbe(std::move(probe))
    {
        if (!limits.workers || !limits.queue || !limits.block || limits.block > 65536 || !limits.pushes)
            throw std::invalid_argument("Invalid worker limits");
        try {
            for (unsigned i = 0; i < limits.workers; ++i)
                threads.emplace_back([this, file] { run(file); });
        } catch (...) {
            {
                std::lock_guard lock(mutex);
                stop = true;
            }
            changed.notify_all();
            for (auto& t : threads)
                t.join();
            throw;
        }
    }
    Pool::~Pool()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        changed.notify_all();
        for (auto& t : threads)
            t.join();
    }
    kj::Promise<Result> Pool::submit(Action action)
    {
        auto pair = kj::newPromiseAndCrossThreadFulfiller<Result>();
        {
            std::lock_guard lock(mutex);
            if (jobs.size() >= limits.queue)
                return Result{Failure{Kind::LIMIT, "Worker queue full"}};
            jobs.push_back({std::move(action), kj::mv(pair.fulfiller), this});
        }
        changed.notify_one();
        return kj::mv(pair.promise);
    }
    void Pool::run(const std::filesystem::path& file)
    {
        std::unique_ptr<q::SQLiteQueryExecutor> reader;
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return stop || !jobs.empty(); });
            if (stop)
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            lock.unlock();
            if (!job.reply->isWaiting()) {
                ++skipped;
                continue;
            }
            ++executing;
            Result result;
            try {
                if (!reader)
                    reader = std::make_unique<q::SQLiteQueryExecutor>(file, limits.native);
                auto db = q::SQLiteReaderTestAccess::connection(*reader);
                sqlite3_progress_handler(
                    db, 1000,
                    [](void* arg) -> int {
                        auto& j = *static_cast<Job*>(arg);
                        if (j.pool->progressProbe)
                            j.pool->progressProbe();
                        if (j.pool->stop || !j.reply->isWaiting()) {
                            ++j.pool->interrupted;
                            return 1;
                        }
                        return 0;
                    },
                    &job);
                KJ_DEFER(sqlite3_progress_handler(db, 0, nullptr, nullptr));
                result = job.action(*reader);
            } catch (const Failure& e) {
                result = e;
            } catch (const q::ExecutionError& e) {
                result = translate(e);
            } catch (const std::exception& e) {
                result = Failure{Kind::DATABASE, e.what()};
            }
            if (reader) {
                auto db = q::SQLiteReaderTestAccess::connection(*reader);
                if (!sqlite3_get_autocommit(db) || sqlite3_next_stmt(db, nullptr))
                    std::terminate();
            }
            --executing;
            if (job.reply->isWaiting())
                job.reply->fulfill(std::move(result));
            else
                ++cancelled;
        }
    }
} // namespace logweaver::impl::rpc
