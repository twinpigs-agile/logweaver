// File: src/platform/mutexname.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>


namespace logweaver::impl::detail {

    // A one-to-one spelling even on case-insensitive filesystems. Include
    // the protocol version so incompatible layouts cannot be mistaken for it.
    inline std::string mutex_filename(std::string_view name)
    {
        if (name.empty() || name.size() > 80)
            throw std::invalid_argument("Expected a mutex name of 1..80 bytes");

        constexpr char hex[] = "0123456789abcdef";
        std::string result{"mutex-v1-"};
        for (const unsigned char byte : name) {
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
        return result;
    }

    std::filesystem::path mutex_path(std::string_view name);

#ifdef LOGWEAVER_STORAGE_TESTING
    void interrupt_mutex_initialization();
#endif

} // namespace logweaver::impl::detail
