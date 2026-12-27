// File: src/platform/process.hpp
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>


namespace logweaver::impl::platform {

    struct ProcessInfo {
        std::uint64_t pid{};
        std::string hostname;
        std::string name;
        std::size_t page_size{};
    };

    ProcessInfo process_info();
    std::uint64_t thread_id();

} // namespace logweaver::impl::platform
