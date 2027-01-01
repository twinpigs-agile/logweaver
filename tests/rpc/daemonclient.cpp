// File: tests/rpc/daemonclient.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/rpc/viewer.hpp"
#include <kj/debug.h>
#include <chrono>
#include <iostream>

using namespace logweaver::impl;
using namespace logweaver::impl::rpc;
using namespace std::chrono;
static auto now()
{
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv)
try {
    if (argc != 4)
        return 2;
    auto port = std::stoul(argv[1]);
    int count = std::stoi(argv[2]), mode = std::stoi(argv[3]);
    auto io = kj::setupAsyncIo();
    auto& w = io.waitScope;
    auto until = [&](auto done) {
        auto deadline = steady_clock::now() + seconds(20);
        while (!done()) {
            KJ_REQUIRE(steady_clock::now() < deadline);
            io.provider->getTimer().afterDelay(250 * kj::MICROSECONDS).wait(w);
        }
    };
    Session session(io), peer(io);
    auto initial = session.connect(port);
    peer.connect(port);
    Input all{"time >= @1970-01-01T00:00Z"};
    Tab tab({all.program + " AND tag = 'n2'"}, 1000);
    tab.reconnect(initial);
    tab.start(session, Tab::Mode::initial);
    KJ_REQUIRE(std::holds_alternative<std::monostate>(tab.wait(w)));
    auto old = tab.committed(Tab::Range::arrivals);
    int64_t latest = -1, notified{};
    auto subscription = session.observe([&](DatabaseState state) -> kj::Promise<void> {
        KJ_REQUIRE(state.database_id == initial.database_id);
        latest = state.last_ingestion_id;
        notified = now();
        return kj::READY_NOW;
    });
    until([&] { return latest >= initial.last_ingestion_id; });
    auto start = latest;
    unsigned blocked{}, slow{};
    std::vector<std::unique_ptr<Session>> clients;
    std::vector<kj::Promise<Result>> calls;
    kj::Promise<void> delayed = nullptr;
    if (mode == 2) {
        delayed = peer.observe([&](DatabaseState) -> kj::Promise<void> {
            ++slow;
            return kj::NEVER_DONE;
        });
        until([&] { return slow == 1; });
        for (int i = 0; i < 4; ++i) {
            auto& c = clients.emplace_back(std::make_unique<Session>(io));
            c->connect(port);
            for (int j = 0; j < 4; ++j) {
                calls.push_back(
                    c->query(all, q::InitialRequest{j == 0 ? 5000u : 1u}, [&, j](Block block) -> kj::Promise<void> {
                        KJ_REQUIRE(block.final.has_value() == (j != 0));
                        ++blocked;
                        return kj::NEVER_DONE;
                    }));
            }
        }
        until([&] { return blocked == 16; });
        auto refused =
            session.query(all, q::InitialRequest{1}, [](Block) -> kj::Promise<void> { return kj::READY_NOW; })
                .wait(w);
        KJ_REQUIRE(std::get<Failure>(refused).kind == Kind::LIMIT);
    }
    std::cout << "ready" << std::endl;
    if (mode == 2) {
        until([&] { return latest > start; });
        calls.pop_back();
        clients.back()->close();
        clients.back()->connect(port);
    }
    while (tab.committed(Tab::Range::arrivals) < old + count) {
        auto previous = tab.acknowledged() ? tab.acknowledged() : tab.origin()->history;
        until([&] { return latest > previous; });
        auto signal = notified;
        auto watermark = latest;
        auto begin = now();
        auto before = tab.committed(Tab::Range::arrivals);
        kj::Promise<Result> background = nullptr;
        if (mode)
            background = peer.query(all, q::InitialRequest{mode ? 4500u : 1u},
                                    [](Block) -> kj::Promise<void> { return kj::READY_NOW; });
        tab.start(session, Tab::Mode::increment);
        KJ_REQUIRE(std::holds_alternative<std::monostate>(tab.wait(w, Tab::Range::arrivals)));
        auto selected = now();
        if (auto n = tab.committed(Tab::Range::arrivals) - before) {
            auto events = std::get<q::EventBatch>(tab.visible(session, Tab::Range::arrivals, before, n).wait(w).result);
            auto decoded = now();
            for (auto& pos : events.results) {
                auto e = pos.event;
                KJ_REQUIRE(e != nullptr && e->severity == Severity::info && e->tag == "n2");
                const auto entry = tab.entries(Tab::Range::arrivals)[before++];
                KJ_REQUIRE(entry.ingestion_id == e->ingestion_id && entry.time == e->time);
                KJ_REQUIRE(e->counter > 0 && e->storage_id != Uuid{} && e->pid > 0 && e->tid > 0);
                KJ_REQUIRE(e->time.ns == e->time_base.ns + e->monotonic.ns && e->received.ns > 0);
                KJ_REQUIRE(e->attachment.format == "binary" && e->attachment.size == 4);
                auto chunk = std::get<q::AttachmentChunk>(session.attachment({e->ingestion_id, 0, 10}).wait(w));
                KJ_REQUIRE(chunk.data == q::Binary({std::byte{0}, std::byte{255}, std::byte{1}, std::byte{0}}));
                std::cout << "event " << e->message << " " << (e->ingestion_id <= watermark ? signal : 0) << " "
                          << begin << " " << selected << " " << decoded << " " << e->ingestion_id << " "
                          << e->counter << " " << e->record_crc << " " << e->time.ns << " "
                          << e->utc_offset_minutes.value_or(9999) << " " << e->storage_id.high << " "
                          << e->storage_id.low << " " << e->received.ns - e->time.ns << std::endl;
            }
        }
        if (mode)
            KJ_REQUIRE(std::holds_alternative<std::monostate>(background.wait(w)));
    }
    if (mode == 2)
        KJ_REQUIRE(slow == 1);
    std::cout << "complete" << std::endl;
    subscription.wait(w);
    return 0;
} catch (const kj::Exception& e) {
    std::cerr << e.getDescription().cStr() << std::endl;
    return 1;
}
