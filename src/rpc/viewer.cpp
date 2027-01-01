// File: src/rpc/viewer.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "viewer.hpp"
#include <kj/debug.h>
#include <algorithm>
#include <unordered_map>

namespace logweaver::impl::rpc
{
    kj::Promise<void> Handoff::put(std::vector<int64_t> ids)
    {
        auto pair = kj::newPromiseAndCrossThreadFulfiller<void>();
        std::lock_guard lock(mutex);
        KJ_REQUIRE(!slot.has_value());
        slot.emplace(std::move(ids));
        accepted = kj::mv(pair.fulfiller);
        return kj::mv(pair.promise);
    }
    std::optional<std::vector<int64_t>> Handoff::take()
    {
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> signal;
        std::optional<std::vector<int64_t>> ids;
        {
            std::lock_guard lock(mutex);
            if (!slot)
                return {};
            ids.swap(slot);
            signal = kj::mv(accepted);
        }
        signal->fulfill();
        return ids;
    }
    void Handoff::clear()
    {
        (void)take();
    }

    struct Tab::State {
        Input input;
        uint64_t limit;
        int minutes;
        q::Direction direction;
        std::optional<DatabaseState> seen;
        std::optional<q::QueryOrigin> origin;
        std::vector<int64_t> ids;
        size_t committed{};
        uint64_t generation{};
        int64_t acknowledged{}, upper{};
        bool increment{}, running{}, interrupted{}, unresolved{};
        std::optional<int64_t> position;
        std::optional<q::PageStatus> status, received;
        std::shared_ptr<Handoff> output;
        // All keys are scoped by seen.database_id. Keep only the current viewport.
        std::unordered_map<int64_t, std::shared_ptr<const q::RetrievedEvent>> cache;

