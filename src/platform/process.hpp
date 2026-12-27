// File: src/platform/process.hpp
#pragma once

#include <cstdint>
#include <string>


namespace logweaver::impl::platform {

    struct ProcessInfo {
        std::uint64_t pid{};
        std::string hostname;
        std::string name;
    };

    ProcessInfo process_info();
    std::uint64_t thread_id();

} // namespace logweaver::impl::platform
