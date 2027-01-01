// File: src/rpc/worker.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "convert.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <thread>

namespace logweaver::impl::rpc
{
    constexpr uint64_t mib = 1024 * 1024;
    struct Limits {
        q::ChunkLimits native{8192, mib, 262144, 1000};
#ifdef LOGWEAVER_RPC_TESTING
        std::function<void()> progressProbe;
#endif
        unsigned block = 4096, workers = 3, queue = 48, client_queue = 12;
        unsigned connections = 16, queries = 4, total_queries = 16, ordinary = 12, total_ordinary = 48;
        unsigned pushes = 8, observers = 8, total_observers = 64;
        unsigned parameters = 128, nodes = 4096, depth = 24;
        uint64_t input_bytes = mib, event_bytes = 4 * mib, single_bytes = 12 * mib;
        uint64_t client_bytes = 64 * mib, total_bytes = 256 * mib;
    };

    // Pool validates the limits before admission. Count native storage, assembly
    // and two copies (encoded and transport) per outstanding push plus finish.
    inline uint64_t queryPayloadBytes(const Limits& limits)
    {
        const uint64_t blocks = 1 + 2 * (uint64_t(limits.pushes) + 1);
        return sizeof(q::EventIndexEntry) * (limits.native.max_entries + uint64_t(limits.block) * blocks);
    }

    class Pool
    {
    public:
        using Action = std::function<Result(q::SQLiteQueryExecutor&)>;
        Pool(std::filesystem::path file, Limits limits);
        ~Pool();
        void shutdown();
        bool stopping() const { return stop.load(); }
        kj::Promise<Result> submit(Action action, uint64_t client = 0, std::shared_ptr<void> reservation = {});
        const Limits limits;
        std::atomic<unsigned> executing{}, cancelled{}, interrupted{}, skipped{}, opened{}, replaced{}, queued{};
        std::atomic<uint64_t> wait_ns{}, dispatched{};

    private:
        using Clock = std::chrono::steady_clock;
        struct Job {
            std::shared_ptr<void> reservation;
            Action action;
            kj::Own<kj::CrossThreadPromiseFulfiller<Result>> reply;
            Pool* pool;
            Clock::time_point enqueued = Clock::now();
        };
        struct Lane {
            uint64_t id;
            std::deque<Job> jobs;
        };
        void run(const std::filesystem::path&);

        std::mutex mutex;
        std::condition_variable changed;
        std::atomic<bool> stop{};
        std::list<Lane> lanes;
        std::vector<std::thread> threads;
    };
} // namespace logweaver::impl::rpc
