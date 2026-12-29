// File: src/ringbuffer/ringbuffer.cpp
// SPDX-License-Identifier: Apache-2.0
#include "ringbuffers.hpp"

#include <algorithm>
#include <array>
#include <limits>


namespace logweaver::impl {

    namespace {

        using State = RingState;

        constexpr auto state_size =
            State::serialized_size;

        constexpr auto header_size =
            RingHeader::serialized_size;

        constexpr auto record_header_size =
            RecordHeader::serialized_size;

        constexpr auto state_crc_offset =
            State::Layout::offset<&State::crc>();

        static_assert(
            state_crc_offset + sizeof(State::crc) == state_size
        );

        bool unsupported_state(Blob memory) noexcept
        {
            for (auto bytes : {memory.first(state_size), memory.last(state_size)}) {
                const auto signature = read_at<std::uint64_t>(bytes, 0);
                if (signature != State::signature_v6 &&
                    (signature << 8) == (State::signature_v6 << 8) &&
                    read_at<std::uint32_t>(bytes, state_crc_offset) == crc32(bytes.first(state_crc_offset)))
                    return true;
            }
            return false;
        }


        [[nodiscard]]
        bool overlaps_buffer(
            Blob buffer,
            const LogEntry& entry
        ) noexcept
        {
            for (auto field : entry.fields())
                if (overlaps(buffer, field))
                    return true;

            return false;
        }


        struct ScanBudget {

            std::size_t remaining{};
            unsigned passes{3};


            [[nodiscard]]
            bool consume(
                std::size_t size,
                std::size_t capacity
            ) noexcept
            {
                if (size <= remaining) {
                    remaining -= size;
                    return true;
                }

                if (passes == 0)
                    return false;

                --passes;

                remaining = capacity - (size - remaining);

                return true;
            }
        };

    } // namespace


    // ------------------------------------------------------------
    // Memory
    // ------------------------------------------------------------

    MutableBlob RingBuffer::data() noexcept
    {
        if (buffer_.size() < header_size)
            return {};

        return buffer_.subspan(state_size, buffer_.size() - header_size);
    }


    Blob RingBuffer::data() const noexcept
    {
        if (buffer_.size() < header_size)
            return {};

        return buffer_.subspan(state_size, buffer_.size() - header_size);
    }


    std::size_t RingBuffer::capacity() const noexcept
    {
        return data().size();
    }


    bool RingBuffer::valid_offset(offset_t offset) const noexcept
    {
        const auto size = capacity();

        return size >= record_header_size &&
               offset <= size - record_header_size;
    }


    // ------------------------------------------------------------
    // State
    // ------------------------------------------------------------

    std::optional<RingState> RingBuffer::read_state(
        std::size_t index
    ) const noexcept
    {
        if (buffer_.size() < minimum_size ||
            index >= RingHeader::state_count)
            return std::nullopt;

        const auto bytes = Blob{buffer_}.subspan(
            RingHeader::offset(buffer_.size(), index),
            state_size
        );

        State result{};

        read_header(bytes, result);

        if (result.signature != State::signature_v6 ||
            result.capacity != capacity())
            return std::nullopt;

        if (result.crc != crc32(bytes.first(state_crc_offset)))
            return std::nullopt;

        if (result.generation % RingHeader::state_count != index)
            return std::nullopt;

        if (result.count > capacity() / record_header_size)
            return std::nullopt;

        if (result.empty()) {
            if (result.first != invalid_offset ||
                result.last != invalid_offset)
                return std::nullopt;
        } else {
            if (!valid_offset(result.first) ||
                !valid_offset(result.last))
                return std::nullopt;

            if ((result.count == 1) !=
                (result.first == result.last))
                return std::nullopt;

            if (result.counter < result.count)
                return std::nullopt;
        }

        return result;
    }


    void RingBuffer::write_state(
        const RingState& state
    ) noexcept
    {
        const auto index =
            state.generation % RingHeader::state_count;

        std::array<std::byte, state_size> bytes{};

        write_header(bytes, state);

        write_at(
            MutableBlob{bytes},
            state_crc_offset,
            crc32(Blob{bytes}.first(state_crc_offset))
        );

        store_bytes(
            buffer_.data() + RingHeader::offset(buffer_.size(), index),
            bytes.data(),
            state_size
        );
    }


    std::optional<RingState> RingBuffer::state() const noexcept
    {
        const auto a = read_state(0);
        const auto b = read_state(1);

        if (!a)
            return b;

        if (!b)
            return a;

        return a->generation > b->generation ? a : b;
    }


