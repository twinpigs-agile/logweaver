// File: src/query/names.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>
#include <string_view>


namespace logweaver::impl::query {

    constexpr bool identifier_start(char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    }

    constexpr bool digit(char c) { return c >= '0' && c <= '9'; }
    constexpr bool identifier_part(char c) { return identifier_start(c) || digit(c); }

    inline std::string folded(std::string_view name)
    {
        std::string result(name);
        for (auto& c : result)
            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
        return result;
    }

} // namespace logweaver::impl::query
