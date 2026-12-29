// File: src/ini.cpp
// SPDX-License-Identifier: Apache-2.0
#include "ini.hpp"

#include <cerrno>
#include <charconv>


namespace logweaver::impl {

    namespace {

        std::string_view trim(std::string_view text)
        {
            const auto first = text.find_first_not_of(" \t");
            if (first == text.npos)
                return {};
            return text.substr(first, text.find_last_not_of(" \t") - first + 1);
        }

    } // namespace

    std::ifstream open_config(const std::filesystem::path& file)
    {
        namespace fs = std::filesystem;
        if (fs::symlink_status(file).type() == fs::file_type::not_found)
            return {};
        if (!fs::is_regular_file(file))
            throw ConfigError("Expected a regular file for " + file.filename().string());
        std::ifstream input(file, std::ios::binary);
        if (!input)
            throw fs::filesystem_error("Cannot open configuration", file,
                                       std::error_code(errno, std::generic_category()));
        return input;
    }

    void IniReader::invalid(const std::string& message) const
    {
        throw ConfigError(std::string(name_) + ":" + std::to_string(line_) + ": " + message);
    }

    bool IniReader::next(std::string_view& text)
    {
        while (std::getline(input_, raw_)) {
            ++line_;
            text = raw_;
            if (line_ == 1 && text.starts_with("\xEF\xBB\xBF"))
                text.remove_prefix(3);
            if (text.ends_with('\r'))
                text.remove_suffix(1);
            if (text.find('\0') != text.npos || text.find('\r') != text.npos)
                invalid("invalid character");
            text = trim(text.substr(0, text.find_first_of("#;")));
            if (!text.empty())
                return true;
        }
        if (input_.bad() || !input_.eof())
            throw std::ios_base::failure(std::string("Cannot read ") + name_);
        return false;
    }

    std::pair<std::string_view, std::string_view> IniReader::entry(std::string_view text) const
    {
        const auto separator = text.find('=');
        if (separator == text.npos)
            invalid("expected key = value");
        const auto key = trim(text.substr(0, separator));
        const auto value = trim(text.substr(separator + 1));
        if (key.empty() || value.empty())
            invalid("empty key or value");
        return {key, value};
    }

    std::uint64_t IniReader::number(std::string_view text) const
    {
        if (text.empty())
            invalid("missing number");
        std::uint64_t value{};
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end)
            invalid("expected an unsigned decimal integer");
        return value;
    }

} // namespace logweaver::impl
