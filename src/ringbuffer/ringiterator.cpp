// File: src/ringbuffer/ringiterator.cpp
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
        offset_t target, std::uint64_t index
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
        const auto count = state_field<&RingState::count>();

        if (!ring.valid_links(target, *record) || (count > 1 && record->next() == target) ||
            (target == first) != (index == 0) || (target == last) != (index + 1 == count) ||
            (target == first && record->prev() != last) ||
            (target == last && record->next() != first)) {
            fail(RingError::corrupted_link);
            return;
        }

        current_ = record->raw();
        index_ = index;
    }


    template<bool Reverse>
    template<bool Newest>
    void RingReader::BasicIterator<Reverse>::open() noexcept
    {
        if (state_slot_ == RingHeader::state_count) {
            const auto state = RingBuffer{memory_}.state();
            if (!state || state->pending()) {
                fail(state ? RingError::recovery_required : RingError::invalid_state);
                return;
            }

            state_slot_ = static_cast<std::uint8_t>(state->generation % RingHeader::state_count);
        }

        const auto count = state_field<&RingState::count>();
        if (count == 0)
            return;

        if constexpr (Newest)
            seek(state_field<&RingState::last>(), count - 1);
        else
            seek(state_field<&RingState::first>(), 0);
    }


    template<bool Reverse>
    offset_t RingReader::BasicIterator<Reverse>::offset() const noexcept
    {
        return static_cast<offset_t>(current_.data() - RingBuffer{memory_}.data().data());
    }


    template<bool Reverse>
    template<bool Older>
    void RingReader::BasicIterator<Reverse>::step() noexcept
    {
        if ((Older && index_ == 0) || (!Older && index_ + 1 == state_field<&RingState::count>())) {
            current_ = {};
            return;
        }

        const auto previous = offset();
        const Record record{current_};
        seek(Older ? record.prev() : record.next(), Older ? index_ - 1 : index_ + 1);
        if (current_.empty())
            return;

        const Record candidate{current_};
        if constexpr (Older) {
            if (candidate.next() != previous || candidate.counter() >= record.counter())
                fail(RingError::corrupted_link);
        } else {
            if (candidate.prev() != previous || candidate.counter() <= record.counter())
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


    CopyResult RingReader::copy_after(counter_t counter, MutableBlob destination) const noexcept
    {
        if (overlaps(ring_.buffer_, destination))
            return {.error = RingError::overlapping_source};

        if (!counter)
            return copy_from(begin(), destination);

        auto probe = end();
        probe.open<true>();
        if (probe.current_.empty())
            return {.error = probe.error()};

        const auto newest = Record{probe.current_}.counter();
        if (newest <= counter)
            return {};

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
            if (bytes.size() > space) {
                direct = false;
                if (front.current_.empty() && front.error() == RingError::none) {
                    front = probe;
                    front.open<false>();
                }
                if (!front.current_.empty()) {
                    if (Record{front.current_}.counter() > counter)
                        return copy_from(front, destination);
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
            return copy_from(start, destination);

        store_bytes(destination.data(), older.data(), older.size());
        if (!newer.empty())
            store_bytes(destination.data() + older.size(), newer.data(), newer.size());

        return {.bytes = older.size() + newer.size(), .records = records, .last_counter = newest};
    }


    CopyResult RingReader::copy_from(iterator it, MutableBlob destination) const noexcept
    {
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
                if (!result.records)
                    result.error = RingError::buffer_too_small;
                break;
            }

            if (length && run + length != bytes.data())
                flush();
            if (!length)
                run = bytes.data();
            length += bytes.size();
            ++result.records;
            result.last_counter = Record{bytes}.counter();

            // No further record can fit. seek() already checked the ordinal
            // against the tail, so no lookahead is needed to report more.
            if (destination.size() - result.bytes - length < RecordHeader::serialized_size) {
                result.more = it.index_ + 1 < it.state_field<&RingState::count>();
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
