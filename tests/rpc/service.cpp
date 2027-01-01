// File: tests/rpc/service.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "service.hpp"
#include <kj/debug.h>

namespace logweaver::impl::rpc
{
    namespace
    {
        kj::Promise<Result> state(Pool& pool)
        {
            return pool.submit([](auto& db) -> Result { return db.database_state(); });
        }

        class Watch final : public wire::Subscription::Server
        {
            Pool& pool;
            kj::Timer& timer;
            Metrics& metrics;
            wire::DatabaseObserver::Client observer;
            std::optional<DatabaseState> sent;
            bool live = true;
            kj::Promise<void> task = nullptr;

            kj::Promise<void> poll()
            {
                return state(pool)
                    .then([this](Result&& value) -> kj::Promise<void> {
                        if (auto* current = std::get_if<DatabaseState>(&value); current && sent != *current) {
                            sent = *current;
                            auto call = observer.changedRequest();
                            encode(call.initState(), *current);
                            return call.send().ignoreResult();
                        }
                        return kj::READY_NOW;
                    })
                    .then([this] { return timer.afterDelay(10 * kj::MILLISECONDS); })
                    .then([this] { return poll(); });
            }
            void close()
            {
                if (live) {
                    --metrics.observers;
                    live = false;
                    observer = nullptr;
                }
            }
            kj::Promise<void> unsubscribe(UnsubscribeContext) override
            {
                task = nullptr;
                close();
                return kj::READY_NOW;
            }

          public:
            Watch(Pool& p, kj::Timer& t, Metrics& m, wire::DatabaseObserver::Client o)
                : pool(p), timer(t), metrics(m), observer(kj::mv(o))
            {
                ++metrics.observers;
                task = poll().eagerlyEvaluate([this](kj::Exception&&) { close(); });
            }
            ~Watch()
            {
                task = nullptr;
                close();
            }
        };

        class Reader final : public wire::LogReader::Server
        {
            Pool& pool;
            kj::Timer& timer;
            Metrics& metrics;
            // Owned by the query promise. Only the selection crosses the worker boundary.
            struct Page {
                Reader& owner;
                QueryContext context;
                wire::QueryReceiver::Client receiver;
                std::shared_ptr<Selection> selection;
                std::optional<q::QueryChunk> chunk;
                std::vector<int64_t> pending;
                size_t offset{};
                unsigned outstanding{};
                bool first = true, complete = false;
                Page(Reader& reader, QueryContext c, Selection input)
                    : owner(reader), context(c), receiver(c.getParams().getReceiver()),
                      selection(std::make_shared<Selection>(std::move(input)))
                {
                    pending.reserve(owner.pool.limits.block);
                    ++owner.metrics.active;
                }
                ~Page()
                {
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
                    auto ids = block.initIds(pending.size());
                    for (unsigned i = 0; i < ids.size(); ++i)
                        ids.set(i, pending[i]);
                    pending.clear();
                }
                kj::Promise<void> read()
                {
                    return owner.pool.submit([s = selection](auto& db) -> Result { return s->next(db); })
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
                    auto& ids = chunk->ingestion_ids;
                    auto count = std::min(owner.pool.limits.block - pending.size(), ids.size() - offset);
                    pending.insert(pending.end(), ids.begin() + offset, ids.begin() + offset + count);
                    offset += count;
                    if (offset == ids.size() && chunk->status != q::PageStatus::more_in_page) {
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
                    if (metrics.active >= pool.limits.queries)
                        throw Failure{Kind::LIMIT, "Active query limit"};
                    auto page = kj::heap<Page>(*this, c, decode(c.getParams().getRequest()));
                    c.releaseParams();
                    return page->read().attach(kj::mv(page));
                } catch (const Failure& f) {
                    encode(c.getResults().initResult().initError(), f);
                    return kj::READY_NOW;
                }
            }
            kj::Promise<void> getState(GetStateContext c) override
            {
                return state(pool).then([c](Result&& r) mutable {
                    if (auto f = std::get_if<Failure>(&r))
                        encode(c.getResults().initError(), *f);
                    else
                        encode(c.getResults().initState(), std::get<DatabaseState>(r));
                });
            }
            kj::Promise<void> getEvents(GetEventsContext c) override
            {
                auto input = c.getParams().getIds();
                if (input.size() > pool.limits.native.max_event_ids) {
                    encode(c.getResults().initResult().initError(), {Kind::LIMIT, "Request fewer event IDs"});
                    return kj::READY_NOW;
                }
                std::vector<int64_t> ids;
                for (auto id : input)
                    ids.push_back(id);
                c.releaseParams();
                return pool.submit([ids = std::move(ids)](auto& db) -> Result { return db.get_events(ids); })
                    .then([c, budget = pool.limits.event_bytes](Result&& r) mutable {
                        auto out = c.getResults().initResult();
                        if (auto f = std::get_if<Failure>(&r))
                            encode(out.initError(), *f);
                        else
                            encode(out, std::get<q::EventBatch>(r), budget);
                    });
            }
            kj::Promise<void> readAttachment(ReadAttachmentContext c) override
            {
                auto x = c.getParams().getRequest();
                q::AttachmentRequest request{x.getIngestionId(), x.getOffset(), x.getLength()};
                c.releaseParams();
                return pool.submit([request](auto& db) -> Result { return db.read_attachment(request); })
                    .then([c](Result&& r) mutable {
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
                    });
            }
            kj::Promise<void> validate(ValidateContext c) override
            {
                try {
                    auto input = decode(c.getParams().getRequest(), true);
                    c.releaseParams();
                    return pool
                        .submit([input = std::move(input)](auto&) mutable -> Result {
                            Selection s{std::move(input)};
                            s.analyze(true);
                            return std::monostate{};
                        })
                        .then([c](Result&& r) mutable {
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
                KJ_REQUIRE(metrics.observers < 16, "Observer capacity");
                c.getResults().setSubscription(kj::heap<Watch>(pool, timer, metrics, c.getParams().getObserver()));
                return kj::READY_NOW;
            }

          public:
            Reader(Pool& p, kj::Timer& t, Metrics& m) : pool(p), timer(t), metrics(m) {}
        };
    } // namespace
    wire::LogReader::Client service(Pool& p, kj::Timer& t, Metrics& m)
    {
        return kj::heap<Reader>(p, t, m);
    }
} // namespace logweaver::impl::rpc
