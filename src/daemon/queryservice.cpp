// File: src/daemon/queryservice.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "queryservice.hpp"

namespace logweaver::impl::daemon
{
    QueryService::QueryService(const std::filesystem::path& directory, Destination destination)
        : file(directory / "logweaver.db"), output(destination), thread([this](std::stop_token stop) { run(stop); })
    {
    }

    QueryService::~QueryService() noexcept
    {
        thread.request_stop();
        offline();
        thread.join();
    }

    void QueryService::replace(std::shared_ptr<rpc::Publisher> next)
    {
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> signal;
        {
            std::lock_guard lock(mutex);
            current = std::move(next);
            signal = kj::mv(wake);
        }
        changed.notify_one();
        if (signal)
            signal->fulfill();
    }

    void QueryService::online(DatabaseState state)
    {
        committed = state;
        replace(std::make_shared<rpc::Publisher>(state));
    }

    void QueryService::publish(void* context, int64_t watermark) noexcept
    {
        // Only the application thread changes current or invokes the commit hook.
        auto& self = *static_cast<QueryService*>(context);
        if (self.current) {
            self.committed.last_ingestion_id = watermark;
            self.current->publish(self.committed);
        }
    }

    void QueryService::run(std::stop_token stop) noexcept
    {
        using namespace std::chrono_literals;
        bool reported = false;
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return stop.stop_requested() || current; });
            if (stop.stop_requested())
                return;
            auto state = current;
            lock.unlock();
            try {
                auto io = kj::setupAsyncIo();
                rpc::Server server(io, file, *state);
                auto port = server.start();
                auto generation = kj::newPromiseAndCrossThreadFulfiller<void>();
                {
                    std::lock_guard guard(mutex);
                    if (stop.stop_requested() || state != current)
                        continue;
                    wake = kj::mv(generation.fulfiller);
                }
                KJ_DEFER({
                    std::lock_guard guard(mutex);
                    wake = nullptr;
                });
                output.write(Level::info, Message("experimental query RPC listening on 127.0.0.1:%u", port).text);
                reported = false;
                generation.promise.exclusiveJoin(server.onFailure()).wait(io.waitScope);
                server.shutdown();
                std::lock_guard guard(mutex);
                if (!stop.stop_requested() && state == current)
                    throw std::runtime_error("RPC listener stopped");
            } catch (...) {
                if (!reported)
                    output.write(Level::error, "query RPC unavailable, retrying independently of collection");
                reported = true;
                lock.lock();
                changed.wait_for(lock, 1s, [&] { return stop.stop_requested() || current != state; });
            }
        }
    }
} // namespace logweaver::impl::daemon
