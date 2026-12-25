#pragma once

#include "ringbuffer.hpp"

#include <span>


namespace logweaver::impl {

    // Views borrow the storage. Reacquire after mutation or relocation.
    class RingReader {

    public:

        [[nodiscard]]
        std::size_t capacity() const noexcept { return ring_.capacity(); }

        [[nodiscard]]
        std::optional<std::uint64_t> count() const noexcept
        {
            const auto state = ring_.state();

            if (!state || state->pending())
                return std::nullopt;

            return state->count;
        }

        [[nodiscard]]
        std::optional<RecordPosition> first() const noexcept
        {
            return ring_.first();
        }

        [[nodiscard]]
        std::optional<RecordPosition> last() const noexcept
        {
            return ring_.last();
        }

        [[nodiscard]]
        std::optional<RecordPosition> next(const RecordPosition& position) const noexcept
        {
            return ring_.next(position);
        }

        [[nodiscard]]
        std::optional<RecordPosition> prev(const RecordPosition& position) const noexcept
        {
            return ring_.prev(position);
        }

        [[nodiscard]]
        std::optional<RecordPosition> find_after(counter_t counter) const noexcept
        {
            return ring_.find_after(counter);
        }

        [[nodiscard]]
        std::optional<RecordPosition> find_after_time(timestamp_t time) const noexcept
        {
            return ring_.find_after_time(time);
        }

        [[nodiscard]]
        std::optional<RecordPosition> from_end(std::uint64_t index) const noexcept
        {
            return ring_.from_end(index);
        }

    private:

        friend class RingBuffers;

        explicit RingReader(MutableBlob memory) noexcept : ring_(memory) {}

        RingBuffer ring_;
    };


    struct CollectionRepair {

        RingError error{};
        std::uint64_t buffers{};
        std::uint64_t recovered{};
        std::uint64_t discarded{};
        counter_t counter{};
        bool state_reconstructed{};
        bool configuration_restored{};
        bool discarded_known{true};

        [[nodiscard]]
        explicit operator bool() const noexcept
        {
            return error == RingError::none;
        }
    };


    struct MergedRecord {

        std::size_t index{};
        RecordPosition position{};
    };


    // Both workspace and storage must stay alive and unchanged by the
    // caller until iteration ends. A null result with error() == none is EOF.
    class RingCursor {

    public:

        class Slot {
            friend class RingCursor;
            friend class RingBuffers;

            MutableBlob memory_{};
            RingState state_{};
            MergedRecord candidate_{};
            std::uint64_t remaining_{};
        };

        [[nodiscard]]
        std::optional<MergedRecord> next() noexcept;

        [[nodiscard]]
        RingError error() const noexcept { return error_; }

    private:

        friend class RingBuffers;

        std::span<Slot> slots_{};
        bool reverse_{};
        RingError error_{};
        counter_t limit_{};
        std::optional<counter_t> previous_{};

        void advance(Slot& slot) noexcept;
    };


    class RingBuffers {

    public:

        using Sizes = std::span<const std::uint64_t>;
        using Workspace = std::span<RingCursor::Slot>;
        using Selection = std::span<const std::size_t>;

        explicit RingBuffers(MutableBlob buffer) noexcept : buffer_(buffer) {}

        // Sizes include each individual RingHeader. Extra trailing bytes
        // are unused but included in the stored total memory size.
        [[nodiscard]]
        static std::optional<std::size_t> required_size(Sizes sizes) noexcept;

        [[nodiscard]]
        RingError initialize(Sizes sizes) noexcept;

        [[nodiscard]]
        std::optional<std::size_t> size() const noexcept;

        [[nodiscard]]
        std::optional<RingReader> buffer(std::size_t index) const noexcept;

        [[nodiscard]]
        std::optional<std::uint64_t> total_count() const noexcept;

        [[nodiscard]]
        std::optional<counter_t> counter() const noexcept;

        [[nodiscard]]
        WriteResult write(std::size_t index, const LogEntry& entry) noexcept;

        [[nodiscard]]
        RingCursor forward(Workspace workspace, counter_t after = 0) const noexcept;

        [[nodiscard]]
        RingCursor forward(
            Workspace workspace,
            Selection indices,
            counter_t after = 0
        ) const noexcept;

        [[nodiscard]]
        RingCursor reverse(Workspace workspace) const noexcept;

        [[nodiscard]]
        RingCursor reverse(Workspace workspace, Selection indices) const noexcept;

        [[nodiscard]]
        RingError validate() const noexcept;

        // Fallback must be the original partition, never a guessed layout.
        // If every copy of a watermark and its records is destroyed,
        // that watermark cannot be inferred from surviving bytes.
        [[nodiscard]]
        CollectionRepair repair(Sizes fallback = {}) noexcept;

    private:

        friend class RingBuffer;

        MutableBlob buffer_;

        static void reserve(MutableBlob states, counter_t counter) noexcept;

        [[nodiscard]]
        RingCursor cursor(
            Workspace workspace,
            std::optional<Selection> indices,
            bool reverse,
            counter_t after
        ) const noexcept;
    };


} // namespace logweaver::impl
