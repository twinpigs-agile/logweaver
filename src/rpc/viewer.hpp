// File: src/rpc/viewer.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "session.hpp"
#include <chrono>
#include <list>
#include <mutex>
#include <unordered_map>

namespace logweaver::impl::rpc
{
    // One accepted block at a time. Only take() may run on the consumer thread.
    class Handoff
    {
        std::mutex mutex;
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> accepted;
        std::optional<std::vector<q::EventIndexEntry>> slot;

    public:
        kj::Promise<void> put(std::vector<q::EventIndexEntry> entries);
        std::optional<std::vector<q::EventIndexEntry>> take();
        void clear();
    };

    using EventPtr = std::shared_ptr<const q::RetrievedEvent>;

    // One KJ thread and one established database history per shared cache.
    class EventCache
    {
        friend class Tab;
        using Entries = std::list<EventPtr>;
        Entries recent;
        std::unordered_map<int64_t, Entries::iterator> index;
        const size_t maxBytes, maxEntries;
        size_t retained{};
        std::shared_ptr<DatabaseState> history;

        void establish(DatabaseState current, bool restored);
        EventPtr find(int64_t id);
        EventPtr retain(EventPtr event);

    public:
        explicit EventCache(size_t bytes = 32 * 1024 * 1024, size_t entries = 4096)
            : maxBytes(bytes), maxEntries(entries)
        {
        }
        EventCache(const EventCache&) = delete;
        EventCache& operator=(const EventCache&) = delete;
        size_t bytes() const { return retained; }
        size_t size() const { return recent.size(); }
    };

    struct Viewport {
        Result result;
        bool current() const { return !request.expired() && !history.expired(); }

    private:
        friend class Tab;
        std::weak_ptr<void> request;
        std::weak_ptr<const DatabaseState> history;
    };

    class Tab
    {
    public:
        enum class Range { history, arrivals };
        enum class Mode { initial, history, increment, retry_history, retry_increment };
        using Clock = std::chrono::steady_clock;
        Tab(Input, uint64_t limit, int minutes = 0, q::Direction direction = q::Direction::ascending,
            std::shared_ptr<EventCache> cache = std::make_shared<EventCache>(),
            std::chrono::milliseconds refresh = std::chrono::milliseconds(500));
        ~Tab() noexcept(false);
        Tab(const Tab&) = delete;
        Tab& operator=(const Tab&) = delete;
        bool reconnect(DatabaseState state, bool restored = false);
        bool valid() const;
        void start(Session&, Mode, std::shared_ptr<Handoff> output = {});
        Result wait(kj::WaitScope&, Range = Range::history);
        void cancel(Range);
        void cancel();
        void replace(Input);
        void close();

        const std::vector<q::EventIndexEntry>& entries(Range = Range::history) const;
        size_t committed(Range = Range::history) const;
        uint64_t remaining(Range) const;
        bool active(Range) const;
        bool interrupted(Range) const;
        std::optional<q::PageStatus> status(Range = Range::history) const;
        std::optional<q::QueryOrigin> origin() const;
        int64_t acknowledged() const;
        std::optional<int64_t> pendingUpper() const;
        bool canLoadHistory() const;
        bool gap() const;
        // Ingestion-order positions within a range, regardless of retrieval direction.
        int64_t at(Range, size_t row) const;
        std::optional<size_t> locate(Range, int64_t id) const;
        int64_t joined(size_t row) const;

        void notify(DatabaseState, Clock::time_point now = Clock::now());
        std::optional<Clock::time_point> refreshDue() const;
        bool refresh(Session&, bool immediate = false, Clock::time_point now = Clock::now());

        kj::Promise<Viewport> visible(Session&, Range, size_t first, size_t count);
        kj::Promise<Viewport> lookup(Session&, std::span<const int64_t>);
        EventPtr cached(Uuid database, int64_t id) const;

    private:
        struct State;
        struct Lookup;
        std::shared_ptr<State> state;
        kj::Promise<Result> history = nullptr, arrivals = nullptr;
        kj::Promise<Result>& operation(Range r) { return r == Range::history ? history : arrivals; }
        State& live() const;
    };
} // namespace logweaver::impl::rpc
