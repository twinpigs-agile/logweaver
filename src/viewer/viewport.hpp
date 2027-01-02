// File: src/viewer/viewport.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "chronologicalindex.hpp"

#include <chrono>
#include <functional>
#include <unordered_map>


namespace logweaver::impl::viewer {

    using Body = std::shared_ptr<const query::RetrievedEvent>;
    using Id = query::IngestionId;
    using Ticket = std::uint64_t;

    enum class Motion { infer, still, older, newer, jump, preview, rapid, materialize };
    enum class Priority { visible, adjacent, speculative, outside };
    enum class Readiness { unrequested, loading, available, missing, failed };
    enum class Problem { none, size, oversized, admission, database, cancelled, disconnected, pressure, invalid };

    struct Cell {
        EventIndexEntry key{};
        Readiness state{};
        Body event{};
        Problem problem{};
    };

    struct ViewportLimits {
        size_t entries = 2048, bytes = 16 * 1024 * 1024;
        size_t overflowEntries = 64, overflowBytes = 16 * 1024 * 1024;
        size_t screens = 2, maxDemand = 1024;
        bool directional = false;
        std::chrono::milliseconds settleDelay{100};
        size_t requests = 3, prefetchRequests = 1, positions = 384;
        size_t visibleBatch = 128, prefetchBatch = 64;
        size_t responseBytes = 13 * 1024 * 1024; // Per complete native response.
    };

    struct Fetch {
        Ticket ticket;
        Priority priority;
        std::vector<Id> ids;
    };

    struct Usage {
        size_t entries{}, bytes{}, overflowEntries{}, overflowBytes{};
    };

    struct Statistics {
        uint64_t issued{}, positions{}, cancelled{}, obsolete{}, prefetched{}, displayed{}, unused{};
    };

    // Serialized owner. update/next/complete are controller operations.
    // Only lookup is needed by a renderer. Nothing here requires a transport.
    class ViewportCache {
    public:
        using Clock = std::chrono::steady_clock;
        using Find = std::function<Body(EventIndexEntry)>;
        using Retain = std::function<Body(Body)>;
        explicit ViewportCache(ViewportLimits limits = {});

        void update(const ChronologicalIndex&, size_t first, size_t count, Motion = Motion::infer,
                    const Find& shared = {}, Clock::time_point now = Clock::now());
        bool previewing() const { return preview; }
        std::optional<Clock::time_point> settleDue() const { return deadline; }
        bool canSettle(const ChronologicalIndex&, Clock::time_point now, bool immediate = false) const;
        Cell lookup(EventIndexEntry key) const noexcept;
        std::vector<EventIndexEntry> changes();
        std::optional<Fetch> next();
        bool pending(Ticket ticket) const { return active.contains(ticket); }
        void complete(Ticket, std::span<const query::EventResult>, const Retain& retain = {});
        void fail(Ticket, Problem);
        void retry();
        void suspend(bool release = true);
        void reset();

        Usage usage() const { return retained; }
        Statistics stats() const { return totals; }
        size_t outstanding() const { return active.size(); }
        size_t requested() const { return positions; }
        size_t demand() const { return order.size(); }
        size_t first() const { return start; }
        size_t visible() const { return length; }
        uint64_t generation() const { return revision; }
        bool paused() const { return suspended; }

    private:
        struct Slot {
            Cell cell;
            Priority priority = Priority::outside;
            Ticket request{}, group{};
            size_t distance{}, refusedBytes{};
            bool preferred{}, dirty{}, prefetched{};
        };
        ViewportLimits limits;
        Usage retained;
        Statistics totals;
        std::shared_ptr<const Uuid> selection;
        std::unordered_map<Id, Slot> slots;
        std::vector<Id> order;
        std::unordered_map<Ticket, Fetch> active;
        Ticket serial{};
        uint64_t revision{};
        size_t start{}, length{}, positions{};
        bool suspended{}, preview{};
        std::optional<Clock::time_point> deadline;

        bool admit(Usage&, size_t charge, bool visible) const;

        void trim();
        void cancel(Ticket);
        void reconcile();
        void drop(Slot&);
        static void failed(Slot&, Problem);
    };

    size_t bodyBytes(const query::RetrievedEvent& event) noexcept;

} // namespace logweaver::impl::viewer
