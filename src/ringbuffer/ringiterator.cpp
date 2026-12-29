// File: src/ringbuffer/ringiterator.cpp
// SPDX-License-Identifier: Apache-2.0
#include "ringbuffers.hpp"


namespace logweaver::impl {

#ifdef LOGWEAVER_FAULT_INJECTION
    namespace fault {
        std::size_t iterator_seeks{};
    }
#endif

    template<bool Reverse>
    template<auto Member>
    std::uint64_t RingReader::BasicIterator<Reverse>::state_field() const noexcept
    {
        const auto field = RingHeader::offset(memory_.size(), state_slot_) + RingState::Layout::offset<Member>();
        return read_at<std::uint64_t>(memory_, field);
    }


    template<bool Reverse>
    void RingReader::BasicIterator<Reverse>::fail(RingError error) noexcept
    {
        error_ = error;
        current_ = {};
    }


    template<bool Reverse>
    void RingReader::BasicIterator<Reverse>::seek(
        offset_t target, std::int64_t index
    ) noexcept
    {
#ifdef LOGWEAVER_FAULT_INJECTION
        ++fault::iterator_seeks;
#endif
        const RingBuffer ring{memory_};
        const auto record = ring.decode(target);

        if (!record || !record->counter() || record->counter() > state_field<&RingState::counter>()) {
            fail(RingError::corrupted_record);
            return;
        }

        const auto first = state_field<&RingState::first>();
        const auto last = state_field<&RingState::last>();
        // The state limits count to capacity / RecordHeader::serialized_size.
        const auto count = static_cast<std::int64_t>(state_field<&RingState::count>());

        if (relative_) {
            // An interior checkpoint has at least one record on each side.
            // Bound movement in either direction without scanning for its
            // ordinal. At a known endpoint the exact ordinal is available.
            if (count < 3 || index < 2 - count || index > count - 2 ||
                (target == first && index >= 0) || (target == last && index <= 0) ||
                (index == 2 - count && target != first) || (index == count - 2 && target != last)) {
                fail(RingError::corrupted_link);
                return;
            }
            if (target == first || target == last) {
                relative_ = false;
                index = target == first ? 0 : count - 1;
            }
        }

        const auto closing = RingBuffer::distance(last, first, state_field<&RingState::capacity>());
        if (!ring.valid_links(target, *record) || (count > 1 && !record->next()) ||
            (!relative_ && ((target == first) != (index == 0) || (target == last) != (index + 1 == count))) ||
            (target == first && record->prev() != closing) ||
            (target == last && record->next() != closing)) {
            fail(RingError::corrupted_link);
            return;
        }

        current_ = record->raw();
        index_ = index;
    }


    template<bool Reverse>
    bool RingReader::BasicIterator<Reverse>::select_state() noexcept
    {
        if (state_slot_ == RingHeader::state_count) {
            const auto state = RingBuffer{memory_}.state();
            if (!state || state->pending()) {
                fail(state ? RingError::recovery_required : RingError::invalid_state);
                return false;
            }

            state_slot_ = static_cast<std::uint8_t>(state->generation % RingHeader::state_count);
        }

        return state_field<&RingState::count>() != 0;
    }


    template<bool Reverse>
    template<bool Newest>
    void RingReader::BasicIterator<Reverse>::open() noexcept
    {
        if (!select_state())
            return;

        relative_ = false;
        if constexpr (Newest)
            seek(state_field<&RingState::last>(), static_cast<std::int64_t>(state_field<&RingState::count>()) - 1);
        else
            seek(state_field<&RingState::first>(), 0);
    }


    template<bool Reverse>
    offset_t RingReader::BasicIterator<Reverse>::offset() const noexcept
    {
        if (current_.empty())
            return invalid_offset;
        return static_cast<offset_t>(current_.data() - RingBuffer{memory_}.data().data());
    }


    template<bool Reverse>
    ReadCursor RingReader::BasicIterator<Reverse>::cursor() const noexcept
    {
        return current_.empty() ? ReadCursor{} : ReadCursor{Record{current_}.counter(), offset()};
    }


    template<bool Reverse>
    template<bool Older>
    void RingReader::BasicIterator<Reverse>::step() noexcept
    {
        const auto previous = offset();
        if (previous == state_field<Older ? &RingState::first : &RingState::last>()) {
            current_ = {};
            return;
        }

        const Record record{current_};
        const auto link = Older ? record.prev() : record.next();
        const auto cap = state_field<&RingState::capacity>();
        const auto target = Older ? RingBuffer::backward_offset(previous, link, cap)
                                  : RingBuffer::forward_offset(previous, link, cap);
        seek(target, Older ? index_ - 1 : index_ + 1);
        if (current_.empty())
            return;

        const Record candidate{current_};
        if constexpr (Older) {
            if (candidate.next() != link || candidate.counter() >= record.counter())
                fail(RingError::corrupted_link);
        } else {
            if (candidate.prev() != link || candidate.counter() <= record.counter())
                fail(RingError::corrupted_link);
        }
    }


