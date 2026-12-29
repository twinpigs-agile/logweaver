// File: tests/ringbuffer/storage_fixture.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../../src/ringbuffer/ringbuffers.hpp"
#include "../../src/ringbuffer/storageformat.hpp"

#include <algorithm>


namespace logweaver::impl::fixture {

    inline constexpr StorageMetadata metadata{
        {0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL},
        {{11, 22}, 1000, 10000000, -42, 123}
    };

    inline std::size_t start(RingBuffers::Sizes sizes, std::size_t index)
    {
        auto offset = storage::data_offset(sizes.size());
        for (auto size : sizes.first(index))
            offset += size;
        return offset;
    }

    template<class Span>
    Span ring(Span bytes, RingBuffers::Sizes sizes, std::size_t index)
    {
        return bytes.subspan(start(sizes, index), sizes[index]);
    }

    inline MutableBlob records(MutableBlob region)
    {
        return region.subspan(RingState::serialized_size, region.size() - RingHeader::serialized_size);
    }

    inline void erase_states(MutableBlob region, std::byte value = {})
    {
        std::ranges::fill(region.first(RingState::serialized_size), value);
        std::ranges::fill(region.last(RingState::serialized_size), value);
    }

    inline void erase_counters(MutableBlob memory)
    {
        for (auto copy : {0, 1})
            std::ranges::fill(storage::state_bytes(memory, copy), std::byte{});
    }

    template<class Header>
    void checksum(MutableBlob bytes)
    {
        constexpr auto offset = Header::Layout::template offset<&Header::crc>();
        write_at(bytes, offset, crc32(bytes.first(offset)));
    }

    inline void counter(MutableBlob memory, counter_t value)
    {
        for (auto copy : {0, 1}) {
            auto bytes = storage::state_bytes(memory, copy);
            write_header(bytes, storage::Global{storage::Global::magic, value, value});
            checksum<storage::Global>(bytes);
        }
    }

} // namespace logweaver::impl::fixture