    RingError RingBuffer::initialize() noexcept
    {
        if (buffer_.size() < minimum_size)
            return RingError::buffer_too_small;

        auto memory = data();

        for (std::size_t i = 0;
             i <= memory.size() - record_header_size;
             ++i) {

            auto source = memory.subspan(i);

            if (has_signature(source))
                static_cast<void>(invalidate_record(source));
        }

        State initial{
            .signature = State::signature_v6,
            .capacity = capacity(),
            .generation = 1
        };

        write_state(initial);

        ++initial.generation;

        write_state(initial);

        return RingError::none;
    }


    // ------------------------------------------------------------
    // Record access
    // ------------------------------------------------------------

    std::optional<Record> RingBuffer::decode(
        offset_t offset
    ) const noexcept
    {
        if (!valid_offset(offset))
            return std::nullopt;

        return read_record(
            data().subspan(static_cast<std::size_t>(offset))
        );
    }


    bool RingBuffer::valid_links(offset_t offset, const Record& record) const noexcept
    {
        if (!record.valid_links())
            return false;

        const auto prev = record.prev();
        const auto next = record.next();
        if (!prev || !next)
            return prev == next;

        // The two adjacent intervals fit in one turn. Leave room for this
        // record and at least the previous header, even across a wrap.
        const auto cap = capacity();
        return next >= record.size() && prev >= record_header_size &&
               next < cap && prev <= cap - next &&
               valid_offset(backward_offset(offset, prev, cap)) &&
               valid_offset(forward_offset(offset, next, cap));
    }


    std::optional<RecordPosition> RingBuffer::read(
        offset_t offset
    ) const noexcept
    {
        const auto record = decode(offset);

        if (!record || !record->counter() || !valid_links(offset, *record))
            return std::nullopt;

        return RecordPosition{
            .offset = offset,
            .record = *record
        };
    }


    std::optional<RecordPosition> RingBuffer::first() const noexcept
    {
        const auto current = state();

        if (!current || current->pending() || current->empty())
            return std::nullopt;

        const auto result = read(current->first);
        if (!result || result->record.prev() != distance(current->last, current->first, current->capacity))
            return std::nullopt;

        return result;
    }


    std::optional<RecordPosition> RingBuffer::last() const noexcept
    {
        const auto current = state();

        if (!current || current->pending() || current->empty())
            return std::nullopt;

        const auto result = read(current->last);
        if (!result || result->record.next() != distance(current->last, current->first, current->capacity))
            return std::nullopt;

        return result;
    }


    std::optional<RecordPosition> RingBuffer::next(
        const RecordPosition& current
    ) const noexcept
    {
        if (!current.record.valid_next())
            return std::nullopt;

        const auto step = current.record.next();
        const auto result = read(forward_offset(current.offset, step, capacity()));

        if (!result || result->record.prev() != step)
            return std::nullopt;

        return result;
    }


    std::optional<RecordPosition> RingBuffer::prev(
        const RecordPosition& current
    ) const noexcept
    {
        if (!current.record.valid_prev())
            return std::nullopt;

        const auto step = current.record.prev();
        const auto result = read(backward_offset(current.offset, step, capacity()));

        if (!result || result->record.next() != step)
            return std::nullopt;

        return result;
    }


    bool RingBuffer::link(offset_t from, offset_t to) noexcept
    {
        if (!valid_offset(from) || !valid_offset(to))
            return false;

        const auto step = distance(from, to, capacity());
        return update_next(data().subspan(static_cast<std::size_t>(from)), step) &&
               update_prev(data().subspan(static_cast<std::size_t>(to)), step);
    }


    void RingBuffer::invalidate(offset_t offset) noexcept
    {
        static_cast<void>(
            invalidate_record(
                data().subspan(static_cast<std::size_t>(offset))
            )
        );
    }


    // ------------------------------------------------------------
    // Search
    // ------------------------------------------------------------

    std::optional<RecordPosition> RingBuffer::from_end(
        std::uint64_t index
    ) const noexcept
    {
        const auto current = state();

        if (!current || current->pending() ||
            index >= current->count)
            return std::nullopt;

        auto position = read(current->last);

        if (!position || position->record.next() != distance(current->last, current->first, current->capacity) ||
            position->record.counter() > current->counter)
            return std::nullopt;

        for (std::uint64_t i = 1; i <= index; ++i) {
            const auto older = prev(*position);
            if (!older || older->record.counter() >= position->record.counter() ||
                (older->offset == current->first) != (i + 1 == current->count))
                return std::nullopt;

            position = older;
        }

        return position;
    }


