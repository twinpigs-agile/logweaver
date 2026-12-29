// File: src/ringbuffer/ringsnapshot.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "ringbuffer.hpp"

#include <iterator>
#include <ranges>


namespace logweaver::impl {

    // Borrows only the caller's copy. Keep it alive and unchanged through
    // validation and the lifetime of all iterators, records and field views.
    // The range is empty until validate() proves the entire unread suffix.
    class RingSnapshot : public std::ranges::view_interface<RingSnapshot> {

    public:

        template<bool Reverse>
        class BasicIterator {

        public:

            using iterator_concept = std::bidirectional_iterator_tag;
            using iterator_category = std::input_iterator_tag;
            using value_type = Record;
            using difference_type = std::ptrdiff_t;
            using reference = Record;
            using pointer = void;

            BasicIterator() noexcept = default;

            [[nodiscard]]
            Record operator*() const noexcept { return *current_; }

            BasicIterator& operator++() noexcept
            {
                move<false>();
                return *this;
            }

            BasicIterator& operator--() noexcept
            {
                move<true>();
                return *this;
            }

            BasicIterator operator++(int) noexcept
            {
                auto copy = *this;
                ++*this;
                return copy;
            }

            BasicIterator operator--(int) noexcept
            {
                auto copy = *this;
                --*this;
                return copy;
            }

            [[nodiscard]]
            bool operator==(const BasicIterator& other) const noexcept
            {
                return bytes_.data() == other.bytes_.data() &&
                       bytes_.size() == other.bytes_.size() && offset_ == other.offset_;
            }

        private:

            friend class RingSnapshot;

            BasicIterator(Blob bytes, std::size_t last, bool end) noexcept
                : bytes_(bytes), last_(last)
            {
                seek(end || bytes.empty() ? bytes.size() : Reverse ? last : 0);
            }

            void seek(std::size_t offset) noexcept
            {
                current_ = offset < bytes_.size() ? read_record(bytes_.subspan(offset)) : std::nullopt;
                offset_ = current_ ? offset : bytes_.size();
            }

            template<bool Decrement>
            void move() noexcept
            {
                if (!current_) {
                    if (Decrement && !bytes_.empty())
                        seek(Reverse ? 0 : last_);
                    return;
                }

                if constexpr (Reverse != Decrement) {
                    const auto step = current_->prev();
                    seek(step && step <= offset_ ? offset_ - step : bytes_.size());
                } else {
                    const auto step = current_->next();
                    seek(step && step <= last_ - offset_ ? offset_ + step : bytes_.size());
                }
            }

            Blob bytes_{};
            std::size_t last_{};
            std::size_t offset_{};
            std::optional<Record> current_;
        };

        using iterator = BasicIterator<false>;
        using const_iterator = iterator;
        using reverse_iterator = BasicIterator<true>;
        using const_reverse_iterator = reverse_iterator;

        [[nodiscard]] iterator begin() const noexcept { return {unread(), last_ - first_unread_, false}; }
        [[nodiscard]] iterator end() const noexcept { return {unread(), last_ - first_unread_, true}; }
        [[nodiscard]] iterator cbegin() const noexcept { return begin(); }
        [[nodiscard]] iterator cend() const noexcept { return end(); }
        [[nodiscard]] reverse_iterator rbegin() const noexcept { return {unread(), last_ - first_unread_, false}; }
        [[nodiscard]] reverse_iterator rend() const noexcept { return {unread(), last_ - first_unread_, true}; }
        [[nodiscard]] reverse_iterator crbegin() const noexcept { return rbegin(); }
        [[nodiscard]] reverse_iterator crend() const noexcept { return rend(); }

        [[nodiscard]]
        std::ranges::subrange<iterator> oldest_first() const noexcept { return {begin(), end()}; }

        [[nodiscard]]
        std::ranges::subrange<reverse_iterator> newest_first() const noexcept { return {rbegin(), rend()}; }

        // Retry full_snapshot_required with {committed.counter, invalid_offset}.
        // Errors and empty results leave the committed cursor unchanged.
        [[nodiscard]] RingError validate() noexcept;
        [[nodiscard]] bool full() const noexcept { return skipped_ == 0; }
        [[nodiscard]] std::size_t size() const noexcept { return unread_count_; }
        [[nodiscard]] ReadCursor cursor() const noexcept { return unread_count_ ? tail_ : committed_; }

    private:

        friend class RingReader;

        [[nodiscard]]
        Blob unread() const noexcept { return unread_count_ ? bytes_.subspan(first_unread_) : Blob{}; }

        Blob bytes_{};
        ReadCursor committed_{};
        ReadCursor tail_{}; // Original absolute offset, counter published only on success.
        counter_t watermark_{};
        std::size_t capacity_{};
        std::size_t count_{};
        std::size_t skipped_{}; // Distance from the actual first record to the copy.
        std::size_t last_{}; // Local offset of the last record in bytes_.
        std::size_t first_unread_{};
        std::size_t unread_count_{};
    };


    struct SnapshotResult {
        RingError error{};
        std::size_t bytes{};
        std::size_t required_bytes{}; // Exact interval size on buffer_too_small.
        RingSnapshot snapshot{};

        [[nodiscard]]
        explicit operator bool() const noexcept { return error == RingError::none; }
    };


    static_assert(std::bidirectional_iterator<RingSnapshot::iterator>);
    static_assert(std::bidirectional_iterator<RingSnapshot::reverse_iterator>);
    static_assert(std::ranges::bidirectional_range<const RingSnapshot>);
    static_assert(std::ranges::common_range<RingSnapshot>);

} // namespace logweaver::impl

template<>
inline constexpr bool std::ranges::enable_borrowed_range<logweaver::impl::RingSnapshot> = true;
