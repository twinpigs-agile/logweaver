// File: src/rpc/viewer.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "viewer.hpp"
#include <kj/debug.h>
#include <algorithm>
#include <unordered_map>

namespace logweaver::impl::rpc
{
    kj::Promise<void> Handoff::put(std::vector<q::EventIndexEntry> entries)
    {
        auto pair = kj::newPromiseAndCrossThreadFulfiller<void>();
        std::lock_guard lock(mutex);
        KJ_REQUIRE(!slot.has_value());
        slot.emplace(std::move(entries));
        accepted = kj::mv(pair.fulfiller);
        return kj::mv(pair.promise);
    }
    std::optional<std::vector<q::EventIndexEntry>> Handoff::take()
    {
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> signal;
        std::optional<std::vector<q::EventIndexEntry>> entries;
        {
            std::lock_guard lock(mutex);
            if (!slot)
                return {};
            entries.swap(slot);
            signal = kj::mv(accepted);
        }
        signal->fulfill();
        return entries;
    }
    void Handoff::clear()
    {
        (void)take();
    }

    namespace
    {
        struct Page {
            enum class Phase { ready, running, interrupted };
            uint64_t limit;
            q::Direction direction;
            std::vector<q::EventIndexEntry> entries;
            size_t committed{};
            std::optional<q::PageStatus> status, finish;
            std::shared_ptr<Handoff> output;
            Phase phase = Phase::ready;
            uint64_t generation{};

            uint64_t remaining() const { return limit - (entries.size() - committed); }
            std::optional<int64_t> position() const
            {
                return entries.empty() ? std::nullopt : std::optional<int64_t>(entries.back().ingestion_id);
            }
            void cancel()
            {
                ++generation;
                if (output)
                    output->clear();
                output.reset();
                if (phase == Phase::running) {
                    phase = Phase::interrupted;
                    if (finish)
                        entries.resize(committed);
                }
                finish.reset();
            }
            void commit()
            {
                committed = entries.size();
                status = finish;
                finish.reset();
                phase = Phase::ready;
                output.reset();
            }
        };
        using Phase = Page::Phase;
    } // namespace

    struct Tab::State {
        Input input;
        int minutes;
        std::shared_ptr<EventCache> cache;
        std::weak_ptr<DatabaseState> epoch;
        bool bound{};
        std::optional<q::QueryOrigin> origin;
        Page history, arrivals;
        int64_t lower{}, latest{};
        std::optional<int64_t> upper;
        std::chrono::milliseconds interval;
        std::optional<Clock::time_point> due;
        std::shared_ptr<void> viewport;
        std::optional<Range> viewportRange;

        State(Input in, uint64_t limit, int offset, q::Direction dir, std::shared_ptr<EventCache> bodies,
              std::chrono::milliseconds delay)
            : input(std::move(in)), minutes(offset), cache(std::move(bodies)), history{limit, dir},
              arrivals{limit, q::Direction::ascending}, interval(delay)
        {
        }
        Page& page(Range r) { return r == Range::history ? history : arrivals; }
        void interrupt(Range r)
        {
            auto& p = page(r);
            if (p.finish && viewportRange == r)
                viewport.reset();
            p.cancel();
        }
        q::QueryRequest request(Mode mode, Range r)
        {
            auto& p = page(r);
            KJ_REQUIRE(p.phase != Phase::running);
            if (mode == Mode::initial) {
                KJ_REQUIRE(!origin.has_value());
                return q::InitialRequest{p.limit, p.direction, minutes};
            }
            KJ_REQUIRE(origin.has_value());
            bool retry = mode == Mode::retry_history || mode == Mode::retry_increment;
            KJ_REQUIRE(retry == (p.phase == Phase::interrupted));
            if (r == Range::history) {
                if (retry)
                    return q::Continuation{*origin, p.limit, p.remaining(),
                                           q::HistoricalPage{origin->history, p.position(), p.direction}};
                KJ_REQUIRE(p.status == q::PageStatus::more_pages);
                return q::HistoryRequest{*origin, p.limit, p.position(), p.direction};
            }
            if (!upper)
                return q::IncrementRequest{*origin, p.limit, lower};
            auto pos = p.position();
            if (pos && *pos <= lower)
                pos.reset();
            return q::Continuation{*origin, p.limit, p.remaining(), q::IncrementalPage{lower, *upper, pos}};
        }

