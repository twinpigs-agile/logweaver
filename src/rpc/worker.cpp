// File: src/rpc/worker.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "worker.hpp"
#include <algorithm>

namespace logweaver::impl::rpc
{
    Pool::Pool(std::filesystem::path file, Limits config) : limits(config)
    {
        auto& n = limits.native;
        if (!limits.workers || !limits.queue || !limits.client_queue || !limits.block || limits.block > 65536 ||
            !limits.pushes || limits.pushes > 1024 || limits.depth > 24 || !n.max_identifiers ||
            n.max_identifiers > mib || !n.max_event_ids || n.max_event_ids > 65536 || !n.max_attachment_bytes ||
            n.max_attachment_bytes > 16 * mib || !n.max_event_bytes || n.max_event_bytes > 16 * mib ||
            limits.input_bytes > 4 * mib || limits.nodes > 65536 || limits.event_bytes > 16 * mib ||
            limits.single_bytes > 16 * mib || !limits.single_bytes || !limits.event_bytes ||
            limits.total_bytes > uint64_t(PTRDIFF_MAX))
            throw std::invalid_argument("Invalid RPC limits");
        try {
            for (unsigned i = 0; i < limits.workers; ++i)
                threads.emplace_back([this, file] { run(file); });
        } catch (...) {
            shutdown();
            throw;
        }
    }

    Pool::~Pool()
    {
        shutdown();
    }

    void Pool::shutdown()
    {
        std::list<Lane> abandoned;
        {
            std::lock_guard lock(mutex);
            stop = true;
            abandoned.swap(lanes);
            queued = 0;
        }
        changed.notify_all();
        abandoned.clear();
        for (auto& thread : threads)
            if (thread.joinable())
                thread.join();
    }

    kj::Promise<Result> Pool::submit(Action action, uint64_t client, std::shared_ptr<void> reservation)
    {
        auto pair = kj::newPromiseAndCrossThreadFulfiller<Result>();
        {
            std::lock_guard lock(mutex);
            if (stop || queued >= limits.queue)
                return Result{Failure{Kind::LIMIT, "Worker queue unavailable"}};
            auto lane = std::find_if(lanes.begin(), lanes.end(), [client](auto& l) { return l.id == client; });
            if (lane == lanes.end())
                lane = lanes.insert(lanes.end(), Lane{client, {}});
            if (lane->jobs.size() >= limits.client_queue)
                return Result{Failure{Kind::LIMIT, "Connection queue full"}};
            try {
                lane->jobs.push_back({std::move(reservation), std::move(action), kj::mv(pair.fulfiller), this});
            } catch (...) {
                if (lane->jobs.empty())
                    lanes.erase(lane);
                throw;
            }
            ++queued;
        }
        changed.notify_one();
        return kj::mv(pair.promise);
    }

    void Pool::run(const std::filesystem::path& file)
    {
        std::unique_ptr<q::SQLiteQueryExecutor> reader;
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return stop || !lanes.empty(); });
            if (stop)
                return;
            auto& lane = lanes.front();
            auto job = std::move(lane.jobs.front());
            lane.jobs.pop_front();
            if (lane.jobs.empty())
                lanes.pop_front();
            else
                lanes.splice(lanes.end(), lanes, lanes.begin());
            --queued;
            lock.unlock();
            if (!job.reply->isWaiting()) {
                ++skipped;
                continue;
            }
            wait_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - job.enqueued).count();
            ++dispatched;
            ++executing;
            Result result;
            bool discard = false;
            try {
                if (!reader) {
                    reader = std::make_unique<q::SQLiteQueryExecutor>(file, limits.native);
                    ++opened;
                }
                reader->cancellation(
                    [](void* arg) noexcept {
                        auto& j = *static_cast<Job*>(arg);
#ifdef LOGWEAVER_RPC_TESTING
                        if (j.pool->limits.progressProbe)
                            j.pool->limits.progressProbe();
#endif
                        if (j.pool->stop || !j.reply->isWaiting()) {
                            ++j.pool->interrupted;
                            return true;
                        }
                        return false;
                    },
                    &job);
                KJ_DEFER(reader->cancellation());
                result = job.action(*reader);
            } catch (const Failure& f) {
                result = f;
            } catch (const q::ExecutionError& e) {
                result = translate(e);
                discard = e.code == q::ExecutionErrorCode::unavailable ||
                          e.code == q::ExecutionErrorCode::incompatible_schema;
            } catch (...) {
                discard = true;
                result = Failure{Kind::DATABASE, "Worker failure"};
            }
            if (reader && (!reader->idle() || discard)) {
                reader.reset();
                ++replaced;
                if (!discard)
                    result = Failure{Kind::DATABASE, "Reader cleanup failed"};
            }
            --executing;
            if (job.reply->isWaiting())
                job.reply->fulfill(std::move(result));
            else
                ++cancelled;
        }
    }
} // namespace logweaver::impl::rpc