    std::optional<RecordPosition> RingBuffer::find_after(
        counter_t counter
    ) const noexcept
    {
        const auto current = state();

        if (!current || current->pending() ||
            current->empty() || counter >= current->counter)
            return std::nullopt;

        auto position = read(current->last);
        if (!position || position->record.next() != distance(current->last, current->first, current->capacity))
            return std::nullopt;

        std::optional<RecordPosition> result;

        for (std::uint64_t i = 0; i < current->count; ++i) {
            if (!position || position->record.counter() > current->counter ||
                (result && position->record.counter() >= result->record.counter()) ||
                (position->offset == current->first) != (i + 1 == current->count))
                return std::nullopt;

            if (position->record.counter() <= counter)
                break;

            result = position;
            if (i + 1 < current->count)
                position = prev(*position);
        }

        return result;
    }


    // ------------------------------------------------------------
    // Write
    // ------------------------------------------------------------

    WriteResult RingBuffer::write(const LogEntry& entry) noexcept
    {
        return write_impl(entry, 0, {});
    }


    WriteResult RingBuffer::write_impl(
        const LogEntry& entry,
        counter_t external,
        MutableBlob reservation,
        bool allow_eviction
    ) noexcept
    {
        if (buffer_.size() < minimum_size)
            return {.error = RingError::buffer_too_small};

        auto current = state();

        if (!current)
            return {.error = RingError::invalid_state};

        if (current->pending())
            return {.error = RingError::recovery_required};

        const auto size = encoded_size(entry);

        if (!size)
            return {.error = RingError::invalid_entry};

        if (*size > capacity())
            return {.error = RingError::record_too_large};

        if (overlaps_buffer(buffer_, entry))
            return {.error = RingError::overlapping_source};

        if (current->counter ==
            std::numeric_limits<counter_t>::max())
            return {.error = RingError::counter_overflow};

        if (current->generation >
            std::numeric_limits<std::uint64_t>::max() - 2)
            return {.error = RingError::generation_overflow};

        const auto cap = static_cast<offset_t>(capacity());

        const auto original_first = current->first;
        const auto original_count = current->count;

        offset_t position{};

        // Phase 1. Determine placement.

        if (!current->empty()) {
            const auto tail = decode(current->last);

            if (!tail)
                return {.error = RingError::corrupted_record};

            auto incoming = distance(current->last, current->first, cap);
            if (!valid_links(current->last, *tail) || tail->next() != incoming)
                return {.error = RingError::corrupted_link};

            const auto end = current->last + tail->size();

            const bool wrap = *size > cap - end;

            position = wrap ? 0 : end;

            while (!current->empty()) {
                const auto first = current->first;

                const bool conflict = wrap
                    ? first > current->last || first < *size
                    : first > current->last &&
                      first < position + *size;

                if (!conflict)
                    break;
                if (!allow_eviction)
                    return {.error = RingError::buffer_too_small};

                if (current->count == 1) {
                    current->first = invalid_offset;
                    current->last = invalid_offset;
                    current->count = 0;

                    position = 0;

                    break;
                }

                const auto oldest = decode(first);

                if (!oldest)
                    return {.error = RingError::corrupted_record};

                const auto step = oldest->next();
                const auto next = forward_offset(first, step, cap);

                if (!oldest->valid_links() || oldest->prev() != incoming ||
                    !valid_offset(next) ||
                    next == first)
                    return {.error = RingError::corrupted_link};

                const auto remaining =
                    distance(first, current->last, cap);

                if (step < oldest->size() ||
                    step > remaining)
                    return {.error = RingError::corrupted_link};

                if ((current->count == 2) !=
                    (next == current->last))
                    return {.error = RingError::corrupted_link};

                current->first = next;
                incoming = step;

                --current->count;
            }

            if (!current->empty()) {
                const auto head = decode(current->first);

                if (!head || !valid_links(current->first, *head) || head->prev() != incoming)
                    return {.error = RingError::corrupted_link};
            }
        }

        const auto evicted = original_count - current->count;

        // Phase 2. Reserve the counter.

        ++current->generation;

        if (reservation.empty()) {
            ++current->counter;
        } else {
            if (external <= current->counter)
                return {.error = RingError::recovery_required};

            RingBuffers::reserve(reservation, external);
            current->counter = external;
        }

        write_state(*current);

        // Phase 3. Invalidate evicted records.

        auto victim = original_first;

        for (std::uint64_t i = 0; i < evicted; ++i) {
            const auto record = decode(victim);

            if (!record || !record->valid_next())
                return {.error = RingError::recovery_required};

            const auto following = forward_offset(victim, record->next(), cap);

            invalidate(victim);

            victim = following;
        }

        // Phase 4. Write the new record.

        const auto previous =
            current->empty() ? 0 : distance(current->last, position, cap);

        const auto following =
            current->empty() ? 0 : distance(position, current->first, cap);

        auto destination = data().subspan(
            static_cast<std::size_t>(position),
            *size
        );

        if (!write_record(
                destination,
                current->counter,
                previous,
                following,
                entry))
            return {.error = RingError::recovery_required};

        // Phase 5. Update adjacent records.

        if (current->empty()) {
            current->first = position;
        } else {
            if (!update_next(data().subspan(static_cast<std::size_t>(current->last)), previous) ||
                !update_prev(data().subspan(static_cast<std::size_t>(current->first)), following))
                return {.error = RingError::recovery_required};
        }

        current->last = position;

        ++current->count;

        // Phase 6. Publish completed state.

        ++current->generation;

        write_state(*current);

        return WriteResult{
            .error = RingError::none,
            .counter = current->counter,
            .offset = position,
            .evicted = evicted
        };
    }


