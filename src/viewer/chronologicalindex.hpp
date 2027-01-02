// File: src/viewer/chronologicalindex.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../query/executor.hpp"

#include <cstddef>
#include <limits>


namespace logweaver::impl::viewer {

    using query::EventIndexEntry;

    struct ChronologicalLess {
        constexpr bool operator()(EventIndexEntry a, EventIndexEntry b) const noexcept
        {
            return a.time.ns < b.time.ns || (a.time.ns == b.time.ns && a.ingestion_id < b.ingestion_id);
        }
    };

    struct Anchor {
        std::shared_ptr<const Uuid> selection;
        EventIndexEntry key;
        int pixelOffset;
    };

    struct Placement {
        std::size_t row;
        int pixelOffset;
        bool alignBottom;
        bool operator==(const Placement&) const = default;
    };

    // Caller serializes access and guarantees one immutable timestamp per ID.
    // No references into either partition escape, including during capture.
    class ChronologicalIndex {
        using Entry = EventIndexEntry;
        using Entries = std::vector<Entry>;
        using Row = std::optional<std::size_t>;

        Entries past_, future_;
        std::optional<Entry> pivot_;
        std::shared_ptr<const Uuid> selection_;

    public:
        explicit ChronologicalIndex(Uuid database);
        ChronologicalIndex(const ChronologicalIndex&) = delete;
        ChronologicalIndex& operator=(const ChronologicalIndex&) = delete;

        std::shared_ptr<const Uuid> selection() const noexcept { return selection_; }
        std::size_t size() const noexcept { return past_.size() + future_.size(); }
        bool empty() const noexcept { return size() == 0; }
        std::size_t past_size() const noexcept { return past_.size(); }
        std::size_t capacity() const noexcept { return past_.capacity() + future_.capacity(); }
        std::optional<Entry> pivot() const noexcept { return pivot_; }

        // Precondition: row < size(). Use at() for checked access.
        Entry operator[](std::size_t row) const noexcept
        {
            return row < past_size() ? past_[past_size() - 1 - row] : future_[row - past_size()];
        }
        Entry at(std::size_t row) const;
        void copy(std::size_t first, std::span<Entry> destination) const;

        // Bounds return size() at end. Neighbors are strict.
        std::size_t lower_bound(Entry key) const noexcept;
        std::size_t upper_bound(Entry key) const noexcept;
        Row find(Entry key) const noexcept;
        Row predecessor(Entry key) const noexcept;
        Row successor(Entry key) const noexcept;

        // Move disposable vectors in or copy borrowed, retrieval-ordered data.
        // Return the number of changed entries, ignoring exact replays.
        std::size_t insert(Entries batch);
        std::size_t insert_copy(std::span<const Entry> batch);
        std::size_t erase(Entries batch);
        bool erase_one(Entry key);
        void clear();              // New selection, reuse capacity.
        void reset(Uuid database); // New selection, release capacity.

        Anchor capture(std::size_t row, int pixelOffset) const;
        std::optional<Placement> resolve(const Anchor& anchor, bool followTail = false) const noexcept;
    };

    namespace detail {
        std::size_t checked_count(std::size_t current, std::size_t extra, std::size_t limit);
    }

} // namespace logweaver::impl::viewer
