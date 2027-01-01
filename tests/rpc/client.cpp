// File: tests/rpc/client.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/rpc/convert.hpp"
#include "../daemon/sql.hpp"
#include <capnp/rpc-twoparty.h>
#include <capnp/serialize-packed.h>
#include <kj/async-io.h>
#include <kj/debug.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <numeric>
#ifdef __linux__
#include <linux/tcp.h>
#include <netinet/in.h>
#endif

namespace logweaver::impl::rpc
{
    using Clock = std::chrono::steady_clock;
    using Ids = std::vector<int64_t>;
    Ids identifiers(std::span<const q::EventIndexEntry> entries)
    {
        Ids ids;
        ids.reserve(entries.size());
        for (auto entry : entries)
            ids.push_back(entry.ingestion_id);
        return ids;
    }
    using Reader = wire::LogReader::Client;
    using Wait = kj::WaitScope;
    constexpr auto all = "time >= @1970-01-01T00:00Z";
    double elapsed(Clock::time_point start)
    {
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }
    struct Origin {
        DatabaseState history{};
        int64_t now{}, upper{};
        int16_t minutes{};
        void save(wire::Start::Reader s)
        {
            history = decode(s.getHistory());
            now = s.getNow();
            minutes = s.getMinutes();
            upper = s.getUpper();
        }
        void write(wire::Coordinates::Builder b) const
        {
            auto s = b.initStart();
            encode(s.initHistory(), history);
            s.setNow(now);
            s.setMinutes(minutes);
            s.setUpper(upper);
        }
        bool operator==(const Origin&) const = default;
    };
    struct Gate {
        kj::PromiseFulfillerPair<void> reached = kj::newPromiseAndFulfiller<void>();
        kj::PromiseFulfillerPair<void> resume = kj::newPromiseAndFulfiller<void>();
        void wait(Wait& w) { reached.promise.wait(w); }
        void open() { resume.fulfiller->fulfill(); }
    };
    struct Page {
        Origin origin;
        std::vector<q::EventIndexEntry> entries;
        unsigned calls{}, pushes{}, finished{}, delay{}, fail{}, largest{};
        Gate gate;
        bool holdAccepted{};
        double accepted{};
        wire::Status status{};
        Clock::time_point start = Clock::now();
        double first{}, copy{};
    };
    class Receiver final : public wire::QueryReceiver::Server
    {
        Page& page;
        kj::Promise<void> accept(wire::QueryBlock::Reader b, bool final)
        {
            auto n = ++page.calls;
            KJ_REQUIRE(b.hasStart() == (n == 1));
            if (n == 1) {
                page.first = elapsed(page.start);
                page.origin.save(b.getStart());
            }
            auto append = [this, b, final, n] {
                KJ_REQUIRE(page.fail != n, "receiver failed");
                auto start = Clock::now();
                auto entries = b.getEntries();
                page.largest = std::max(page.largest, entries.size());
                for (auto entry : entries)
                    page.entries.push_back({entry.getIngestionId(), {entry.getUtcNs()}});
                page.copy += elapsed(start);
                if (final)
                    ++page.finished;
                else
                    ++page.pushes;
            };
            if (page.delay == n) {
                page.gate.reached.fulfiller->fulfill();
                return kj::mv(page.gate.resume.promise).then(kj::mv(append));
            }
            append();
            if (page.holdAccepted && n == 1) {
                page.accepted = elapsed(page.start);
                page.gate.reached.fulfiller->fulfill();
                return kj::mv(page.gate.resume.promise);
            }
            return kj::READY_NOW;
        }
        kj::Promise<void> push(PushContext c) override { return accept(c.getParams().getBlock(), false); }
        kj::Promise<void> drain(DrainContext) override { return kj::READY_NOW; }
        kj::Promise<void> finish(FinishContext c) override
        {
            page.status = c.getParams().getStatus();
            return accept(c.getParams().getBlock(), true);
        }

    public:
        explicit Receiver(Page& p) : page(p) {}
    };