        kj::Promise<void> accept(Range r, Block b)
        {
            auto db = epoch.lock();
            KJ_REQUIRE(db != nullptr);
            if (b.origin) {
                KJ_REQUIRE(db->database_id == b.origin->database_id);
                if (!origin) {
                    origin = std::move(b.origin);
                    lower = origin->history;
                } else {
                    KJ_REQUIRE(origin->history == b.origin->history &&
                               origin->clock.now.ns == b.origin->clock.now.ns &&
                               origin->clock.utc_offset_minutes == b.origin->clock.utc_offset_minutes);
                }
                if (r == Range::arrivals) {
                    KJ_REQUIRE(!upper || *upper == b.upper);
                    upper = b.upper;
                }
                db->last_ingestion_id = std::max({db->last_ingestion_id, origin->history, b.upper});
                if (latest <= upper.value_or(lower))
                    due.reset();
            }
            auto& p = page(r);
            KJ_REQUIRE(b.entries.size() <= p.remaining() && b.entries.size() <= p.entries.max_size() - p.entries.size());
            p.entries.insert(p.entries.end(), b.entries.begin(), b.entries.end());
            p.finish = b.final;
            if (p.output)
                return p.output->put(std::move(b.entries));
            return kj::READY_NOW;
        }
    };

    Tab::Tab(Input input, uint64_t limit, int minutes, q::Direction dir, std::shared_ptr<EventCache> cache,
             std::chrono::milliseconds refresh)
        : state(std::make_shared<State>(std::move(input), limit, minutes, dir, std::move(cache), refresh))
    {
        KJ_REQUIRE(state->cache != nullptr && refresh.count() >= 0);
    }
    Tab::~Tab() noexcept(false)
    {
        close();
    }
    bool Tab::valid() const
    {
        return state && !state->epoch.expired();
    }
    Tab::State& Tab::live() const
    {
        KJ_REQUIRE(valid(), "Recheck database continuity");
        return *state;
    }
    void Tab::cancel(Range r)
    {
        if (state)
            state->interrupt(r);
        operation(r) = nullptr;
    }
    void Tab::cancel()
    {
        if (controller)
            controller->suspend(false);
        cancel(Range::history);
        cancel(Range::arrivals);
        if (state)
            state->viewport.reset();
    }
    void Tab::close()
    {
        cancel();
        controller.reset();
        state.reset();
    }
    void Tab::replace(Input input)
    {
        cancel();
        auto& s = *state;
        controller.reset();
        auto next = std::make_shared<State>(std::move(input), s.history.limit, s.minutes, s.history.direction,
                                            s.cache, s.interval);
        next->epoch = s.epoch;
        next->bound = s.bound;
        state = std::move(next);
    }
    bool Tab::reconnect(DatabaseState current, bool restored)
    {
        cancel();
        auto& s = *state;
        s.cache->establish(current, restored);
        bool continuous = !restored && (!s.bound || valid());
        if (!continuous)
            replace(std::move(s.input));
        state->epoch = state->cache->history;
        state->bound = true;
        notify(current);
        return continuous;
    }
    void Tab::start(Session& session, Mode mode, std::shared_ptr<Handoff> output)
    {
        auto& s = live();
        auto connection = session.connection().lock();
        KJ_REQUIRE(connection != nullptr && connection->database_id == s.cache->history->database_id);
        auto r = mode == Mode::increment || mode == Mode::retry_increment ? Range::arrivals : Range::history;
        auto request = s.request(mode, r);
        auto& p = s.page(r);
        auto gen = ++p.generation;
        p.phase = Phase::running;
        p.output = std::move(output);
        auto weak = std::weak_ptr<State>(state);
        try {
            operation(r) =
                session
                    .query(s.input, request,
                           [weak, gen, r](Block b) {
                               auto current = weak.lock();
                               KJ_REQUIRE(current != nullptr && current->page(r).generation == gen &&
                                          current->page(r).phase == Phase::running);
                               return current->accept(r, std::move(b));
                           })
                    .then(
                        [weak, gen, r](Result result) {
                            if (auto current = weak.lock(); current && current->page(r).generation == gen) {
                                auto& page = current->page(r);
                                if (!current->epoch.expired() &&
                                    std::holds_alternative<std::monostate>(result) && page.finish) {
                                    page.commit();
                                    if (current->viewportRange == r)
                                        current->viewportRange.reset();
                                    if (r == Range::arrivals && page.status == q::PageStatus::exhausted) {
                                        current->lower = *current->upper;
                                        current->upper.reset();
                                    }
                                } else {
                                    current->interrupt(r);
                                }
                            }
                            return result;
                        },
                        [weak, gen, r](kj::Exception&& error) -> Result {
                            if (auto current = weak.lock(); current && current->page(r).generation == gen)
                                current->interrupt(r);
                            kj::throwRecoverableException(kj::mv(error));
                            return Failure{Kind::DATABASE, "Operation failed"};
                        })
                    .eagerlyEvaluate(nullptr);
        } catch (...) {
            s.interrupt(r);
            throw;
        }
    }
    Result Tab::wait(kj::WaitScope& wait, Range r)
    {
        return operation(r).wait(wait);
    }
    const std::vector<q::EventIndexEntry>& Tab::entries(Range r) const
    {
        return live().page(r).entries;
    }
    size_t Tab::committed(Range r) const
    {
        return live().page(r).committed;
    }
    uint64_t Tab::remaining(Range r) const
    {
        return live().page(r).remaining();
    }
    bool Tab::active(Range r) const
    {
        return live().page(r).phase == Phase::running;
    }
    bool Tab::interrupted(Range r) const
    {
        return live().page(r).phase == Phase::interrupted;
    }
    std::optional<q::PageStatus> Tab::status(Range r) const
    {
        return live().page(r).status;
    }
    int64_t Tab::acknowledged() const
    {
        return live().lower;
    }
    std::optional<int64_t> Tab::pendingUpper() const
    {
        return live().upper;
    }
    std::optional<q::QueryOrigin> Tab::origin() const
    {
        return live().origin;
    }
    bool Tab::canLoadHistory() const
    {
        return !active(Range::history) && status() != q::PageStatus::exhausted;
    }
    bool Tab::gap() const
    {
        return live().history.direction == q::Direction::ascending && status() != q::PageStatus::exhausted;
    }
    int64_t Tab::at(Range r, size_t row) const
    {
        auto& v = entries(r);
        KJ_REQUIRE(row < v.size());
        return v[live().page(r).direction == q::Direction::ascending ? row : v.size() - 1 - row].ingestion_id;
    }
    std::optional<size_t> Tab::locate(Range r, int64_t id) const
    {
        auto& v = entries(r);
        size_t a = 0, b = v.size();
        while (a < b) {
            auto mid = a + (b - a) / 2;
            if (at(r, mid) < id)
                a = mid + 1;
            else
                b = mid;
        }
        if (a < v.size() && at(r, a) == id)
            return a;
        return {};
    }
    int64_t Tab::joined(size_t row) const
    {
        KJ_REQUIRE(!gap());
        return row < entries().size() ? at(Range::history, row) : at(Range::arrivals, row - entries().size());
    }

