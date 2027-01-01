// File: tests/rpc/worker.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "convert.hpp"
#include <condition_variable>
#include <deque>
#include <thread>
#include <atomic>

namespace logweaver::impl::rpc
{
    struct Limits {
        q::ChunkLimits native{8192, 1048576, 262144, 1000};
        unsigned block = 1000, workers = 3, queue = 24, queries = 6, pushes = 8;
        size_t event_bytes = 4 * 1024 * 1024;
    };
    using Result =
        std::variant<Failure, std::monostate, DatabaseState, q::QueryChunk, q::EventBatch, q::AttachmentChunk>;
    class Pool
    {
      public:
        using Action = std::function<Result(q::SQLiteQueryExecutor&)>;
        Pool(std::filesystem::path file, Limits limits, std::function<void()> progressProbe = {});
        ~Pool();
        kj::Promise<Result> submit(Action action);
        const Limits limits;
        std::atomic<unsigned> executing{}, cancelled{}, interrupted{}, skipped{};

      private:
        struct Job {
            Action action;
            kj::Own<kj::CrossThreadPromiseFulfiller<Result>> reply;
            Pool* pool;
        };
        void run(const std::filesystem::path&);
        const std::function<void()> progressProbe;
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<Job> jobs;
        std::atomic<bool> stop{};
        std::vector<std::thread> threads;
    };
} // namespace logweaver::impl::rpc
