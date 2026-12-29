// File: src/platform/process.hpp
// SPDX-License-Identifier: Apache-2.0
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

    // Called once by the process-lifetime client after opening storage.
#ifdef _WIN32
    inline void register_pid_refresh(std::uint64_t&) noexcept {}
#else
    void register_pid_refresh(std::uint64_t& pid);
#endif

} // namespace logweaver::impl::platform
