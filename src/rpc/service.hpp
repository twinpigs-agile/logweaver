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
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> wake;

        friend class Server;
        kj::Promise<void> after(DatabaseState seen);
        void detach();

    public:
        explicit Publisher(DatabaseState initial) : latest(initial) {}
        void publish(DatabaseState committed)
        {
            kj::Own<kj::CrossThreadPromiseFulfiller<void>> signal;
            {
                std::lock_guard lock(mutex);
                if (latest == committed)
                    return;
                latest = committed;
                signal = kj::mv(wake);
            }
            if (signal)
                signal->fulfill();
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
#ifdef LOGWEAVER_RPC_TESTING
        unsigned eventCalls{}, commitWakes{};
        uint64_t eventPositions{};
        std::function<kj::Promise<void>()> delayEventReply;
        std::function<void()> beforeRearm, disconnected;
        Publisher* mirrorState{};
#endif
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
        kj::Promise<void> onFailure() { return kj::mv(failure.promise); }
        Metrics metrics;
        Pool pool;
        DatabaseState current() const { return last; }
        kj::Promise<void> changed() { return updates.addBranch(); }

    private:
        void taskFailed(kj::Exception&&) override;
        kj::Promise<void> accept();
        kj::Promise<void> listenForCommits();
        kj::AsyncIoContext& io;
        Publisher& publication;
        DatabaseState last;
        kj::PromiseFulfillerPair<void> signal = kj::newPromiseAndFulfiller<void>();
        kj::ForkedPromise<void> updates = signal.promise.fork();
        uint64_t serial{};
        kj::PromiseFulfillerPair<void> failure = kj::newPromiseAndFulfiller<void>();
        bool stopped{};
        kj::Own<kj::ConnectionReceiver> listener;
        kj::TaskSet tasks;
    };
} // namespace logweaver::impl::rpc
