// File: src/ringbuffer/recordbatch.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "ringbuffer.hpp"

#include <iterator>
#include <ranges>


namespace logweaver::impl {

    // A batch borrows exactly the copied bytes. They must remain stable for
    // all iterators, records and field views, independently of the source ring.
    // Packed copies omit gaps included in the original relative links, so
    // advance by serialized size even when the links are intact.
    class RecordBatch : public std::ranges::view_interface<RecordBatch> {

    public:

        class iterator {

        public:

            using iterator_concept = std::forward_iterator_tag;
            using iterator_category = std::input_iterator_tag;
            using value_type = Record;
            using difference_type = std::ptrdiff_t;
            using reference = Record;
            using pointer = void;

            iterator() noexcept = default;

            [[nodiscard]]
            Record operator*() const noexcept { return *current_; }

            iterator& operator++() noexcept
            {
                remaining_ = remaining_.subspan(current_->size());
                read();
                return *this;
            }

            iterator operator++(int) noexcept
            {
                auto copy = *this;
                ++*this;
                return copy;
            }

            [[nodiscard]]
            bool operator==(const iterator& other) const noexcept
            {
                return remaining_.data() == other.remaining_.data() &&
                       remaining_.size() == other.remaining_.size();
            }

            [[nodiscard]]
            RingError error() const noexcept { return error_; }

        private:

            friend class RecordBatch;

            explicit iterator(Blob bytes) noexcept : remaining_(bytes) { read(); }

            void read() noexcept
            {
                if (remaining_.empty()) {
                    current_.reset();
                    return;
                }

                current_ = read_record(remaining_);
                if (!current_) {
                    error_ = RingError::corrupted_record;
                    remaining_ = remaining_.last(0);
                }
            }

            Blob remaining_{};
            std::optional<Record> current_;
            RingError error_{};
        };

        RecordBatch() noexcept = default;
        explicit RecordBatch(Blob bytes) noexcept : bytes_(bytes) {}

        [[nodiscard]]
        iterator begin() const noexcept { return iterator{bytes_}; }

        [[nodiscard]]
        iterator end() const noexcept { return iterator{bytes_.last(0)}; }

        // Iteration stops at malformed framing. Explicit validation also
        // checks the CRC of each record and strictly increasing counters.
        [[nodiscard]]
        RingError validate() const noexcept
        {
            auto current = begin();
            const auto finish = end();
            counter_t previous{};

            for (; current != finish; ++current) {
                const auto record = *current;
                if (record.counter() <= previous || !check_payload(record))
                    return RingError::corrupted_record;
                previous = record.counter();
            }

            return current.error();
        }

    private:

        Blob bytes_{};
    };


    static_assert(std::ranges::forward_range<const RecordBatch>);
    static_assert(std::ranges::common_range<RecordBatch>);

} // namespace logweaver::impl

template<>
inline constexpr bool std::ranges::enable_borrowed_range<logweaver::impl::RecordBatch> = true;