    auto request(Reader& db, Page& page, uint64_t count, const char* program = all)
    {
        auto call = db.queryRequest();
        auto r = call.initRequest();
        r.initInput().setProgram(program);
        r.setLimit(count);
        r.setInitial(60);
        call.setReceiver(kj::heap<Receiver>(page));
        return call;
    }
    void success(auto response)
    {
        auto r = response.getResult();
        KJ_REQUIRE(r.isOk(), r.getError().getMessage());
    }
    DatabaseState state(Reader& db, Wait& wait)
    {
        auto response = db.getStateRequest().send().wait(wait);
        KJ_REQUIRE(!response.hasError());
        return decode(response.getState());
    }
    auto events(Reader& db, const Ids& ids)
    {
        auto call = db.getEventsRequest();
        auto list = call.initIds(ids.size());
        for (unsigned i = 0; i < ids.size(); ++i)
            list.set(i, ids[i]);
        return call.send();
    }
    auto range(Reader& db, int64_t id, uint64_t offset, uint64_t length)
    {
        auto call = db.readAttachmentRequest();
        auto x = call.initRequest();
        x.setIngestionId(id);
        x.setOffset(offset);
        x.setLength(length);
        return call.send();
    }
    void verifyEvents(Reader& db, Wait& w, q::SQLiteQueryExecutor& native, const Ids& ids)
    {
        auto response = events(db, ids).wait(w);
        auto result = response.getResult();
        KJ_REQUIRE(result.isEvents());
        auto expected = native.get_events(ids);
        auto slots = result.getEvents();
        KJ_REQUIRE(slots.size() == ids.size());
        for (unsigned i = 0; i < slots.size(); ++i) {
            auto& v = expected.results[i].event;
            KJ_REQUIRE(slots[i].isEvent() == bool(v));
            if (v)
                KJ_REQUIRE(decode(slots[i].getEvent()) == *v);
        }
    }
    void validation(Reader& db, Wait& w, const std::filesystem::path& path)
    {
        std::ifstream file(path);
        unsigned n = 0;
        for (std::string line; std::getline(file, line);) {
            if (line.ends_with('\r'))
                line.pop_back();
            if (line != "```weaveql")
                continue;
            std::string text;
            while (std::getline(file, line) && !line.starts_with("```"))
                text += line + "\n";
            auto call = db.validateRequest();
            auto r = call.initRequest();
            r.setProgram(text);
            if (++n == 5) {
                auto params = r.initParameters(3);
                params[0].setName("period");
                params[0].initType().setScalar(wire::Scalar::DURATION);
                params[1].setName("host");
                params[1].initType().setScalar(wire::Scalar::TEXT);
                params[2].setName("level");
                params[2].initType().setScalar(wire::Scalar::SEVERITY);
            }
            success(call.send().wait(w));
        }
        KJ_REQUIRE(n == 38);
        for (bool nav : {false, true}) {
            auto call = db.validateRequest();
            auto r = call.initRequest();
            const char* broken = "message = '\xc3\xa9' AND\n pid = ";
            r.setProgram(nav ? all : broken);
            if (nav)
                r.setNavigation(broken);
            auto response = call.send().wait(w);
            auto e = response.getResult().getError();
            KJ_REQUIRE(e.getNavigation() == nav && e.getCategory() == Kind::SYNTAX);
            try {
                if (nav)
                    (void)q::parse_expression(broken);
                else
                    (void)q::parse_program(broken);
                KJ_FAIL_REQUIRE("parsed");
            } catch (const q::SyntaxError& native) {
                KJ_REQUIRE(e.getCode() == unsigned(native.code) && e.getBegin() == native.span.begin &&
                           e.getEnd() == native.span.end && e.getLine() == native.span.line &&
                           e.getColumn() == native.span.column);
            }
        }
        auto invalid = db.validateRequest();
        auto x = invalid.initRequest();
        x.setProgram(all);
        auto p = x.initParameters(1)[0];
        p.setName("NOW");
        p.initType().setScalar(wire::Scalar::INTEGER);
        KJ_REQUIRE(invalid.send().wait(w).getResult().isError());
    }
    struct Notifications {
        std::vector<int64_t> values;
        Gate gate;
        bool slow{};
        kj::PromiseFulfillerPair<void> ready = kj::newPromiseAndFulfiller<void>();
    };
    class Observer final : public wire::DatabaseObserver::Server
    {
        Notifications& n;
        kj::Promise<void> changed(ChangedContext c) override
        {
            n.values.push_back(c.getParams().getState().getLastIngestionId());
            if (n.values.size() == 1 && n.slow) {
                n.gate.reached.fulfiller->fulfill();
                return kj::mv(n.gate.resume.promise);
            }
            if (n.ready.fulfiller->isWaiting())
                n.ready.fulfiller->fulfill();
            return kj::READY_NOW;
        }

