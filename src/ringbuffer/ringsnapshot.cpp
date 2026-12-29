// File: src/ringbuffer/ringsnapshot.cpp
// SPDX-License-Identifier: Apache-2.0
#include "ringbuffers.hpp"

#include <algorithm>


namespace logweaver::impl {

    SnapshotResult RingReader::snapshot_after(ReadCursor committed, MutableBlob destination) const noexcept
    {
        SnapshotResult result;
        auto& snapshot = result.snapshot;
        snapshot.committed_ = committed;

        if (overlaps(ring_.buffer_, destination)) {
            result.error = RingError::overlapping_source;
            return result;
        }

        const auto state = ring_.state();
        if (!state || state->pending()) {
            result.error = state ? RingError::recovery_required : RingError::invalid_state;
            return result;
        }

        const auto data = ring_.data();
        const auto cap = data.size();
        if (state->empty() || committed.counter >= state->counter) {
            snapshot.capacity_ = cap;
            return result;
        }

        // Only the authoritative tail header is needed to find the end.
        // Its payload and counter are checked later, on the caller's copy.
        const auto tail = ring_.decode(state->last);
        const auto span = RingBuffer::distance(state->first, state->last, cap);
        if (!tail || tail->size() > cap - span) {
            result.error = RingError::corrupted_record;
            return result;
        }

        // A stale hint may be inside a hole or a newer payload. Never try
        // to parse it. Exclude positions that cannot be record starts.
        constexpr auto header = RecordHeader::serialized_size;
        auto start = state->first;
        std::size_t skipped{};
        if (committed.counter && committed.offset <= cap - header) {
            const auto skip = RingBuffer::distance(state->first, committed.offset, cap);
            if (skip >= header && (skip == span || (skip < span && span - skip >= header))) {
                start = committed.offset;
                skipped = static_cast<std::size_t>(skip);
            }
        }

        const auto last = static_cast<std::size_t>(span - skipped);
        const auto length = last + tail->size();
        if (length > destination.size()) {
            result.error = RingError::buffer_too_small;
            result.required_bytes = length;
            return result;
        }

        const auto prefix = std::min(length, cap - static_cast<std::size_t>(start));
        store_bytes(destination.data(), data.data() + start, prefix);
        if (prefix < length)
            store_bytes(destination.data() + prefix, data.data(), length - prefix);

        result.bytes = length;
        snapshot.bytes_ = destination.first(length);
        snapshot.tail_.offset = state->last;
        snapshot.watermark_ = state->counter;
        snapshot.capacity_ = cap;
        snapshot.count_ = static_cast<std::size_t>(state->count);
        snapshot.skipped_ = skipped;
        snapshot.last_ = last;
        return result;
    }


    RingError RingSnapshot::validate() noexcept
    {
        unread_count_ = 0;
        first_unread_ = 0;
        if (!capacity_)
            return RingError::invalid_state;
        if (bytes_.empty())
            return RingError::none;

        constexpr auto header = RecordHeader::serialized_size;
        const auto closing = count_ == 1 ? 0 : capacity_ - (skipped_ + last_);
        auto expected_next = closing;
        auto physical = tail_.offset;
        auto local = last_;
        auto limit = bytes_.size();
        auto remaining = count_;
        counter_t newest{};
        counter_t newer{};
        std::size_t first{};
        std::size_t unread{};

        // local is relative to the copied bytes. skipped_ + local is the
        // distance from the real head, even when that head was not copied.
        while (remaining) {
            const auto record = read_record(bytes_.subspan(local, limit - local));
            if (!record || record->size() > capacity_ - physical ||
                (local == last_ && record->size() != limit - local) ||
                record->counter() < remaining || record->counter() > watermark_ ||
                (newer && record->counter() >= newer) || !check_payload(*record))
                return RingError::corrupted_record;

            if (!record->valid_links() || record->next() != expected_next)
                return RingError::corrupted_link;

            const auto from_head = skipped_ + local;
            const auto step = record->prev();
            --remaining;
            if (!remaining) {
                if (from_head || step != closing)
                    return RingError::corrupted_link;
            } else {
                // A plausible predecessor outside the copy is missing coverage.
                // A link outside the live interval is corrupt even in a partial copy.
                if (step < header || step > from_head ||
                    (from_head - step == 0) != (remaining == 1) ||
                    from_head - step < (remaining - 1) * header)
                    return RingError::corrupted_link;

                physical = RingBuffer::backward_offset(physical, step, capacity_);
                if (physical > capacity_ - header)
                    return RingError::corrupted_link;
            }

            if (record->counter() <= committed_.counter)
                break;

            if (!unread)
                newest = record->counter();
            ++unread;
            first = local;
            if (!remaining)
                break;
            if (step > local)
                return RingError::full_snapshot_required;

            newer = record->counter();
            expected_next = static_cast<std::size_t>(step);
            limit = local;
            local -= expected_next;
        }

        tail_.counter = newest;
        first_unread_ = first;
        unread_count_ = unread;
        return RingError::none;
    }

} // namespace logweaver::impl
