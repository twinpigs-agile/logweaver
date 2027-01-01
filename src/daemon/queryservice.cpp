// File: src/daemon/queryservice.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "queryservice.hpp"

namespace logweaver::impl::daemon
{
    QueryService::QueryService(const std::filesystem::path& directory, Destination destination)
        : file(directory / "logweaver.db"), output(destination), thread([this](std::stop_token stop) { run(stop); })
    {
    }

    void QueryService::online(DatabaseState state)
    {
        committed = state;
        current.store(std::make_shared<rpc::Publisher>(state));
    }

    void QueryService::publish(void* context, int64_t watermark) noexcept
    {
        auto& self = *static_cast<QueryService*>(context);
        if (auto p = self.current.load()) {
            self.committed.last_ingestion_id = watermark;
            p->publish(self.committed);
        }
    }

    void QueryService::run(std::stop_token stop) noexcept
    {
        using namespace std::chrono_literals;
        bool reported = false;
        while (!stop.stop_requested()) {
            auto state = current.load();
            if (!state) {
                std::this_thread::sleep_for(10ms);
                continue;
            }
            try {
                auto io = kj::setupAsyncIo();
                rpc::Server server(io, file, *state);
                auto port = server.start();
                output.write(Level::info, Message("experimental query RPC listening on 127.0.0.1:%u", port).text);
                reported = false;
                while (!stop.stop_requested() && current.load() == state) {
                    io.provider->getTimer().afterDelay(5 * kj::MILLISECONDS).wait(io.waitScope);
                    if (server.listenerFailed())
                        throw std::runtime_error("RPC listener stopped");
                }
                server.shutdown();
            } catch (...) {
                if (!reported)
                    output.write(Level::error, "query RPC unavailable, retrying independently of collection");
                reported = true;
                for (int i = 0; i < 50 && !stop.stop_requested() && current.load() == state; ++i)
                    std::this_thread::sleep_for(20ms);
            }
        }
    }
} // namespace logweaver::impl::daemon