    template<bool Reverse>
    Record RingReader::BasicIterator<Reverse>::operator*() const
    {
        if (current_.empty())
            throw error_ == RingError::none ? RingError::invalid_state : error_;

        return Record{current_};
    }


    template<bool Reverse>
    RingReader::BasicIterator<Reverse>& RingReader::BasicIterator<Reverse>::operator++()
    {
        if (error_ != RingError::none)
            throw error_;

        if (current_.empty())
            fail(RingError::invalid_state);
        else
            step<Reverse>();

        return *this;
    }


    template<bool Reverse>
    RingReader::BasicIterator<Reverse>& RingReader::BasicIterator<Reverse>::operator--()
    {
        if (error_ != RingError::none)
            throw error_;

        if (current_.empty())
            open<!Reverse>();
        else
            step<!Reverse>();

        // Only a non-empty end or a position after begin is decrementable.
        // Guard an unreachable external bound from cycling through end again.
        if (current_.empty() && error_ == RingError::none)
            fail(RingError::invalid_state);

        return *this;
    }


    template class RingReader::BasicIterator<false>;
    template class RingReader::BasicIterator<true>;


    RingReader::iterator RingReader::begin() const noexcept
    {
        auto it = end();
        it.open<false>();
        return it;
    }


    RingReader::reverse_iterator RingReader::rbegin() const noexcept
    {
        auto it = rend();
        it.open<true>();
        return it;
    }


    std::ranges::subrange<RingReader::iterator> RingReader::after(counter_t counter) const noexcept
    {
        if (!counter)
            return oldest_first();

        auto start = end();
        auto probe = end();
        probe.open<true>();

        while (!probe.current_.empty() && Record{probe.current_}.counter() > counter) {
            start = probe;
            probe.step<true>();
        }

        if (probe.error() != RingError::none)
            return {probe, probe};

        return {start, end()};
    }


    std::optional<RingReader::iterator> RingReader::resume(ReadCursor cursor) const noexcept
    {
        if (!cursor.counter || cursor.offset == invalid_offset)
            return std::nullopt;

        auto it = end();
        if (!it.select_state())
            return it;

        const auto first = it.state_field<&RingState::first>();
        const auto last = it.state_field<&RingState::last>();
        if (cursor.offset == last) {
            it.open<true>();
        } else {
            // An evicted record's bytes can even reappear inside a new payload.
            // Only consider interior positions in the live circular interval.
            it.open<false>();
            if (it.current_.empty())
                return std::nullopt;
            const auto oldest = Record{it.current_}.counter();
            if (cursor.counter < oldest)
                return it;
            if (cursor.counter > oldest) {
                const bool inside = first < last ? first < cursor.offset && cursor.offset < last
                    : first < cursor.offset || cursor.offset < last;
                if (!inside || first == last)
                    return std::nullopt;
                it.relative_ = true;
                it.seek(cursor.offset, 0);
            }
        }

        if (it.current_.empty() || Record{it.current_}.counter() != cursor.counter)
            return std::nullopt;

        // Recovery can leave a readable header in a hole. Verify that the
        // successor still points back to this position before trusting it.
        it.step<false>();
        if (it.error() != RingError::none)
            return std::nullopt;
        return it;
    }


    std::ranges::subrange<RingReader::iterator> RingReader::after(ReadCursor cursor) const noexcept
    {
        if (const auto start = resume(cursor))
            return {*start, end()};
        return after(cursor.counter);
    }


    std::optional<std::uint64_t> RingReader::unread_count(ReadCursor cursor) const noexcept
    {
        if (!cursor.counter)
            return count();

        auto probe = end();
        probe.open<true>();
        if (probe.error() != RingError::none)
            return std::nullopt;
        if (probe.current_.empty() || Record{probe.current_}.counter() <= cursor.counter)
            return 0;

        // No ordinal is stored in a record. Count links, not global counter
        // differences. Prefer the nearer end by physical distance when hinted.
        const auto total = probe.state_field<&RingState::count>();
        if (total == 1)
            return 1;

        // An evicted checkpoint can point anywhere, including near the
        // tail after wraparound. Recognize an entirely unread ring in O(1).
        auto head = probe;
        head.open<false>();
        if (!head.current_.empty() && Record{head.current_}.counter() > cursor.counter)
            return total;

        const auto first = probe.state_field<&RingState::first>();
        const auto cap = capacity();
        if (!head.current_.empty() && cursor.offset < cap &&
            RingBuffer::distance(first, cursor.offset, cap) < RingBuffer::distance(first, probe.offset(), cap) / 2) {
            while (!head.current_.empty() && Record{head.current_}.counter() <= cursor.counter)
                head.step<false>();
            if (head.error() != RingError::none || head.current_.empty())
                return std::nullopt;
            return total - static_cast<std::uint64_t>(head.index_);
        }

        std::uint64_t unread{};
        do {
            ++unread;
            probe.step<true>();
        } while (!probe.current_.empty() && Record{probe.current_}.counter() > cursor.counter);
        if (probe.error() != RingError::none)
            return std::nullopt;
        return unread;
    }