        void invalidate()
        {
            ++generation;
            if (output)
                output->clear();
            output.reset();
            if (running) {
                interrupted = true;
                // A final block without query success cannot commit. Replay the page.
                if (received)
                    ids.resize(committed);
            }
            running = false;
            received.reset();
        }
        q::QueryRequest request(Mode mode)
        {
            if (mode == Mode::initial) {
                KJ_REQUIRE(!origin.has_value());
                return q::InitialRequest{limit, direction, minutes};
            }
            KJ_REQUIRE(origin.has_value());
            if (mode == Mode::retry) {
                KJ_REQUIRE(interrupted);
                if (unresolved)
                    return q::IncrementRequest{*origin, limit, acknowledged};
                auto used = ids.size() - committed;
                auto pos = used ? std::optional<int64_t>(ids.back()) : position;
                q::Continuation r{*origin, limit, limit - used, q::HistoricalPage{origin->history, pos, direction}};
                if (increment)
                    r.page = q::IncrementalPage{acknowledged, upper, pos};
                return r;
            }
            KJ_REQUIRE(!interrupted);
            if (mode == Mode::history) {
                KJ_REQUIRE(!increment && status == q::PageStatus::more_pages);
                position = ids.back();
                return q::HistoryRequest{*origin, limit, position, direction};
            }
            if (increment && status == q::PageStatus::more_pages) {
                position = ids.back();
                return q::Continuation{*origin, limit, limit, q::IncrementalPage{acknowledged, upper, position}};
            }
            increment = true;
            unresolved = true;
            position.reset();
            if (!acknowledged)
                acknowledged = origin->history;
            return q::IncrementRequest{*origin, limit, acknowledged};
        }
        kj::Promise<void> accept(Block b)
        {
            if (b.origin) {
                KJ_REQUIRE(seen->database_id == b.origin->database_id);
                if (origin) {
                    KJ_REQUIRE(origin->history == b.origin->history &&
                               origin->clock.now.ns == b.origin->clock.now.ns &&
                               origin->clock.utc_offset_minutes == b.origin->clock.utc_offset_minutes);
                }
                origin = b.origin;
                upper = b.upper;
                unresolved = false;
                seen->last_ingestion_id = std::max({seen->last_ingestion_id, origin->history, upper});
            }
            KJ_REQUIRE(ids.size() - committed + b.ids.size() <= limit);
            ids.insert(ids.end(), b.ids.begin(), b.ids.end());
            received = b.final;
            if (output)
                return output->put(std::move(b.ids));
            return kj::READY_NOW;
        }
    };
    Tab::Tab(Input input, uint64_t limit, int minutes, q::Direction dir)
        : state(std::make_shared<State>(State{std::move(input), limit, minutes, dir}))
    {
    }
    Tab::~Tab() noexcept(false)
    {
        close();
    }
    void Tab::cancel()
    {
        if (state)
            state->invalidate();
        operation = nullptr;
    }
    void Tab::close()
    {
        cancel();
        state.reset();
    }
    void Tab::replace(Input input)
    {
        cancel();
        auto& s = *state;
        state = std::make_shared<State>(State{std::move(input), s.limit, s.minutes, s.direction, s.seen});
    }
    bool Tab::reconnect(DatabaseState current, bool restored)
    {
        cancel();
        auto old = state->seen;
        bool ok = !restored && (!old || (old->database_id == current.database_id &&
                                         current.last_ingestion_id >= old->last_ingestion_id));
        if (!ok)
            replace(std::move(state->input));
        state->seen = current;
        state->cache.clear();
        return ok;
    }
    void Tab::start(Session& session, Mode mode, std::shared_ptr<Handoff> output)
    {
        auto& s = *state;
        KJ_REQUIRE(!s.running && s.seen.has_value());
        auto request = s.request(mode);
        auto gen = ++s.generation;
        s.running = true;
        s.received.reset();
        s.output = std::move(output);
        auto weak = std::weak_ptr<State>(state);
        try {
            operation =
                session
                    .query(s.input, request,
                           [weak, gen](Block b) -> kj::Promise<void> {
                               auto current = weak.lock();
                               KJ_REQUIRE(current != nullptr && current->generation == gen && current->running,
                                          "Stale query");
                               return current->accept(std::move(b));
                           })
                    .then([weak, gen](Result result) {
                        if (auto current = weak.lock(); current && current->generation == gen) {
                            if (std::holds_alternative<std::monostate>(result) && current->received) {
                                current->committed = current->ids.size();
                                current->status = current->received;
                                if (current->increment && current->status == q::PageStatus::exhausted)
                                    current->acknowledged = current->upper;
                                current->interrupted = current->running = false;
                                current->output.reset();
                            } else
                                current->invalidate();
                        }
                        return result;
                    })
                    .eagerlyEvaluate(nullptr);
        } catch (...) {
            s.invalidate();
            throw;
        }
    }
    Result Tab::wait(kj::WaitScope& wait)
    {
        try {
            return operation.wait(wait);
        } catch (...) {
            cancel();
            throw;
        }
    }
    const std::vector<int64_t>& Tab::ids() const
    {
        return state->ids;
    }
    size_t Tab::committed() const
    {
        return state->committed;
    }
    int64_t Tab::acknowledged() const
    {
        return state->acknowledged;
    }
    std::optional<q::QueryOrigin> Tab::origin() const
    {
        return state->origin;
    }
    std::optional<q::PageStatus> Tab::status() const
    {
        return state->status;
    }
    kj::Promise<Result> Tab::visible(Session& session, size_t first, size_t count)
    {
        auto& s = *state;
        KJ_REQUIRE(first <= s.ids.size() && count <= s.ids.size() - first);
        return session.events(std::span<const int64_t>(s.ids).subspan(first, count))
            .then([weak = std::weak_ptr<State>(state), gen = s.generation](Result r) {
                if (auto current = weak.lock(); current && current->generation == gen) {
                    if (auto batch = std::get_if<q::EventBatch>(&r)) {
                        current->cache.clear();
                        for (auto& e : batch->results)
                            if (e.event)
                                current->cache.emplace(e.ingestion_id, e.event);
                    }
                }
                return r;
            });
    }
    std::shared_ptr<const q::RetrievedEvent> Tab::cached(Uuid db, int64_t id) const
    {
        if (!state || !state->seen || state->seen->database_id != db)
            return {};
        auto i = state->cache.find(id);
        return i == state->cache.end() ? nullptr : i->second;
    }
} // namespace logweaver::impl::rpc