    void Tab::notify(DatabaseState observed, Clock::time_point now)
    {
        auto& s = live();
        auto& db = *s.cache->history;
        KJ_REQUIRE(db.database_id == observed.database_id);
        db.last_ingestion_id = std::max(db.last_ingestion_id, observed.last_ingestion_id);
        s.latest = std::max(s.latest, observed.last_ingestion_id);
        if (!s.due && s.latest > s.upper.value_or(s.lower))
            s.due = now + s.interval;
    }
    std::optional<Tab::Clock::time_point> Tab::refreshDue() const
    {
        auto& s = live();
        if (!s.origin || s.upper || s.arrivals.phase != Phase::ready)
            return {};
        return s.due;
    }
    bool Tab::refresh(Session& session, bool immediate, Clock::time_point now)
    {
        auto& s = live();
        if (!s.origin || s.arrivals.phase != Phase::ready || (!immediate && (!refreshDue() || now < *s.due)))
            return false;
        start(session, Mode::increment);
        // A newer watermark can arrive before the first block reveals U.
        // Any demand that survives that block must respect the actual start.
        if (!immediate)
            s.due = now + s.interval;
        return true;
    }

    namespace
    {
        size_t payload(const q::RetrievedEvent& e)
        {
            return viewer::bodyBytes(e);
        }
        // Estimate both LRU and hash nodes, shared owner and bucket link.
        size_t charge(const q::RetrievedEvent& e)
        {
            constexpr size_t overhead = sizeof(int64_t) + sizeof(EventPtr) + 8 * sizeof(void*);
            auto bytes = payload(e);
            return bytes > SIZE_MAX - overhead ? SIZE_MAX : bytes + overhead;
        }
    } // namespace

    void EventCache::establish(DatabaseState current, bool restored)
    {
        if (restored || !history || current.database_id != history->database_id ||
            current.last_ingestion_id < history->last_ingestion_id) {
            for (auto* controller : controllers)
                controller->invalidate();
            history = std::make_shared<DatabaseState>(current);
            index.clear();
            recent.clear();
            retained = 0;
        } else {
            *history = current;
        }
    }
    EventPtr EventCache::find(int64_t id)
    {
        auto i = index.find(id);
        if (i == index.end())
            return {};
        recent.splice(recent.begin(), recent, i->second);
        return recent.front();
    }
    EventPtr EventCache::retain(EventPtr event)
    {
        if (auto previous = find(event->ingestion_id))
            return previous;
        auto bytes = charge(*event);
        if (!maxEntries || bytes > maxBytes)
            return event;
        while (recent.size() >= maxEntries || bytes > maxBytes - retained) {
            retained -= charge(*recent.back());
            index.erase(recent.back()->ingestion_id);
            recent.pop_back();
        }
        recent.push_front(event);
        try {
            index.emplace(event->ingestion_id, recent.begin());
        } catch (...) {
            recent.pop_front();
            throw;
        }
        retained += bytes;
        return event;
    }

