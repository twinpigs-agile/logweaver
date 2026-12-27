// File: src/ringbuffer/ringbuffers.hpp
#pragma once

#include "../clockmetadata.hpp"
#include "ringbuffer.hpp"
#include "recordbatch.hpp"

#include <iterator>
#include <ranges>
#include <span>


namespace logweaver::impl {

    struct CopyResult {
        RingError error{};
        std::size_t bytes{};
        std::size_t records{};
        counter_t last_counter{};
        bool more{};

        [[nodiscard]]
        explicit operator bool() const noexcept { return error == RingError::none; }
    };


    // The supplied memory must outlive readers, iterators and record views.
    // A write or repair that changes this ring invalidates its iterators and
    // record views. Obtain fresh ones from the reader after the change.
    // Reinitializing or relocating storage invalidates all views of it.
    // The caller must exclude concurrent modification during iteration.
    class RingReader {

    public:

        // Traversal checks record extents, links and counter order. Use
        // check_integrity(record) or validate() to verify payload CRCs.
        // A failed native traversal stops at its end. Inspect error() on the
        // traversing iterator to distinguish failure from ordinary exhaustion.
        // A standard adaptor may still attempt a dereference or another step
        // when corruption disconnects it from an interior endpoint. Such use
        // of a failed iterator throws its RingError. Validate storage first
        // when the caller requires exception-free use of arbitrary adaptors.
        template<bool Reverse>
        class BasicIterator {

        public:

            using iterator_concept = std::bidirectional_iterator_tag;
            // Legacy ForwardIterator requires an lvalue reference on dereference.
            using iterator_category = std::input_iterator_tag;
            using value_type = Record;
            using difference_type = std::ptrdiff_t;
            using reference = Record;
            using pointer = void;

            BasicIterator() noexcept = default;

            [[nodiscard]]
            Record operator*() const;

            BasicIterator& operator++();
            BasicIterator& operator--();

            BasicIterator operator++(int)
            {
                auto copy = *this;
                ++*this;
                return copy;
            }

            BasicIterator operator--(int)
            {
                auto copy = *this;
                --*this;
                return copy;
            }

            [[nodiscard]]
            bool operator==(const BasicIterator& other) const noexcept
            {
                return memory_.data() == other.memory_.data() &&
                       memory_.size() == other.memory_.size() &&
                       current_.data() == other.current_.data();
            }

            [[nodiscard]]
            RingError error() const noexcept { return error_; }

        private:

            friend class RingReader;

            explicit BasicIterator(MutableBlob memory) noexcept : memory_(memory) {}

            template<bool Newest>
            void open() noexcept;

            template<bool Older>
            void step() noexcept;

            void seek(offset_t offset, std::uint64_t index) noexcept;

            [[nodiscard]]
            offset_t offset() const noexcept;

            template<auto Member>
            [[nodiscard]]
            std::uint64_t state_field() const noexcept;

            void fail(RingError error) noexcept;

            MutableBlob memory_{};
            Blob current_{}; // Exact checked extent, empty at end.
            std::uint64_t index_{}; // Zero-based position in increasing counter order.
            RingError error_{};
            // Index of the checked serialized state, or state_count for a fresh end.
            std::uint8_t state_slot_{RingHeader::state_count};
        };

        using iterator = BasicIterator<false>;
        using const_iterator = iterator;
        using reverse_iterator = BasicIterator<true>;
        using const_reverse_iterator = reverse_iterator;

        [[nodiscard]]
        iterator begin() const noexcept;

        [[nodiscard]]
        iterator end() const noexcept { return iterator{ring_.buffer_}; }

        [[nodiscard]]
        iterator cbegin() const noexcept { return begin(); }

        [[nodiscard]]
        iterator cend() const noexcept { return end(); }

        [[nodiscard]]
        reverse_iterator rbegin() const noexcept;

        [[nodiscard]]
        reverse_iterator rend() const noexcept { return reverse_iterator{ring_.buffer_}; }

        [[nodiscard]]
        reverse_iterator crbegin() const noexcept { return rbegin(); }

        [[nodiscard]]
        reverse_iterator crend() const noexcept { return rend(); }

        [[nodiscard]]
        std::ranges::subrange<iterator> oldest_first() const noexcept { return {begin(), end()}; }

        [[nodiscard]]
        std::ranges::subrange<reverse_iterator> newest_first() const noexcept { return {rbegin(), rend()}; }

        // Find the strict counter boundary from the tail. Failure during
        // this search produces an empty subrange with an error on begin().
        // Records beyond the search path are checked as iteration reaches them.
        [[nodiscard]]
        std::ranges::subrange<iterator> after(counter_t counter) const noexcept;

        // Copy complete records with greater counters in increasing order. The caller
        // excludes writes for this call and supplies separate storage.
        // bytes and records describe the copied prefix, even on corruption.
        // last_counter is zero for an empty prefix. more indicates a space
        // limit, with buffer_too_small if even the first record did not fit.
        // Check CRCs on RecordBatch{destination.first(result.bytes)} later.
        [[nodiscard]]
        CopyResult copy_after(counter_t counter, MutableBlob destination) const noexcept;