    // ------------------------------------------------------------
    // Validation
    // ------------------------------------------------------------

    RingError RingBuffer::validate() const noexcept
    {
        if (buffer_.size() < minimum_size)
            return RingError::buffer_too_small;

        if (unsupported_state(buffer_))
            return RingError::unsupported_version;

        const auto current = state();

        if (!current)
            return RingError::invalid_state;

        if (current->pending())
            return RingError::recovery_required;

        const auto backup = read_state(1);
        if (!backup || backup->generation + 1 != current->generation ||
            backup->counter != current->counter)
            return RingError::invalid_state;

        if (current->empty())
            return RingError::none;

        const auto cap = static_cast<offset_t>(capacity());

        auto position = current->first;
        const auto closing = distance(current->last, current->first, cap);
        auto incoming = closing;

        counter_t previous_counter{};

        offset_t traversed{};

        for (std::uint64_t i = 0; i < current->count; ++i) {
            const auto record = decode(position);

            if (!record)
                return RingError::corrupted_record;

            const auto step = record->next();
            const auto counter = record->counter();

            if (!record->valid_links() || record->prev() != incoming)
                return RingError::corrupted_link;

            if (!check_payload(*record))
                return RingError::corrupted_record;

            if (counter <= previous_counter ||
                counter > current->counter)
                return RingError::corrupted_record;

            previous_counter = counter;

            if (record->size() > cap - traversed)
                return RingError::corrupted_record;

            if (i + 1 == current->count) {
                if (position != current->last ||
                    step != closing)
                    return RingError::corrupted_link;

                return RingError::none;
            }

            if (position == current->last || step < record->size() ||
                step >= cap - traversed)
                return RingError::corrupted_link;

            traversed += step;
            incoming = step;
            position = forward_offset(position, step, cap);
            if (!valid_offset(position))
                return RingError::corrupted_link;
        }

        return RingError::corrupted_link;
    }


    // ------------------------------------------------------------
    // Physical recovery
    // ------------------------------------------------------------

    RepairResult RingBuffer::repair() noexcept
    {
        return repair_impl(false);
    }


    RepairResult RingBuffer::repair_exhaustive() noexcept
    {
        return repair_impl(true);
    }


