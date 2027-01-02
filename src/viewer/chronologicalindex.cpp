// File: src/viewer/chronologicalindex.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "chronologicalindex.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>


namespace logweaver::impl::viewer {

    std::size_t detail::checked_count(std::size_t current, std::size_t extra, std::size_t limit)
    {
        if (current > limit || extra > limit - current)
            throw std::length_error("Chronological index capacity exceeded");
        return current + extra;
    }

    namespace {
        using Entry = EventIndexEntry;
        using Entries = std::vector<Entry>;
        constexpr ChronologicalLess earlier{};
        constexpr auto later = [](Entry a, Entry b) noexcept { return earlier(b, a); };
        constexpr auto maxRows = static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
        static_assert(std::is_nothrow_default_constructible_v<Entry>);

        auto makeSelection(Uuid database)
        {
            if (database == Uuid{})
                throw std::invalid_argument("Missing database identity");
            return std::make_shared<const Uuid>(database);
        }

        void prepare(Entries& batch)
        {
            for (const auto& entry : batch)
                if (entry.ingestion_id <= 0)
                    throw std::invalid_argument("Invalid ingestion ID");

            if (!std::is_sorted(batch.begin(), batch.end(), earlier)) {
                if (std::is_sorted(batch.begin(), batch.end(), later))
                    std::reverse(batch.begin(), batch.end());
                else
                    std::sort(batch.begin(), batch.end(), earlier);
            }
            batch.erase(std::unique(batch.begin(), batch.end()), batch.end());
        }

        void reserve(Entries& side, std::size_t extra)
        {
            // Each contiguous allocation fits ptrdiff_t in bytes. The sum
            // of both capacities (even in bytes) therefore fits size_t.
            const auto limit = std::min(side.max_size(), maxRows / sizeof(Entry));
            const auto required = detail::checked_count(side.size(), extra, limit);
            const auto capacity = side.capacity();
            if (required > capacity)
                side.reserve(std::max(required, capacity + std::min(capacity / 2, limit - capacity)));
        }

        template<class Iterator, class Less>
        void merge(Entries& side, Iterator first, Iterator last, Less less)
        {
            if (first == last)
                return;
            if (side.empty() || less(side.back(), *first)) {
                side.insert(side.end(), first, last);
                return;
            }
            auto i = side.size();
            auto j = last - first;
            auto k = i + static_cast<std::size_t>(j);
            side.resize(k);
            // k == i + j, so each write is beyond all unread old entries.
            while (j != 0) {
                if (i != 0 && less(first[j - 1], side[i - 1]))
                    side[--k] = side[--i];
                else
                    side[--k] = first[--j];
            }
        }

        template<class Iterator, class Less>
        void compact(Entries& side, Iterator first, Iterator last, Less less)
        {
            if (first == last)
                return;
            auto in = std::lower_bound(side.begin(), side.end(), *first, less);
            auto out = in;
            while (in != side.end() && first != last) {
                if (less(*first, *in)) {
                    ++first;
                } else {
                    if (*in == *first)
                        ++first;
                    else
                        *out++ = *in;
                    ++in;
                }
            }
            if (out != in)
                side.erase(out, in);
        }
    } // namespace

    ChronologicalIndex::ChronologicalIndex(Uuid database) : selection_(makeSelection(database)) {}

    EventIndexEntry ChronologicalIndex::at(std::size_t row) const
    {
        if (row >= size())
            throw std::out_of_range("Invalid presentation row");
        return (*this)[row];
    }

    void ChronologicalIndex::copy(std::size_t first, std::span<Entry> destination) const
    {
        if (first > size() || destination.size() > size() - first)
            throw std::out_of_range("Invalid presentation window");
        for (auto& entry : destination)
            entry = (*this)[first++];
    }

    std::size_t ChronologicalIndex::lower_bound(Entry key) const noexcept
    {
        if (pivot_ && earlier(key, *pivot_))
            return std::lower_bound(past_.rbegin(), past_.rend(), key, earlier) - past_.rbegin();
        return past_size() + (std::lower_bound(future_.begin(), future_.end(), key, earlier) - future_.begin());
    }

