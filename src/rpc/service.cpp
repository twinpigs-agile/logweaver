// File: src/rpc/service.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "service.hpp"
#include <kj/debug.h>
#include <algorithm>
#include <climits>
namespace logweaver::impl::rpc
{
    namespace
    {
        using Counter = std::atomic<unsigned> Usage::*;
        struct Reservation {
            Usage& global;
            std::shared_ptr<Usage> local;
            Counter count;
            uint64_t bytes;
            Reservation(Usage& g, std::shared_ptr<Usage> l, Counter c, unsigned per, unsigned total, uint64_t size,
                        const Limits& limits)
                : global(g), local(std::move(l)), count(c), bytes(size)
            {
                // Only the KJ owner admits work. A worker can release the last reference.
                if ((global.*count) >= total || ((*local).*count) >= per ||
                    bytes > limits.client_bytes - local->bytes || bytes > limits.total_bytes - global.bytes)
                    throw Failure{Kind::LIMIT, "RPC capacity exhausted"};
                for (auto u : {&global, local.get()}) {
                    ++(u->*count);
                    auto used = u->bytes.fetch_add(bytes) + bytes;
                    if (used > u->peak)
                        u->peak = used;
                }
            }
            ~Reservation()
            {
                for (auto u : {&global, local.get()}) {
                    u->bytes -= bytes;
                    --(u->*count);
                }
            }
        };
        using Hold = std::shared_ptr<Reservation>;
        struct Delivery final : wire::Delivery::Server {
            Hold hold;
            explicit Delivery(Hold h) : hold(std::move(h)) {}
        };

        class Watch final : public wire::Subscription::Server
        {
            rpc::Server& server;
            Hold hold;
            wire::DatabaseObserver::Client observer;
            std::optional<DatabaseState> sent;
            kj::Promise<void> task = nullptr;
            kj::Promise<void> notify()
            {
                auto state = server.current();
                if (sent == state)
                    return server.changed().then([this] { return notify(); });
                sent = state;
                auto call = observer.changedRequest();
                encode(call.initState(), state);
                return call.send().then([this](auto&&) { return notify(); });
            }
            void close()
            {
                hold.reset();
                observer = nullptr;
            }
            kj::Promise<void> unsubscribe(UnsubscribeContext) override
            {
                task = nullptr;
                close();
                return kj::READY_NOW;
            }

        public:
            Watch(rpc::Server& s, Hold h, wire::DatabaseObserver::Client o)
                : server(s), hold(std::move(h)), observer(kj::mv(o))
            {
                task = notify().eagerlyEvaluate([this](kj::Exception&&) { close(); });
            }
        };

