// File: src/daemon/sqlitedefinition.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <optional>
#include <string_view>


namespace logweaver::impl::daemon::ddl {

    // Only the token forms in the version 1 singleton and guard. An empty
    // view means end of input. Unsupported or incomplete tokens fail closed.
    inline std::optional<std::string_view> next(std::string_view& sql) noexcept
    {
        for (;;) {
            const auto start = sql.find_first_not_of(" \t\n\r\f");
            if (start == sql.npos)
                return std::string_view{};
            sql.remove_prefix(start);
            if (sql.starts_with("--")) {
                const auto end = sql.find('\n');
                sql.remove_prefix(end == sql.npos ? sql.size() : end);
            } else if (sql.starts_with("/*")) {
                const auto end = sql.find("*/", 2);
                if (end == sql.npos)
                    return std::nullopt;
                sql.remove_prefix(end + 2);
            } else {
                break;
            }
        }

        constexpr std::string_view word = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
        std::size_t size = 1;
        if (word.find(sql.front()) != word.npos) {
            size = std::min(sql.size(), sql.find_first_not_of(word));
        } else if (sql.front() == '\'') {
            for (;;) {
                const auto end = sql.find('\'', size);
                if (end == sql.npos)
                    return std::nullopt;
                size = end + 1;
                if (size == sql.size() || sql[size] != '\'')
                    break;
                ++size; // Doubled apostrophe within a string.
            }
        } else if (sql.starts_with("<=") || sql.starts_with(">=")) {
            size = 2;
        } else if (std::string_view("(),.=;").find(sql.front()) == sql.npos) {
            return std::nullopt;
        }

        const auto token = sql.substr(0, size);
        sql.remove_prefix(size);
        return token;
    }

    inline bool same_definition(std::string_view stored, std::string_view expected) noexcept
    {
        const auto fold = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : int(c); };
        bool can_terminate = false;
        for (;;) {
            const auto a = next(stored);
            const auto b = next(expected);
            if (!a || !b)
                return false;
            if (a->empty() != b->empty()) {
                // Only one unmatched terminator may follow the statement.
                const auto extra = a->empty() ? *b : *a;
                auto& rest = a->empty() ? expected : stored;
                return can_terminate && extra == ";" && next(rest) == std::string_view{};
            }
            if (a->empty())
                return true;
            if (a->front() == '\'' ? *a != *b : !std::ranges::equal(*a, *b, {}, fold, fold))
                return false;
            can_terminate = *a != ";";
        }
    }

} // namespace logweaver::impl::daemon::ddl
