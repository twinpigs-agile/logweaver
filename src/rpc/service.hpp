// File: src/rpc/service.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "worker.hpp"
#include <capnp/rpc-twoparty.h>
#include <kj/async-io.h>

namespace logweaver::impl::rpc
{
    // Writer and event loop exchange one committed snapshot, never callbacks.
    class Publisher
    {
        std::mutex mutex;
        DatabaseState latest;

    public:
        explicit Publisher(DatabaseState initial) : latest(initial) {}
        void publish(DatabaseState committed)
        {
            std::lock_guard lock(mutex);
            latest = committed;
        }
        DatabaseState snapshot()
        {
            std::lock_guard lock(mutex);
            return latest;
        }
    };

    struct Usage {
        std::atomic<uint64_t> bytes{}, peak{};
        std::atomic<unsigned> queries{}, ordinary{}, observers{};
    };
    struct Metrics {
        Usage usage;
        unsigned active{}, sessions{}, connections{}, pushes{}, drains{}, finished{}, aborted{}, failures{},
            refused{};
    };

    class Server final : private kj::TaskSet::ErrorHandler
    {
    public:
        Server(kj::AsyncIoContext&, std::filesystem::path, Publisher&, Limits = {});
        ~Server() noexcept(false);
        unsigned start();
        void shutdown();
        bool listenerFailed() const { return failed; }
        Metrics metrics;
        Pool pool;
        DatabaseState current() const { return last; }
        kj::Promise<void> changed() { return updates.addBranch(); }

    private:
        void taskFailed(kj::Exception&&) override;
        kj::Promise<void> accept();
        kj::Promise<void> tick();
        kj::AsyncIoContext& io;
        Publisher& publication;
        DatabaseState last;
        kj::PromiseFulfillerPair<void> signal = kj::newPromiseAndFulfiller<void>();
        kj::ForkedPromise<void> updates = signal.promise.fork();
        uint64_t serial{};
        bool stopped{}, failed{};
        kj::Own<kj::ConnectionReceiver> listener;
        kj::TaskSet tasks;
    };
} // namespace logweaver::impl::rpc
