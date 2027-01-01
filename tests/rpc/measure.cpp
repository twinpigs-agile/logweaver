// File: tests/rpc/measure.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "support.hpp"
#include <algorithm>
#include <iostream>
#include <thread>

using namespace logweaver::impl::rpc;
using Clock = Tab::Clock;
using Samples = std::vector<double>;

static double micros(Clock::time_point start)
{
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

static void report(const char* name, Samples data)
{
    std::sort(data.begin(), data.end());
    auto n = data.size();
    std::cout << name << " n " << n << " median_us " << (data[(n - 1) / 2] + data[n / 2]) / 2 << " p95_us "
              << data[(n * 95 + 99) / 100 - 1] << " max_us " << data.back() << std::endl;
}

int main()
try {
    Files db;
    auto initial = db.seed(1000000, true);
    auto io = kj::setupAsyncIo();
    auto& w = io.waitScope;
    Publisher pub(initial);
    Server server(io, db.file, pub);
    Session client(io);
    KJ_REQUIRE(client.connect(server.start()) == initial);
    auto cache = std::make_shared<EventCache>();
    Tab tab(all, 100000, 0, q::Direction::ascending, cache), peer(all, 100, 0, q::Direction::ascending, cache);
    tab.reconnect(initial);
    peer.reconnect(initial);
    peer.start(client, Mode::initial);
    KJ_REQUIRE(ok(peer.wait(w)));
    auto begin = Clock::now();
    tab.start(client, Mode::initial);
    KJ_REQUIRE(ok(tab.wait(w)) && tab.gap());
    std::cout << "first_page_us " << micros(begin) << std::endl;

    Samples append, notices, cold, hit, partial, reuse, slide;
    auto ack = kj::newPromiseAndFulfiller<void>();
    int64_t seen{};
    Clock::time_point delivered;
    auto observer = client.observe([&](auto state) -> kj::Promise<void> {
        seen = state.last_ingestion_id;
        delivered = Clock::now();
        ack.fulfiller->fulfill();
        return kj::READY_NOW;
    });
    ack.promise.wait(w);
    for (int step = 1; step <= 100; ++step) {
        auto upper = 1000000 + 128 * step;
        auto sql =
            "BEGIN;WITH RECURSIVE a(i) AS (VALUES(" + std::to_string(upper - 127) +
            ") UNION ALL SELECT i+1 FROM a WHERE i<" + std::to_string(upper) +
            ") INSERT INTO events SELECT zeroblob(16),i,i,1,0,0,0,i,'host','app',1,2,4,'',"
            "printf('%048d',i),'raw',x'000102',NULL,i FROM a;UPDATE database_state SET last_ingestion_id=" +
            std::to_string(upper) + ";COMMIT";
        ack = kj::newPromiseAndFulfiller<void>();
        Clock::time_point published;
        std::jthread writer([&] {
            logweaver::impl::daemon::Sql(db.file).exec(sql.c_str());
            published = Clock::now();
            pub.publish({initial.database_id, upper});
        });
        ack.promise.wait(w);
        writer.join();
        KJ_REQUIRE(seen == upper);
        notices.push_back(std::chrono::duration<double, std::micro>(delivered - published).count());
        auto address = tab.entries().data();
        begin = Clock::now();
        tab.start(client, Mode::increment);
        KJ_REQUIRE(ok(tab.wait(w, Range::arrivals)));
        append.push_back(micros(begin));
        KJ_REQUIRE(tab.entries().data() == address && tab.acknowledged() == upper);
        if (step <= 9) {
            auto firstArrival = tab.entries(Range::arrivals).data();
            begin = Clock::now();
            tab.start(client, Mode::history);
            KJ_REQUIRE(ok(tab.wait(w)));
            auto elapsed = micros(begin);
            KJ_REQUIRE(firstArrival == tab.entries(Range::arrivals).data());
            if (step == 9) {
                KJ_REQUIRE(!tab.gap() && tab.joined(999999) == 1000000 && tab.joined(1000000) == 1000001);
                std::cout << "gap_last_page_us " << elapsed << std::endl;
                begin = Clock::now();
                int64_t sum = 0;
                for (int i = 0; i < 100000; ++i)
                    sum += tab.joined(999999 + i % 2);
                KJ_REQUIRE(sum == 100000050000LL);
                std::cout << "boundary_100k_us " << micros(begin) << std::endl;
            }
        }
    }
    for (auto r : {Range::history, Range::arrivals})
        std::cout << "entries " << tab.entries(r).size() << " bytes " << tab.entries(r).capacity() * sizeof(q::EventIndexEntry)
                  << std::endl;
    report("append128", append);
    report("publication", notices);

    auto events = [&](Tab& t, size_t first, Samples& data) {
        auto start = Clock::now();
        auto view = t.visible(client, Range::history, first, 100).wait(w);
        KJ_REQUIRE(view.current());
        auto& batch = std::get<q::EventBatch>(view.result);
        data.push_back(micros(start));
        KJ_REQUIRE(batch.results.size() == 100 &&
                   batch.results.front().event->ingestion_id == int64_t(first + 1));
        return batch.results.front().event;
    };
    auto& calls = server.metrics.eventCalls;
    EventPtr held;
    for (int i = 0; i < 100; ++i) {
        size_t first = i * 200;
        auto event = events(tab, first, cold);
        auto before = calls;
        KJ_REQUIRE(events(tab, first, hit) == event);
        if (!i) {
            held = event;
            for (int j = 0; j < 100; ++j)
                KJ_REQUIRE(events(peer, first, reuse) == event);
        }
        KJ_REQUIRE(before == calls);
        events(tab, first + 50, partial);
    }
    std::cout << "requests 400 calls " << calls << std::endl;
    auto before = calls;
    for (size_t i = 0; i < 500; ++i) {
        events(tab, 20000 + 10 * i, slide);
        KJ_REQUIRE(cache->size() <= 4096 && cache->bytes() <= 32 * 1024 * 1024);
    }
    KJ_REQUIRE(!tab.cached(initial.database_id, 1) && held->counter == 1);
    std::cout << "sliding_calls " << calls - before << " entries " << cache->size() << " bytes "
              << cache->bytes() << " held_message " << held->message.size() << std::endl;
    report("cold", cold);
    report("hit", hit);
    report("half", partial);
    report("second_tab", reuse);
    report("sliding", slide);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
}