    CopyResult RingReader::copy_after(counter_t counter, MutableBlob destination) const noexcept
    {
        return copy_after(ReadCursor{counter}, destination);
    }


    CopyResult RingReader::copy_after(
        ReadCursor cursor, MutableBlob destination, std::size_t max_records
    ) const noexcept
    {
        if (overlaps(ring_.buffer_, destination))
            return {.error = RingError::overlapping_source, .cursor = cursor};

        const auto start = max_records ? resume(cursor) : std::nullopt;
        auto result = start ? copy_from(*start, destination, max_records)
                            : copy_by_counter(cursor.counter, destination, max_records);
        if (!result.records)
            result.cursor = cursor;
        return result;
    }


    CopyResult RingReader::copy_by_counter(
        counter_t counter, MutableBlob destination, std::size_t max_records
    ) const noexcept
    {
        if (!counter)
            return copy_from(begin(), destination, max_records);

        auto probe = end();
        probe.open<true>();
        if (probe.current_.empty())
            return {.error = probe.error()};

        const auto newest = probe.cursor();
        if (newest.counter <= counter)
            return {};
        if (!max_records)
            return {.more = true};

        // Prepend records to the older run. At the first wrap or hole,
        // save the completed run so it can be copied second.
        Blob older;
        Blob newer;
        bool direct = true;
        auto start = end();
        std::size_t records{};

        // Once the suffix outgrows the destination a forward pass is required.
        // Search from both ends in that case so an evicted or old cursor can
        // resume near the head without walking the entire backlog.
        auto front = end();
        auto space = destination.size();
        do {
            const auto bytes = probe.current_;
            if (records >= max_records || bytes.size() > space) {
                direct = false;
                if (front.current_.empty() && front.error() == RingError::none) {
                    front = probe;
                    front.open<false>();
                }
                if (!front.current_.empty()) {
                    if (Record{front.current_}.counter() > counter)
                        return copy_from(front, destination, max_records);
                    front.step<false>();
                }
                space = 0;
            } else {
                space -= bytes.size();
            }

            if (direct) {
                if (older.empty()) {
                    older = bytes;
                } else if (bytes.data() + bytes.size() == older.data()) {
                    older = Blob{bytes.data(), bytes.size() + older.size()};
                } else if (newer.empty()) {
                    newer = older;
                    older = bytes;
                } else {
                    direct = false;
                }
            }

            if (!direct)
                start = probe;
            ++records;
            probe.step<true>();
        } while (!probe.current_.empty() && Record{probe.current_}.counter() > counter);

        if (probe.error() != RingError::none)
            return {.error = probe.error()};

        if (!direct)
            return copy_from(start, destination, max_records);

        store_bytes(destination.data(), older.data(), older.size());
        if (!newer.empty())
            store_bytes(destination.data() + older.size(), newer.data(), newer.size());

        return {.bytes = older.size() + newer.size(), .records = records,
                .last_counter = newest.counter, .cursor = newest};
    }


    CopyResult RingReader::copy_from(iterator it, MutableBlob destination, std::size_t max_records) const noexcept
    {
        if (!max_records)
            return {.error = it.error(), .more = !it.current_.empty()};
        // Accumulate only complete records. Flush at a hole, physical wrap,
        // destination limit or the end of the structurally readable prefix.
        CopyResult result;
        const std::byte* run{};
        std::size_t length{};
        const auto flush = [&]() noexcept {
            if (length) {
                store_bytes(destination.data() + result.bytes, run, length);
                result.bytes += length;
                length = 0;
            }
        };

        while (!it.current_.empty()) {
            const auto bytes = it.current_;
            if (bytes.size() > destination.size() - result.bytes - length) {
                result.more = true;
                if (!result.records) {
                    result.error = RingError::buffer_too_small;
                    result.required_bytes = bytes.size();
                }
                break;
            }

            if (length && run + length != bytes.data())
                flush();
            if (!length)
                run = bytes.data();
            length += bytes.size();
            ++result.records;
            result.cursor = it.cursor();
            result.last_counter = result.cursor.counter;

            // The checked tail offset avoids a speculative read past either limit.
            if (result.records == max_records ||
                destination.size() - result.bytes - length < RecordHeader::serialized_size) {
                result.more = result.cursor.offset != it.state_field<&RingState::last>();
                break;
            }
            it.step<false>();
        }

        flush();
        if (it.error() != RingError::none)
            result.error = it.error();
        return result;
    }


} // namespace logweaver::impl