        class Reader final : public wire::LogReader::Server
        {
            rpc::Server& server;
            Pool& pool;
            Metrics& metrics;
            const Limits& limits;
            uint64_t client;
            unsigned active{};
            std::shared_ptr<Usage> usage = std::make_shared<Usage>();
            Hold reserve(Counter c, unsigned per, unsigned total, uint64_t size)
            {
                return std::make_shared<Reservation>(metrics.usage, usage, c, per, total, size, limits);
            }
            Hold ordinary(uint64_t bytes)
            {
                return reserve(&Usage::ordinary, limits.ordinary, limits.total_ordinary, bytes + 4096);
            }
            uint64_t check(wire::Input::Reader in)
            {
                auto size = in.totalSize().wordCount;
                if (size > limits.input_bytes / 8 || in.getParameters().size() > limits.parameters)
                    throw Failure{Kind::LIMIT, "Query input too large"};
                unsigned left = limits.nodes;
                auto visit = [&](auto&& self, auto x, unsigned depth) -> void {
                    if (!left || depth > limits.depth)
                        throw Failure{Kind::LIMIT, "Parameter complexity limit"};
                    --left;
                    if (x.isTuple())
                        for (auto t : x.getTuple())
                            self(self, t, depth + 1);
                    if (x.isList()) {
                        if constexpr (std::is_same_v<decltype(x), wire::Type::Reader>)
                            self(self, x.getList(), depth + 1);
                        else
                            for (auto v : x.getList())
                                self(self, v, depth + 1);
                    }
                };
                for (auto p : in.getParameters()) {
                    visit(visit, p.getType(), 0);
                    if (p.hasValue())
                        visit(visit, p.getValue(), 0);
                }
                return 32 * size + uint64_t(limits.nodes - left) * 512;
            }
            // Owned by the query promise. Only the selection crosses the worker boundary.
            struct Page {
                Reader& owner;
                Hold hold;
                QueryContext context;
                wire::QueryReceiver::Client receiver;
                std::shared_ptr<Selection> selection;
                std::optional<q::QueryChunk> chunk;
                std::vector<q::EventIndexEntry> pending;
                size_t offset{};
                unsigned outstanding{};
                bool first = true, complete = false;
                Page(Reader& reader, QueryContext c, Selection input, Hold h)
                    : owner(reader), hold(std::move(h)), context(c), receiver(c.getParams().getReceiver()),
                      selection(std::make_shared<Selection>(std::move(input)))
                {
                    pending.reserve(owner.pool.limits.block);
                    ++owner.active;
                    ++owner.metrics.active;
                }
                ~Page()
                {

                    --owner.active;
                    --owner.metrics.active;
                    if (!complete)
                        ++owner.metrics.aborted;
                }
                void fill(wire::QueryBlock::Builder block)
                {
                    if (first) {
                        encode(block.initStart(), chunk->start);
                        first = false;
                    }
                    auto entries = block.initEntries(pending.size());
                    for (unsigned i = 0; i < entries.size(); ++i) {
                        entries[i].setIngestionId(pending[i].ingestion_id);
                        entries[i].setUtcNs(pending[i].time.ns);
                    }
                    pending.clear();
                }
                kj::Promise<void> read()
                {
                    return owner.pool
                        .submit([s = selection](auto& db) -> Result { return s->next(db); }, owner.client, hold)
                        .then([this](Result&& value) -> kj::Promise<void> {
                            if (auto f = std::get_if<Failure>(&value)) {
                                encode(context.getResults().initResult().initError(), *f);
                                // Finish is reserved for success. Fence any provisional
                                // callbacks before reporting a late native failure.
                                if (outstanding)
                                    return receiver.drainRequest().send().ignoreResult();
                                return kj::READY_NOW;
                            }
                            chunk.emplace(std::get<q::QueryChunk>(std::move(value)));
                            offset = 0;
                            return deliver();
                        });
                }
                kj::Promise<void> deliver()
                {
                    auto& entries = chunk->entries;
                    auto count = std::min(owner.pool.limits.block - pending.size(), entries.size() - offset);
                    pending.insert(pending.end(), entries.begin() + offset, entries.begin() + offset + count);
                    offset += count;
                    if (offset == entries.size() && chunk->status != q::PageStatus::more_in_page) {
                        auto request = receiver.finishRequest();
                        fill(request.initBlock());
                        request.setStatus(chunk->status == q::PageStatus::more_pages ? wire::Status::MORE_PAGES
                                                                                     : wire::Status::EXHAUSTED);
                        chunk.reset();
                        return request.send().ignoreResult().then([this] {
                            context.getResults().initResult().setOk();
                            complete = true;
                            ++owner.metrics.finished;
                        });
                    }
                    if (pending.size() == owner.pool.limits.block) {
                        auto request = receiver.pushRequest();
                        fill(request.initBlock());
                        ++owner.metrics.pushes;
                        return request.send()
                            .then([this]() -> kj::Promise<void> {
                                // Streaming readiness is a byte window, not a bound on callback count.
                                if (++outstanding == owner.pool.limits.pushes) {
                                    outstanding = 0;
                                    ++owner.metrics.drains;
                                    return receiver.drainRequest().send().ignoreResult();
                                }
                                return kj::READY_NOW;
                            })
                            .then([this] { return deliver(); });
                    }
                    selection->request = *chunk->next;
                    chunk.reset();
                    return read();
                }
            };
            kj::Promise<void> query(QueryContext c) override
            {
                try {
                    auto input = c.getParams().getRequest();
                    const auto cost = check(input.getInput()) + 8192 + queryPayloadBytes(limits);
                    if (active >= limits.queries || metrics.active >= limits.total_queries)
                        throw Failure{Kind::LIMIT, "Query capacity exhausted"};
                    // A cancelled job may still own bytes after its page slot reopens.
                    auto hold = reserve(&Usage::queries, UINT_MAX, UINT_MAX, cost);
                    auto page = kj::heap<Page>(*this, c, decode(input), std::move(hold));
                    c.releaseParams();
                    return page->read().attach(kj::mv(page));
                } catch (const Failure& f) {
                    encode(c.getResults().initResult().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> getState(GetStateContext c) override
            {
                try {
                    auto h = ordinary(0);
                    return pool.submit([](auto& db) -> Result { return db.database_state(); }, client, h)
                        .then([this, c, h](Result&& r) mutable {
                            if (auto f = std::get_if<Failure>(&r))
                                encode(c.getResults().initError(), *f);
                            else {
                                auto state = std::get<DatabaseState>(r);
                                encode(c.getResults().initState(), state);
#ifdef LOGWEAVER_RPC_TESTING
                                if (metrics.mirrorState)
                                    metrics.mirrorState->publish(state);
#endif
                            }
                        });
                } catch (const Failure& f) {
                    encode(c.getResults().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> getEvents(GetEventsContext c) override
            {
                try {
                    auto input = c.getParams().getIds();
#ifdef LOGWEAVER_RPC_TESTING
                    ++metrics.eventCalls;
                    metrics.eventPositions += input.size();
#endif
                    if (input.size() > limits.native.max_event_ids)
                        throw Failure{Kind::LIMIT, "Request fewer event IDs", unsigned(q::ExecutionErrorCode::request_limit)};
                    auto budget = input.size() == 1 ? limits.single_bytes : limits.event_bytes;
                    auto native = input.size() == 1 ? limits.single_bytes + sizeof(q::RetrievedEvent)
                                                    : limits.native.max_event_bytes;
                    auto hold = ordinary(native + 2 * budget + uint64_t(input.size()) * 128);
                    std::vector<int64_t> ids;
                    ids.reserve(input.size());
                    for (auto id : input)
                        ids.push_back(id);
                    c.releaseParams();
                    auto response = pool
                        .submit(
                            [ids = std::move(ids), native](auto& db) -> Result {
                                return db.bounded_events(ids, static_cast<size_t>(native));
                            },
                            client, hold)
                        .then([c, hold, budget](Result&& r) mutable {
                            auto out = c.getResults().initResult();
                            if (auto f = std::get_if<Failure>(&r))
                                encode(out.initError(), *f);
                            else {
                                encode(out, std::get<q::EventBatch>(r), static_cast<size_t>(budget));
                                if (out.isEvents())
                                    c.getResults().setDelivery(kj::heap<Delivery>(hold));
                            }
                        });
#ifdef LOGWEAVER_RPC_TESTING
                    if (metrics.delayEventReply)
                        return response.then([delay = metrics.delayEventReply] { return delay(); });
#endif
                    return response;
                } catch (const Failure& f) {
                    encode(c.getResults().initResult().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> readAttachment(ReadAttachmentContext c) override
            {
                try {
                    auto x = c.getParams().getRequest();
                    q::AttachmentRequest request{x.getIngestionId(), x.getOffset(), x.getLength()};
                    auto hold =
                        ordinary(3 * std::min<uint64_t>(request.length, limits.native.max_attachment_bytes));
                    c.releaseParams();
                    return pool
                        .submit([request](auto& db) -> Result { return db.read_attachment(request); }, client, hold)
                        .then([c, hold](Result&& r) mutable {
                            auto out = c.getResults().initResult();
                            if (auto f = std::get_if<Failure>(&r)) {
                                encode(out.initError(), *f);
                                return;
                            }
                            auto& value = std::get<q::AttachmentChunk>(r);
                            auto b = out.initChunk();
                            b.setTotal(value.total_size);
                            b.setOffset(value.offset);
                            b.setBytes(bytes(value.data));
                            c.getResults().setDelivery(kj::heap<Delivery>(hold));
                        });
                } catch (const Failure& f) {
                    encode(c.getResults().initResult().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> validate(ValidateContext c) override
            {
                try {
                    auto h = ordinary(check(c.getParams().getRequest()));
                    auto input = decode(c.getParams().getRequest(), true);
                    c.releaseParams();
                    return pool
                        .submit(
                            [input = std::move(input)](auto&) mutable -> Result {
                                Selection s{std::move(input)};
                                s.analyze(true);
                                return std::monostate{};
                            },
                            client, h)
                        .then([c, h](Result&& r) mutable {
                            auto out = c.getResults().initResult();
                            if (auto f = std::get_if<Failure>(&r))
                                encode(out.initError(), *f);
                            else
                                out.setOk();
                        });
                } catch (const Failure& f) {
                    encode(c.getResults().initResult().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> observe(ObserveContext c) override
            {
                try {
                    auto h = reserve(&Usage::observers, limits.observers, limits.total_observers, 4096);
                    c.getResults().setSubscription(
                        kj::heap<Watch>(server, std::move(h), c.getParams().getObserver()));
                    return kj::READY_NOW;
                } catch (const Failure&) {
                    KJ_FAIL_REQUIRE("Observer capacity");
                }
            }

        public:
            Reader(rpc::Server& s, uint64_t id)
                : server(s), pool(s.pool), metrics(s.metrics), limits(pool.limits), client(id)
            {
            }
        };

        struct Connection {
            Metrics& metrics;
            kj::Own<kj::AsyncIoStream> stream;
            capnp::TwoPartyServer rpcServer;
            Connection(Server& server, uint64_t id, kj::Own<kj::AsyncIoStream> socket)
                : metrics(server.metrics), stream(kj::mv(socket)), rpcServer(kj::heap<Reader>(server, id))
            {
                ++metrics.connections;
                ++metrics.sessions;
            }
            ~Connection()
            {
                --metrics.connections;
#ifdef LOGWEAVER_RPC_TESTING
                if (metrics.disconnected)
                    metrics.disconnected();
#endif
            }
        };
    } // namespace

    Server::Server(kj::AsyncIoContext& context, std::filesystem::path file, Publisher& p, Limits l)
        : pool(file, l), io(context), publication(p), last(p.snapshot()), tasks(*this)
    {
    }
    Server::~Server() noexcept(false)
    {
        shutdown();
    }

    unsigned Server::start()
    {
        KJ_REQUIRE(!stopped && !listener);
        auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", 0).wait(io.waitScope);
        listener = addr->listen();
        tasks.add(accept().catch_([this](kj::Exception&&) { failure.fulfiller->fulfill(); }));
        tasks.add(listenForCommits().catch_([this](kj::Exception&&) { failure.fulfiller->fulfill(); }));
        return listener->getPort();
    }
    kj::Promise<void> Server::accept()
    {
        return listener->accept().then([this](kj::Own<kj::AsyncIoStream> socket) {
            if (metrics.connections < pool.limits.connections) {
                auto c = kj::heap<Connection>(*this, ++serial, kj::mv(socket));
                tasks.add(c->rpcServer.accept(*c->stream).attach(kj::mv(c)));
            } else
                ++metrics.refused;
            return accept();
        });
    }
    void Server::taskFailed(kj::Exception&&)
    {
        ++metrics.failures;
    }

    kj::Promise<void> Publisher::after(DatabaseState seen)
    {
        auto pair = kj::newPromiseAndCrossThreadFulfiller<void>();
        std::lock_guard lock(mutex);
        // Check and arm together. A commit between snapshot and rearm is already ready.
        if (latest != seen)
            return kj::READY_NOW;
        KJ_REQUIRE(!wake, "One service per writer generation");
        wake = kj::mv(pair.fulfiller);
        return kj::mv(pair.promise);
    }

    void Publisher::detach()
    {
        std::lock_guard lock(mutex);
        wake = nullptr;
    }

    kj::Promise<void> Server::listenForCommits()
    {
        return publication.after(last).then([this] {
            last = publication.snapshot();
            signal.fulfiller->fulfill();
            signal = kj::newPromiseAndFulfiller<void>();
            updates = signal.promise.fork();
#ifdef LOGWEAVER_RPC_TESTING
            ++metrics.commitWakes;
            if (metrics.beforeRearm)
                metrics.beforeRearm();
#endif
            return listenForCommits();
        });
    }

    void Server::shutdown()
    {
        if (stopped)
            return;
        stopped = true;
        tasks.clear();
        if (listener)
            publication.detach();
        listener = nullptr;
        pool.shutdown();
    }
} // namespace logweaver::impl::rpc