    ViewportController& Tab::openViewport(viewer::ViewportLimits limits)
    {
        controller.reset(new ViewportController(*live().cache, limits));
        return *controller;
    }

    struct Tab::Lookup : std::enable_shared_from_this<Lookup> {
        Session& session;
        std::weak_ptr<const DatabaseState> connection;
        std::shared_ptr<EventCache> cache;
        Viewport view;
        std::vector<int64_t> missing;
        std::unordered_map<int64_t, EventPtr> bodies;
        std::vector<int64_t> order;

        Lookup(Session& client, State& s, std::vector<int64_t> ids)
            : session(client), connection(client.connection()), cache(s.cache), order(std::move(ids))
        {
            auto link = connection.lock();
            KJ_REQUIRE(link != nullptr && link->database_id == cache->history->database_id);
            s.viewportRange.reset();
            s.viewport = std::make_shared<int>(0);
            view.request = s.viewport;
            view.history = s.epoch;
            for (auto id : order) {
                auto [i, fresh] = bodies.try_emplace(id);
                if (fresh && !(i->second = cache->find(id)))
                    missing.push_back(id);
            }
        }

        // Subdivide only the refused slice. A single large row should not force
        // all subsequent requests down to one ID each.
        std::vector<std::pair<size_t, size_t>> pending;
        size_t next{};
        kj::Promise<Viewport> fetch()
        {
            if (pending.empty() && next == missing.size()) {
                q::EventBatch batch;
                batch.results.reserve(order.size());
                for (auto id : missing) {
                    auto& event = bodies.at(id);
                    if (event)
                        event = cache->retain(event);
                }
                for (auto& [id, e] : bodies) {
                    if (e) {
                        auto bytes = payload(*e);
                        KJ_REQUIRE(bytes <= SIZE_MAX - batch.bytes);
                        batch.bytes += bytes;
                    }
                }
                for (auto id : order)
                    batch.results.push_back({id, bodies.at(id)});
                view.result = std::move(batch);
                return std::move(view);
            }
            KJ_REQUIRE(!connection.expired(), "Connection changed during viewport retrieval");
            if (pending.empty()) {
                auto count = std::min<size_t>(1000, missing.size() - next);
                pending.emplace_back(next, count);
                next += count;
            }
            auto [begin, n] = pending.back();
            pending.pop_back();
            return session.events(std::span<const int64_t>(missing).subspan(begin, n))
                .then([self = shared_from_this(), begin, n](Result r) -> kj::Promise<Viewport> {
                    if (!self->view.current()) {
                        self->view.result = Failure{Kind::CANCELLED, "Obsolete viewport"};
                        return std::move(self->view);
                    }
                    if (auto error = std::get_if<Failure>(&r)) {
                        if (n > 1 && error->kind == Kind::LIMIT &&
                            error->code == unsigned(q::ExecutionErrorCode::request_limit)) {
                            self->pending.emplace_back(begin + n / 2, n - n / 2);
                            self->pending.emplace_back(begin, n / 2);
                            return self->fetch();
                        }
                        self->view.result = std::move(r);
                        return std::move(self->view);
                    }
                    for (auto& item : std::get<q::EventBatch>(r).results)
                        self->bodies.at(item.ingestion_id) = std::move(item.event);
                    return self->fetch();
                });
        }
    };

    kj::Promise<Viewport> Tab::visible(Session& session, Range r, size_t first, size_t count)
    {
        auto& v = entries(r);
        KJ_REQUIRE(first <= v.size() && count <= v.size() - first);
        std::vector<int64_t> rows;
        rows.reserve(count);
        for (size_t i = 0; i < count; ++i)
            rows.push_back(at(r, first + i));
        auto query = std::make_shared<Lookup>(session, live(), std::move(rows));
        if (count && (live().page(r).direction == q::Direction::ascending ? first + count > committed(r)
                                                                          : first < v.size() - committed(r)))
            state->viewportRange = r;
        return query->fetch();
    }
    kj::Promise<Viewport> Tab::lookup(Session& session, std::span<const int64_t> order)
    {
        auto query = std::make_shared<Lookup>(session, live(), std::vector<int64_t>(order.begin(), order.end()));
        return query->fetch();
    }
    EventPtr Tab::cached(Uuid db, int64_t id) const
    {
        if (!valid() || state->cache->history->database_id != db)
            return {};
        return state->cache->find(id);
    }
} // namespace logweaver::impl::rpc
