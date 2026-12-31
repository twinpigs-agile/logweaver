// File: src/ringbuffer/ringbuffer.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "record.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>


namespace logweaver::impl {

    struct RingState {

        // "LGWRING" + version 7
        static constexpr std::uint64_t signature_v7 =
            0x07474E495257474CULL;

        std::uint64_t signature{};

        std::uint64_t capacity{};
        std::uint64_t generation{};

        // Absolute offsets within the data area, independent of record links.
        offset_t first{invalid_offset};
        offset_t last{invalid_offset};

        counter_t counter{};

        std::uint64_t count{};

        std::uint32_t crc{};


        using Layout = HeaderLayout<
            RingState,
            &RingState::signature,
            &RingState::capacity,
            &RingState::generation,
            &RingState::first,
            &RingState::last,
            &RingState::counter,
            &RingState::count,
            &RingState::crc
        >;

        static constexpr std::size_t serialized_size =
            Layout::size;


        [[nodiscard]]
        bool pending() const noexcept
        {
            return (generation & 1u) != 0;
        }


        [[nodiscard]]
        bool empty() const noexcept
        {
            return count == 0;
        }
    };


    struct RingHeader {

        // Total overhead, split into one state at each end of the ring.
        static constexpr std::size_t state_count = 2;

        static constexpr std::size_t serialized_size =
            RingState::serialized_size * state_count;

        static constexpr std::size_t offset(std::size_t size, std::size_t index) noexcept
        {
            return index ? size - RingState::serialized_size : 0;
        }
    };


    // Physical offset and borrowed record in one ring. Use only while
    // that record and its placement remain unchanged under live access.
    struct RecordPosition {

        offset_t offset{invalid_offset};

        Record record;
    };


    // Copied values for one storage identity and ring. No memory is borrowed.
    // The counter is authoritative. The offset is only a hint and may be
    // omitted when restoring a checkpoint. Reset on storage replacement.
    struct ReadCursor {
        counter_t counter{};
        offset_t offset{invalid_offset};

        bool operator==(const ReadCursor&) const = default;
    };


    enum class RingError {
        none,
        buffer_too_small,
        invalid_state,
        invalid_entry,
        record_too_large,
        corrupted_record,
        corrupted_link,
        counter_overflow,
        generation_overflow,
        overlapping_source,
        recovery_required,
        recovery_failed,
        invalid_configuration,
        configuration_lost,
        metadata_lost,
        unsupported_version,
        invalid_index,
        full_snapshot_required
    };


    struct WriteResult {

        RingError error{RingError::none};

        counter_t counter{};

        offset_t offset{invalid_offset};

        std::uint64_t evicted{};


        [[nodiscard]]
        explicit operator bool() const noexcept
        {
            return error == RingError::none;
        }
    };


    struct RepairResult {

        RingError error{RingError::none};

        std::uint64_t recovered{};
        std::uint64_t discarded{};

        bool state_lost{};
        bool repaired{};


        [[nodiscard]]
        explicit operator bool() const noexcept
        {
            return error == RingError::none;
        }
    };


    class RingBuffer {

    public:

        static constexpr std::size_t minimum_size =
            RingHeader::serialized_size +
            RecordHeader::serialized_size;


        explicit RingBuffer(MutableBlob buffer) noexcept
            : buffer_(buffer)
        {
        }


        [[nodiscard]]
        RingError initialize() noexcept;


        [[nodiscard]]
        RingError validate() const noexcept;


        [[nodiscard]]
        RepairResult repair() noexcept;

        // Explicit bounded exhaustive retry for overlapping CRC candidates.
        [[nodiscard]]
        RepairResult repair_exhaustive() noexcept;


        [[nodiscard]]
        std::optional<RingState> state() const noexcept;


        [[nodiscard]]
        std::size_t capacity() const noexcept;


        [[nodiscard]]
        WriteResult write(
            const LogEntry& entry
        ) noexcept;


        // Navigation checks structure. Use check_integrity() for a record's
        // CRC or validate() to check the complete ring.
        [[nodiscard]]
        std::optional<RecordPosition> first() const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> last() const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> read(
            offset_t offset
        ) const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> next(
            const RecordPosition& current
        ) const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> prev(
            const RecordPosition& current
        ) const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> find_after(
            counter_t counter
        ) const noexcept;


        [[nodiscard]]
        std::optional<RecordPosition> from_end(
            std::uint64_t index
        ) const noexcept;


    private:

        friend class RingBuffers;
        friend class RingReader;
        friend class RingSnapshot;

        MutableBlob buffer_;

        [[nodiscard]]
        WriteResult write_impl(
            const LogEntry& entry,
            counter_t external,
            MutableBlob reservation,
            bool allow_eviction = true
        ) noexcept;


        [[nodiscard]]
        RepairResult repair_impl(bool exhaustive) noexcept;

        [[nodiscard]]
        MutableBlob data() noexcept;


        [[nodiscard]]
        Blob data() const noexcept;


        [[nodiscard]]
        std::optional<RingState> read_state(
            std::size_t index
        ) const noexcept;


        void write_state(const RingState& state) noexcept;


        [[nodiscard]]
        bool valid_offset(offset_t offset) const noexcept;


        // Endpoints are absolute positions in the ring's data area.
        static constexpr offset_t distance(offset_t from, offset_t to, offset_t cap) noexcept
        {
            return to >= from ? to - from : cap - from + to;
        }


        // Reject whole turns instead of reducing malformed links modulo cap.
        // Split at the boundary so neither addition nor subtraction can overflow.
        static constexpr offset_t forward_offset(offset_t from, offset_t step, offset_t cap) noexcept
        {
            if (from >= cap || step >= cap)
                return invalid_offset;

            const auto remaining = cap - from;
            return step >= remaining ? step - remaining : from + step;
        }


        static constexpr offset_t backward_offset(offset_t from, offset_t step, offset_t cap) noexcept
        {
            if (from >= cap || step >= cap)
                return invalid_offset;

            return step > from ? cap - (step - from) : from - step;
        }


        [[nodiscard]]
        bool valid_links(offset_t offset, const Record& record) const noexcept;


        [[nodiscard]]
        std::optional<Record> decode(
            offset_t offset
        ) const noexcept;


        [[nodiscard]]
        bool link(offset_t from, offset_t to) noexcept;


        void invalidate(offset_t offset) noexcept;
    };


} // namespace logweaver::impl