    RepairResult RingBuffer::repair_impl(bool exhaustive) noexcept
    {
        if (buffer_.size() < minimum_size)
            return {.error = RingError::buffer_too_small};

        if (unsupported_state(buffer_))
            return {.error = RingError::unsupported_version};

        const auto original = state();

        if (original && !original->pending() &&
            validate() == RingError::none)
            return {.recovered = original->count};

        const auto cap = capacity();

        const auto memory = data();

        State recovered{
            .signature = State::signature_v6,
            .capacity = cap
        };

        if (original) {
            recovered.generation = original->generation;
            recovered.counter = original->counter;
        }

        if (recovered.generation >
            std::numeric_limits<std::uint64_t>::max() - 2)
            return {.error = RingError::generation_overflow};

        offset_t newest = invalid_offset;
        std::size_t newest_size{};

        counter_t maximum{};
        counter_t first_counter{};
        counter_t previous{};
        bool wrapped{};

        ScanBudget budget{cap};

        std::size_t offset{};

        // Locate the newest surviving record.

        while (offset <= cap - record_header_size) {
            const auto source = memory.subspan(offset);

            if (!has_signature(source)) {
                ++offset;
                continue;
            }

            const auto candidate = read_record(source);

            if (!candidate || candidate->counter() == 0) {
                ++offset;
                continue;
            }

            const auto size = candidate->size();

            if (!exhaustive && !budget.consume(size, cap))
                return {.error = RingError::recovery_failed};

            if (!check_payload(*candidate)) {
                ++offset;
                continue;
            }

            // Surviving records must form one strictly increasing sequence
            // after rotation. Reject ambiguity before touching any links.
            const auto counter = candidate->counter();
            if (!first_counter)
                first_counter = counter;
            if (counter == previous || (wrapped && counter < previous))
                return {.error = RingError::corrupted_record};
            if (counter < previous)
                wrapped = true;
            if (wrapped && counter >= first_counter)
                return {.error = RingError::corrupted_record};
            previous = counter;

            if (counter > maximum) {
                maximum = counter;
                newest = offset;
                newest_size = size;
            }

            offset += size;
        }

        recovered.counter = std::max(
            recovered.counter,
            maximum
        );

        // Never overwrite the only valid pending reservation during a
        // retry. Its watermark may exceed every surviving record counter.
        if (!recovered.pending()) {
            ++recovered.generation;
            write_state(recovered);
        }

        if (newest != invalid_offset) {
            counter_t previous_counter{};

            ScanBudget second_budget{cap};

            const auto scan = [&](
                std::size_t begin,
                std::size_t end
            ) noexcept -> bool {

                auto position = begin;

                while (position < end &&
                       end - position >= record_header_size) {

                    const auto source = memory.subspan(
                        position,
                        end - position
                    );

                    if (!has_signature(source)) {
                        ++position;
                        continue;
                    }

                    const auto record = read_record(source);

                    if (!record) {
                        ++position;
                        continue;
                    }

                    const auto size = record->size();

                    if (!exhaustive && !second_budget.consume(size, cap))
                        return false;

                    if (!check_payload(*record)) {
                        // Consecutive discarded records can still point to
                        // each other. Retire their signatures so a saved
                        // offset cannot resume into this hole. Only change
                        // the byte we are skipping, never a later candidate.
                        write_at(source, 0, std::uint8_t{});
                        ++position;
                        continue;
                    }

                    const auto counter = record->counter();

                    if (!counter) {
                        ++position;
                        continue;
                    }
                    if (counter <= previous_counter || counter >= maximum)
                        return false;

                    if (recovered.empty()) {
                        recovered.first = position;
                    } else {
                        if (!link(recovered.last, position))
                            return false;
                    }

                    recovered.last = position;

                    ++recovered.count;

                    previous_counter = counter;

                    position += size;
                }

                return true;
            };

            const auto latest =
                static_cast<std::size_t>(newest);

            if (!scan(latest + newest_size, cap) ||
                !scan(0, latest))
                return {.error = RingError::recovery_failed};

            if (recovered.empty()) {
                recovered.first = newest;

                if (!link(newest, newest))
                    return {.error = RingError::recovery_failed};
            } else {
                if (!link(recovered.last, newest) || !link(newest, recovered.first))
                    return {.error = RingError::recovery_failed};
            }

            recovered.last = newest;

            ++recovered.count;
        }

        ++recovered.generation;

        write_state(recovered);

        // The committed side now protects any higher watermark discovered
        // during the physical scan. Refresh a stale reservation last.
        const auto backup = read_state(1);
        if (!backup || backup->counter != recovered.counter) {
            auto reservation = recovered;
            --reservation.generation;
            write_state(reservation);
        }

        if (validate() != RingError::none)
            return {.error = RingError::recovery_failed};

        const auto discarded =
            original && original->count > recovered.count
                ? original->count - recovered.count
                : 0;

        return RepairResult{
            .error = RingError::none,
            .recovered = recovered.count,
            .discarded = discarded,
            .state_lost = !original.has_value(),
            .repaired = true
        };
    }


} // namespace logweaver::impl