        [[nodiscard]]
        RingError validate() const noexcept { return ring_.validate(); }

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
        std::optional<RecordPosition> from_end(std::uint64_t index) const noexcept
        {
            return ring_.from_end(index);
        }

    private:

        friend class RingBuffers;

        explicit RingReader(MutableBlob memory) noexcept : ring_(memory) {}

        [[nodiscard]]
        CopyResult copy_from(iterator start, MutableBlob destination) const noexcept;

        RingBuffer ring_;
    };


    static_assert(std::bidirectional_iterator<RingReader::iterator>);
    static_assert(std::bidirectional_iterator<RingReader::reverse_iterator>);
    static_assert(std::ranges::bidirectional_range<RingReader>);
    static_assert(std::ranges::bidirectional_range<const RingReader>);
    static_assert(std::ranges::common_range<RingReader>);
    static_assert(std::ranges::bidirectional_range<decltype(std::declval<RingReader>().oldest_first())>);
    static_assert(std::ranges::common_range<decltype(std::declval<RingReader>().oldest_first())>);
    static_assert(std::ranges::bidirectional_range<decltype(std::declval<RingReader>().newest_first())>);
    static_assert(std::ranges::common_range<decltype(std::declval<RingReader>().newest_first())>);


    struct StorageMetadata {
        Uuid storage_uuid{};
        ClockMetadata clock{};
        bool operator==(const StorageMetadata&) const = default;
    };

    struct CollectionRepair {

        RingError error{};
        std::uint64_t buffers{};
        std::uint64_t recovered{};
        std::uint64_t discarded{};
        counter_t counter{};
        bool state_reconstructed{};
        bool configuration_restored{};
        bool metadata_restored{};
        bool discarded_known{true};

        [[nodiscard]]
        explicit operator bool() const noexcept
        {
            return error == RingError::none;
        }
    };


    class RingBuffers {

    public:

        using Sizes = std::span<const std::uint64_t>;

        explicit RingBuffers(MutableBlob buffer) noexcept : buffer_(buffer) {}

        // Sizes include both ends of each ring. Any unused space precedes
        // the final global table and headers at the end of the supplied span.
        [[nodiscard]]
        static std::optional<std::size_t> required_size(Sizes sizes) noexcept;

        [[nodiscard]]
        RingError initialize(Sizes sizes, StorageMetadata metadata, SeverityMapping mapping = {}) noexcept;

        // Indexed by the persistent Severity values. The default routes all
        // levels to ring zero. The mapping is immutable until reformat.
        [[nodiscard]]
        std::optional<SeverityMapping> severity_mapping() const noexcept;

        [[nodiscard]]
        std::optional<StorageMetadata> metadata() const noexcept;

        // Publish a new clock generation without changing the UUID or counter.
        [[nodiscard]]
        RingError update_clock(ClockMetadata clock) noexcept;

        [[nodiscard]]
        std::optional<std::size_t> size() const noexcept;

        [[nodiscard]]
        std::optional<RingReader> buffer(std::size_t index) const noexcept;

        [[nodiscard]]
        std::optional<std::uint64_t> total_count() const noexcept;

        [[nodiscard]]
        std::optional<counter_t> counter() const noexcept;

        // Route application events through the stored mapping. The dedicated
        // diagnostics path is the only routed path that can emit system.
        [[nodiscard]]
        WriteResult write(const LogEntry& entry) noexcept;

        // Fill entry.time_base from the same checked metadata used to
        // route the write. The caller supplies the monotonic sample.
        [[nodiscard]]
        WriteResult write_current(LogEntry& entry) noexcept;

        [[nodiscard]]
        WriteResult write_system(LogEntry entry) noexcept;

        // Explicit physical access bypasses routing and preserves severity.
        [[nodiscard]]
        WriteResult write(std::size_t index, const LogEntry& entry) noexcept;

        [[nodiscard]]
        RingError validate() const noexcept;

        // Fallback must be the original partition, never a guessed layout.
        // Repair requires a surviving storage identity and cannot generate one.
        // If every copy of a watermark and its records is destroyed,
        // that watermark cannot be inferred from surviving bytes.
        [[nodiscard]]
        CollectionRepair repair(Sizes fallback = {},
                                std::optional<SeverityMapping> mapping = std::nullopt) noexcept;

    private:

        friend class RingBuffer;

        MutableBlob buffer_;

        WriteResult write_impl(std::optional<std::size_t> index, const LogEntry& entry,
                               timestamp_t* current_base = nullptr) noexcept;
        static void reserve(MutableBlob memory, counter_t counter) noexcept;
    };


} // namespace logweaver::impl

// Iterators borrow the supplied storage and can outlive the reader object.
template<>
inline constexpr bool std::ranges::enable_borrowed_range<logweaver::impl::RingReader> = true;