    public:
        explicit Observer(Notifications& values) : n(values) {}
    };
    auto observe(Reader& db, Notifications& n, Wait& w)
    {
        auto call = db.observeRequest();
        call.setObserver(kj::heap<Observer>(n));
        return call.send().wait(w).getSubscription();
    }
    void insert(daemon::Sql& sql, int i)
    {
        auto id = std::to_string(i);
        sql.exec(("BEGIN; INSERT INTO events SELECT storage_id," + id +
                  ",1,1,1,0,0,1,'h','app',1,2,4,'','late','',X'',0," + id +
                  " FROM events WHERE ingestion_id=1; UPDATE database_state SET last_ingestion_id=" + id +
                  "; COMMIT")
                     .c_str());
    }
    Origin functional(Reader& db, Wait& w, const std::filesystem::path& file, const std::filesystem::path& examples,
                      Page& canceled, Notifications& disconnected)
    {
        q::SQLiteQueryExecutor native(file);
        auto initial = state(db, w);
        KJ_REQUIRE(initial == native.database_state() && initial.last_ingestion_id == 40);
        validation(db, w, examples);
        auto plan = q::analyze_text(all);
        for (unsigned n : {1, 3, 4, 6, 7, 39, 40}) {
            Page p;
            auto call = request(db, p, n);
            success(call.send().wait(w));
            auto local = native.execute(plan, q::InitialRequest{n});
            KJ_REQUIRE(p.origin.history == initial && p.origin.minutes == 60 && p.finished == 1 && p.largest <= 3);
            KJ_REQUIRE(p.entries == local.entries && p.pushes == (p.entries.size() - 1) / 3);
            KJ_REQUIRE((p.status == wire::Status::EXHAUSTED) == (n >= 39));
        }
        Page empty;
        success(request(db, empty, 3, "time >= @2100-01-01T00:00Z").send().wait(w));
        KJ_REQUIRE(empty.entries.empty() && empty.finished == 1 && empty.pushes == 0);
        Page bad;
        auto invalid = request(db, bad, 0).send().wait(w);
        KJ_REQUIRE(invalid.getResult().getError().getCategory() == Kind::COORDINATES && bad.calls == 0);
        Page bound;
        auto typed = request(db, bound, 2, "time >= @1970-01-01T00:00Z AND pid=$id");
        auto par = typed.getRequest().getInput().initParameters(1)[0];
        par.setName("Id");
        par.initType().setScalar(wire::Scalar::INTEGER);
        par.initValue().setInteger(23);
        success(typed.send().wait(w));
        KJ_REQUIRE(identifiers(bound.entries) == Ids({1, 2}));
        Page missing;
        auto noValue = request(db, missing, 1, "time >= @1970-01-01T00:00Z AND pid=$id");
        auto decl = noValue.getRequest().getInput().initParameters(1)[0];
        decl.setName("id");
        decl.initType().setScalar(wire::Scalar::INTEGER);
        KJ_REQUIRE(noValue.send().wait(w).getResult().getError().getCategory() == Kind::BINDING);
        Page boundNext;
        auto againTyped = request(db, boundNext, 2, "time >= @1970-01-01T00:00Z AND pid=$id");
        auto tr = againTyped.getRequest();
        auto tp = tr.getInput().initParameters(1)[0];
        tp.setName("Id");
        tp.initType().setScalar(wire::Scalar::INTEGER);
        tp.initValue().setInteger(23);
        auto tc = tr.initHistory();
        bound.origin.write(tc);
        tc.initPosition().setId(2);
        success(againTyped.send().wait(w));
        KJ_REQUIRE(boundNext.origin == bound.origin && identifiers(boundNext.entries) == Ids({4, 5}));
        Page baseline;
        success(request(db, baseline, 1).send().wait(w));
        auto origin = baseline.origin;
        for (bool down : {false, true}) {
            Page p;
            auto call = request(db, p, 1);
            auto r = call.getRequest();
            r.setDescending(down);
            r.getInput().setNavigation("severity >= @info");
            auto c = r.initHistory();
            origin.write(c);
            c.initPosition().setId(6);
            success(call.send().wait(w));
            KJ_REQUIRE(p.origin == origin && identifiers(p.entries) == Ids({down ? 5 : 7}));
        }
        for (auto stage : {1, 2, 3}) {
            Page p;
            p.delay = stage;
            auto pending = request(db, p, 9).send();
            p.gate.wait(w);
            Page other;
            success(request(db, other, 7).send().wait(w));
            KJ_REQUIRE(other.entries.size() == 7);
            verifyEvents(db, w, native, {2, 3, 1, 2, 90});
            KJ_REQUIRE(range(db, 1, 5, 20).wait(w).getResult().getChunk().getBytes().size() == 20);
            auto v = db.validateRequest();
            v.initRequest().setProgram(all);
            success(v.send().wait(w));
            KJ_REQUIRE(state(db, w) == initial);
            KJ_REQUIRE(!pending.poll(w) && p.calls == unsigned(stage) && !p.finished &&
                       p.entries.size() == size_t(stage - 1) * 3);
            p.gate.open();
            success(pending.wait(w));
            KJ_REQUIRE(identifiers(p.entries) == Ids({1, 2, 4, 5, 6, 7, 8, 9, 10}) && p.finished == 1);
        }
        Page overflow;
        auto failed =
            request(db, overflow, 40, "time >= @1970-01-01T00:00Z AND SUM([counter, 9223372036854775795]) > 0")
                .send()
                .wait(w);
        KJ_REQUIRE(failed.getResult().isError() && !overflow.finished && !overflow.entries.empty());
        Page fail;
        fail.fail = 2;
        bool rejected = false;
        try {
            (void)request(db, fail, 10).send().wait(w);
        } catch (const kj::Exception&) {
            rejected = true;
        }
        KJ_REQUIRE(rejected && !fail.finished && fail.entries.size() == 3);
        verifyEvents(db, w, native, {});
        verifyEvents(db, w, native, {4});
        verifyEvents(db, w, native, Ids(1000, 1));
        for (auto ids : {Ids(1001, 1), Ids({4, 1}), Ids(4, 4)}) {
            auto reply = events(db, ids).wait(w);
            KJ_REQUIRE(reply.getResult().getError().getCategory() == Kind::LIMIT);
        }
        for (q::AttachmentRequest x : std::vector<q::AttachmentRequest>{
                 {1, 0, 999999}, {1, 500, 50}, {1, 1048573, 10}, {1, 1048576, 5}, {2, 0, 3}, {5, 0, 1}}) {
            auto r = range(db, x.ingestion_id, x.offset, x.length).wait(w);
            auto chunk = r.getResult().getChunk();
            auto target = native.read_attachment(x);
            KJ_REQUIRE(chunk.getOffset() == target.offset && chunk.getTotal() == target.total_size);
            KJ_REQUIRE(chunk.getBytes() == bytes(target.data));
        }
        KJ_REQUIRE(range(db, 2, 4, 1).wait(w).getResult().getError().getCategory() == Kind::RANGE);
        Page zero;
        auto inc = request(db, zero, 2);
        auto z = inc.getRequest().initIncrement();
        origin.write(z);
        z.setAcknowledged(40);
        success(inc.send().wait(w));
        KJ_REQUIRE(zero.entries.empty() && zero.origin.upper == 40);

        daemon::Sql writer(file);
        Notifications slow, fast;
        slow.slow = true;
        auto a = observe(db, slow, w);
        slow.gate.wait(w);
        auto b = observe(db, fast, w);
        fast.ready.promise.wait(w);
        fast.ready = kj::newPromiseAndFulfiller<void>();
        for (int i = 41; i <= 45; i++) {
            insert(writer, i);
            KJ_REQUIRE(state(db, w).last_ingestion_id == i);
        }
        while (fast.values.back() != 45) {
            fast.ready.promise.wait(w);
            fast.ready = kj::newPromiseAndFulfiller<void>();
        }
        KJ_REQUIRE(slow.values == Ids({40}));
        slow.gate.open();
        slow.ready.promise.wait(w);
        KJ_REQUIRE(slow.values == Ids({40, 45}));
        a.unsubscribeRequest().send().wait(w);
        Page part;
        auto delta = request(db, part, 2);
        auto dc = delta.getRequest().initIncrement();
        origin.write(dc);
        dc.setAcknowledged(40);
        success(delta.send().wait(w));
        KJ_REQUIRE(identifiers(part.entries) == Ids({41, 42}) && part.origin.upper == 45 && part.status == wire::Status::MORE_PAGES);
        insert(writer, 46);
        KJ_REQUIRE(state(db, w).last_ingestion_id == 46);
        Page tail;
        auto retry = request(db, tail, 3);
        auto rc = retry.getRequest().initRetryIncrement();
        part.origin.write(rc);
        rc.setAcknowledged(40);
        rc.setRemaining(3);
        rc.initPosition().setId(42);
        success(retry.send().wait(w));
        KJ_REQUIRE(identifiers(tail.entries) == Ids({43, 44, 45}) && tail.origin == part.origin);
        Page filtered;
        auto filter = request(db, filtered, 5, "time >= @1970-01-01T00:00Z AND severity = @fatal");
        auto fc = filter.getRequest().initIncrement();
        origin.write(fc);
        fc.setAcknowledged(45);
        success(filter.send().wait(w));
        KJ_REQUIRE(filtered.entries.empty() && filtered.origin.upper == 46 &&
                   filtered.status == wire::Status::EXHAUSTED);
        fast.ready.promise.wait(w);
        KJ_REQUIRE(slow.values.size() == 2);
        b = nullptr;
        writer.exec("DELETE FROM events WHERE ingestion_id=2");
        verifyEvents(db, w, native, {2, 1, 2});
        KJ_REQUIRE(range(db, 2, 0, 1).wait(w).getResult().getError().getCategory() == Kind::MISSING);
        Page history;
        auto h = request(db, history, 80);
        auto hc = h.getRequest().initHistory();
        origin.write(hc);
        hc.initPosition().setId(2);
        success(h.send().wait(w));
        KJ_REQUIRE(history.entries.front().ingestion_id == 4 && history.entries.back().ingestion_id == 40);
        auto sub = observe(db, disconnected, w);
        disconnected.ready.promise.wait(w);

        canceled.delay = 1;
        Page held;
        held.delay = 1;
        auto other = request(db, held, 8).send();
        held.gate.wait(w);
        {
            auto drop = request(db, canceled, 40).send();
            canceled.gate.wait(w);
            Page refused;
            KJ_REQUIRE(request(db, refused, 1).send().wait(w).getResult().getError().getCategory() == Kind::LIMIT);
        }
        Page replacement;
        success(request(db, replacement, 1).send().wait(w));
        held.gate.open();
        success(other.wait(w));
        KJ_REQUIRE(state(db, w).last_ingestion_id == 46);
        canceled.gate.open();
        Page again;
        success(request(db, again, 1).send().wait(w));
        KJ_REQUIRE(identifiers(again.entries) == Ids({1}) && !canceled.finished);
        return origin;
    }
    // Measure only our own fixture socket. Standalone schema sizes exclude RPC overhead.
    struct Traffic {
        uint64_t sent{}, received{};
    };
    Traffic traffic(kj::AsyncIoStream& stream)
    {
#ifdef __linux__
        tcp_info info{};
        unsigned length = sizeof(info);
        stream.getsockopt(IPPROTO_TCP, TCP_INFO, &info, &length);
        return [length]<class T>(const T& value) -> Traffic {
            if constexpr (requires {
                              value.tcpi_bytes_sent;
                              value.tcpi_bytes_received;
                          }) {
                if (length >= offsetof(T, tcpi_bytes_sent) + sizeof(value.tcpi_bytes_sent))
                    return {value.tcpi_bytes_sent, value.tcpi_bytes_received};
            }
            return {};
        }(info);
#else
        (void)stream;
        return {};
#endif
    }
    void measure(Reader& db, Wait& w, const std::filesystem::path& file, int rows, unsigned block, double connect,
                 Page& canceled, kj::AsyncIoStream& stream, Reader& peer, bool remoteFirst)
    {
        q::ChunkLimits limits;
        limits.max_entries = 8192;
        q::SQLiteQueryExecutor native(file, limits);
        auto t = Clock::now();
        for (int i = 0; i < 40; ++i)
            (void)state(db, w);
        double round = elapsed(t) / 40;
        auto plan = q::analyze_text(all);
        std::vector<q::EventIndexEntry> local;
        q::QueryRequest next = q::InitialRequest{uint64_t(rows)};
        auto compare = [&] {
            auto start = Clock::now();
            for (;;) {
                auto c = native.execute(plan, next);
                local.insert(local.end(), c.entries.begin(), c.entries.end());
                if (!c.next)
                    break;
                next = *c.next;
            }
            return elapsed(start);
        };
        double nativeUs = 0;
        if (!remoteFirst)
            nativeUs = compare();
        auto before = traffic(stream);
        Page p;
        p.start = Clock::now();
        success(request(db, p, rows).send().wait(w));
        auto total = elapsed(p.start);
        auto after = traffic(stream);
        if (after.received)
            std::cout << "tcp " << rows << " " << block << " " << after.sent - before.sent << " "
                      << after.received - before.received << std::endl;
        if (remoteFirst)
            nativeUs = compare();
        KJ_REQUIRE(p.entries == local && p.entries.size() == unsigned(rows) && p.largest <= block);
        std::cout << "select " << rows << " " << block << " " << connect << " " << round << " " << nativeUs << " "
                  << p.first << " " << total << " " << p.copy << " " << p.calls << " " << p.entries.capacity() * sizeof(q::EventIndexEntry)
                  << std::endl;
        auto codec = [](auto& message, auto root, bool report = true) {
            using T = typename decltype(root)::Builds;
            auto start = Clock::now();
            auto data = capnp::messageToFlatArray(message);
            capnp::FlatArrayMessageReader reader(data);
            auto read = reader.getRoot<T>().totalSize();
            auto ordinary = elapsed(start);
            start = Clock::now();
            kj::VectorOutputStream out;
            capnp::writePackedMessage(out, message);
            kj::ArrayInputStream in(out.getArray());
            capnp::PackedMessageReader packed(in);
            auto unpacked = packed.getRoot<T>().totalSize();
            auto packedUs = elapsed(start);
            KJ_REQUIRE(unpacked.wordCount == read.wordCount);
            if (!report)
                return;
            std::cout << " " << data.size() * 8 << " " << ordinary << " " << out.getArray().size() << " "
                      << packedUs;
        };
        capnp::MallocMessageBuilder msg;
        auto b = msg.initRoot<wire::QueryBlock>();
        t = Clock::now();
        auto data = b.initEntries(block);
        for (unsigned i = 0; i < block; ++i) {
            data[i].setIngestionId(i + 1);
            data[i].setUtcNs(i + 2);
        }
        std::cout << "entries " << block << " " << elapsed(t);
        codec(msg, b, false);
        codec(msg, b);
        std::cout << std::endl;
        if (block == 1000) {
            for (int n : {1, 10, 50, 100, 500, 1000}) {
                Ids ids(n);
                std::iota(ids.begin(), ids.end(), 1);
                t = Clock::now();
                auto batch = native.get_events(ids);
                auto cost = elapsed(t);
                before = traffic(stream);
                t = Clock::now();
                auto response = events(db, ids).wait(w);
                auto slots = response.getResult().getEvents();
                for (auto slot : slots)
                    (void)decode(slot.getEvent());
                auto rpc = elapsed(t);
                after = traffic(stream);
                if (after.received)
                    std::cout << "tcp-events " << rows << " " << n << " " << after.sent - before.sent << " "
                              << after.received - before.received << std::endl;
                capnp::MallocMessageBuilder message;
                auto root = message.initRoot<wire::EventsResult>();
                t = Clock::now();
                encode(root, batch, 4194304);
                std::cout << "events " << rows << " " << n << " " << cost << " " << rpc << " " << elapsed(t);
                codec(message, root);
                std::cout << std::endl;
            }
            t = Clock::now();
            for (int i = 0; i < 4; ++i)
                KJ_REQUIRE(range(db, 1, i * 262144, 262144).wait(w).getResult().getChunk().getBytes().size() ==
                           262144);
            std::cout << "attachment " << rows << " " << elapsed(t) << std::endl;
            Page one, two;
            t = Clock::now();
            auto r1 = request(db, one, rows).send();
            auto r2 = request(db, two, rows).send();
            success(r1.wait(w));
            success(r2.wait(w));
            std::cout << "concurrent " << rows << " " << elapsed(t) << std::endl;
        }
        Page left, right;
        t = Clock::now();
        auto a = request(db, left, rows).send();
        auto bPeer = request(peer, right, rows).send();
        success(a.wait(w));
        success(bPeer.wait(w));
        std::cout << "multi " << rows << " " << block << " " << elapsed(t) << std::endl;
        KJ_REQUIRE(left.entries == local && right.entries == local);
        Page view;
        view.holdAccepted = true;
        view.start = Clock::now();
        double completion{};
        auto running = request(db, view, rows)
                           .send()
                           .then([&](auto response) {
                               success(kj::mv(response));
                               completion = elapsed(view.start);
                           })
                           .eagerlyEvaluate(nullptr);
        view.gate.wait(w);
        KJ_REQUIRE(view.entries.size() >= 200);
        auto visible = events(db, identifiers(std::span(view.entries).first(100)));
        std::vector<q::RetrievedEvent> retained;
        auto keep = [&](auto response) {
            auto slots = response.getResult().getEvents();
            KJ_REQUIRE(slots.size() == 100);
            for (auto slot : slots) {
                auto event = decode(slot.getEvent());
                const auto entry = view.entries[retained.size()];
                KJ_REQUIRE(event.ingestion_id == entry.ingestion_id && event.time == entry.time);
                retained.push_back(std::move(event));
            }
        };
        keep(visible.wait(w));
        auto first = elapsed(view.start);
        auto secondStart = Clock::now();
        auto second = events(db, identifiers(std::span(view.entries).subspan(100, 100)));
        view.gate.open();
        keep(second.wait(w));
        auto additional = elapsed(secondStart);
        KJ_REQUIRE(range(db, retained.front().ingestion_id, 0, 262144).wait(w).getResult().isChunk());
        running.wait(w);
        std::cout << "viewer " << rows << " " << block << " " << view.first << " " << view.accepted << " " << first
                  << " " << additional << " " << completion << std::endl;
        KJ_REQUIRE(view.entries == local && retained.size() == 200);
        Page held;
        held.holdAccepted = true;
        auto live = request(db, held, rows).send();
        held.gate.wait(w);
        canceled.delay = 1;
        {
            auto op = request(db, canceled, rows).send();
            canceled.gate.wait(w);
            auto delay = Clock::now();
            (void)state(db, w);
            auto visible = events(db, identifiers(std::span(held.entries).first(100))).wait(w);
            KJ_REQUIRE(visible.getResult().isEvents());
            std::cout << "slow " << rows << " " << block << " " << elapsed(delay) << std::endl;
            t = Clock::now();
        }
        Page replacement;
        success(request(db, replacement, 1).send().wait(w));
        std::cout << "cancel-fence " << rows << " " << block << " " << elapsed(t) << std::endl;
        canceled.gate.open();
        held.gate.open();
        success(live.wait(w));
    }
} // namespace logweaver::impl::rpc

