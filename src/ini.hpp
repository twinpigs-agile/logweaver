// File: src/ini.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>


namespace logweaver::impl {

    class ConfigError : public std::invalid_argument {
    public:
        using std::invalid_argument::invalid_argument;
    };

    // A closed stream means the file is missing. Other errors are fatal.
    std::ifstream open_config(const std::filesystem::path& file);

    class IniReader {
    public:
        IniReader(std::istream& input, const char* name) : input_(input), name_(name) {}

        // Views into the current line are valid until the next call to next().
        bool next(std::string_view& text);
        std::pair<std::string_view, std::string_view> entry(std::string_view text) const;
        std::uint64_t number(std::string_view text) const;
        [[noreturn]] void invalid(const std::string& message) const;

    private:
        std::istream& input_;
        const char* name_;
        std::size_t line_{};
        std::string raw_;
    };

} // namespace logweaver::impl
