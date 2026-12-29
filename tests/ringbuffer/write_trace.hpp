// File: tests/ringbuffer/write_trace.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../../src/ringbuffer/binary.hpp"

#include <vector>


namespace logweaver::impl::fault {

    struct ByteWrite {

        std::size_t offset{};

        std::byte value{};
    };


    void start(MutableBlob memory);
    std::vector<ByteWrite> stop() noexcept;
    std::size_t store_count() noexcept;


    using Memory = std::vector<std::byte>;

    using History = std::vector<ByteWrite>;


    template<class Operation>
    [[nodiscard]]
    History capture(
        MutableBlob memory,
        Operation operation
    )
    {
        start(memory);

        operation();

        return stop();
    }


    template<class Callback>
    void replay_crashes(
        Blob original,
        const History& history,
        Callback callback
    )
    {
        Memory memory(
            original.begin(),
            original.end()
        );

        std::size_t step{};

        callback(Blob{memory}, step);

        for (const auto& write : history) {
            memory[write.offset] = write.value;

            ++step;

            callback(Blob{memory}, step);
        }
    }


} // namespace logweaver::impl::fault