int main(int argc, char** argv)
try {
    using namespace logweaver::impl::rpc;
    if (argc != 7)
        return 2;
    int port = std::stoi(argv[1]);
    KJ_REQUIRE(port > 0 && port < 65536);
    auto file = std::filesystem::path(argv[2]) / "first" / "logweaver.db";
    bool test = std::string_view(argv[5]) == "test";
    Origin saved;
    for (int i = 0; i < (test ? 3 : 1); ++i) {
        std::vector<std::unique_ptr<Page>> pages;
        Page canceled, early, dropped;
        Notifications disconnected;
        auto io = kj::setupAsyncIo();
        auto& w = io.waitScope;
        auto t = Clock::now();
        if (i == 2) {
            std::ifstream endpoint(file.parent_path().parent_path() / "second.port");
            endpoint >> port;
            KJ_REQUIRE(port > 0 && port < 65536);
        }
        auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", port).wait(w);
        auto stream = addr->connect().wait(w);
        capnp::TwoPartyClient client(*stream);
        auto db = client.bootstrap().castAs<wire::LogReader>();
        if (!test) {
            auto connect = elapsed(t);
            auto another = addr->connect().wait(w);
            capnp::TwoPartyClient second(*another);
            auto peer = second.bootstrap().castAs<wire::LogReader>();
            auto count = std::string_view(argv[5]).starts_with("series") ? 6 : 1;
            // Cancelled streaming callbacks can still arrive until the connection closes.
            for (int trial = 0; trial < count; ++trial) {
                std::cout << "trial " << argv[5] << " " << trial << std::endl;
                pages.push_back(std::make_unique<Page>());
                measure(db, w, file, std::stoi(argv[3]), std::stoul(argv[4]), connect, *pages.back(), *stream, peer,
                        trial % 2);
            }
            continue;
        }
        if (i == 0) {
            {
                auto op = request(db, early, 40).send();
            }
            KJ_REQUIRE(!early.calls);
            saved = functional(db, w, file, argv[6], canceled, disconnected);
        } else {
            Page p;
            auto call = request(db, p, 3);
            auto c = call.getRequest().initRetryHistory();
            saved.write(c);
            c.setRemaining(2);
            c.initPosition().setId(1);
            auto result = call.send().wait(w);
            if (i == 1) {
                success(kj::mv(result));
                KJ_REQUIRE(identifiers(p.entries) == Ids({4, 5}) && p.origin == saved);
                auto sub = observe(db, disconnected, w);
                disconnected.ready.promise.wait(w);
                dropped.delay = 1;
                auto pending = request(db, dropped, 40).send();
                dropped.gate.wait(w);
                stream->shutdownWrite();
            } else
                KJ_REQUIRE(result.getResult().getError().getCategory() == Kind::MISMATCH && p.calls == 0);
        }
    }
    return 0;
} catch (const kj::Exception& e) {
    std::cerr << e.getDescription().cStr() << std::endl;
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