    std::size_t ChronologicalIndex::upper_bound(Entry key) const noexcept
    {
        const auto row = lower_bound(key);
        return row + (row < size() && (*this)[row] == key);
    }

    ChronologicalIndex::Row ChronologicalIndex::find(Entry key) const noexcept
    {
        const auto row = lower_bound(key);
        return row < size() && (*this)[row] == key ? Row{row} : std::nullopt;
    }

    ChronologicalIndex::Row ChronologicalIndex::predecessor(Entry key) const noexcept
    {
        const auto row = lower_bound(key);
        return row ? Row{row - 1} : std::nullopt;
    }

    ChronologicalIndex::Row ChronologicalIndex::successor(Entry key) const noexcept
    {
        const auto row = upper_bound(key);
        return row < size() ? Row{row} : std::nullopt;
    }

    std::size_t ChronologicalIndex::insert_copy(std::span<const Entry> batch)
    {
        return insert(Entries(batch.begin(), batch.end()));
    }

    std::size_t ChronologicalIndex::insert(Entries batch)
    {
        if (batch.empty())
            return 0;
        prepare(batch);
        const auto pivot = pivot_.value_or(batch[batch.size() / 2]);
        if (!empty()) {
            const auto low = (*this)[0], high = (*this)[size() - 1];
            if (!earlier(high, batch.front()) && !earlier(batch.back(), low))
                std::erase_if(batch, [&](Entry key) {
                    return !earlier(key, low) && !earlier(high, key) && find(key).has_value();
                });
        }
        const auto split = std::lower_bound(batch.begin(), batch.end(), pivot, earlier);
        const auto older = static_cast<std::size_t>(split - batch.begin());
        detail::checked_count(size(), batch.size(), maxRows);
        reserve(past_, older);
        reserve(future_, batch.size() - older);

        // Both reservations succeeded. Entry construction and assignment
        // cannot throw, and neither side needs another allocation.
        merge(past_, std::make_reverse_iterator(split), batch.rend(), later);
        merge(future_, split, batch.end(), earlier);
        pivot_ = pivot;
        return batch.size();
    }

    std::size_t ChronologicalIndex::erase(Entries batch)
    {
        prepare(batch);
        if (!pivot_)
            return 0;
        const auto before = size();
        const auto split = std::lower_bound(batch.begin(), batch.end(), *pivot_, earlier);
        compact(past_, std::make_reverse_iterator(split), batch.rend(), later);
        compact(future_, split, batch.end(), earlier);
        return before - size();
    }

    bool ChronologicalIndex::erase_one(Entry key)
    {
        const auto row = find(key);
        if (!row)
            return false;
        if (*row < past_size())
            past_.erase(past_.begin() + (past_size() - 1 - *row));
        else
            future_.erase(future_.begin() + (*row - past_size()));
        return true;
    }

    void ChronologicalIndex::clear()
    {
        selection_ = makeSelection(*selection_);
        pivot_.reset();
        past_.clear();
        future_.clear();
    }

    void ChronologicalIndex::reset(Uuid database)
    {
        selection_ = makeSelection(database);
        pivot_.reset();
        Entries{}.swap(past_);
        Entries{}.swap(future_);
    }

    Anchor ChronologicalIndex::capture(std::size_t row, int pixelOffset) const
    {
        return {selection_, at(row), pixelOffset};
    }

    std::optional<Placement> ChronologicalIndex::resolve(const Anchor& anchor, bool followTail) const noexcept
    {
        if (empty() || anchor.selection != selection_)
            return std::nullopt;
        if (followTail)
            return Placement{size() - 1, 0, true};
        return Placement{std::min(lower_bound(anchor.key), size() - 1), anchor.pixelOffset, false};
    }

} // namespace logweaver::impl::viewer
