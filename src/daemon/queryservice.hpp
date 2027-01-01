// File: src/daemon/queryservice.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "output.hpp"
#include "../rpc/service.hpp"
#include <condition_variable>
#include <thread>

namespace logweaver::impl::daemon
{

    // Only the application thread changes the writer generation. The service
    // keeps its own reference until all old readers have stopped.
    class QueryService
    {
        std::filesystem::path file;
        Destination output;
        std::mutex mutex;
        std::condition_variable changed;
        std::shared_ptr<rpc::Publisher> current;
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> wake;
        void replace(std::shared_ptr<rpc::Publisher> next);
        DatabaseState committed{};
        std::jthread thread;
        void run(std::stop_token stop) noexcept;

    public:
        QueryService(const std::filesystem::path& directory, Destination destination);
        ~QueryService() noexcept;
        void online(DatabaseState state);
        void offline() noexcept { replace(nullptr); }
        static void publish(void*, int64_t watermark) noexcept;
    };
} // namespace logweaver::impl::daemon
