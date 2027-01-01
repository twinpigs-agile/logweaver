// File: src/query/parser.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "lexer.hpp"


namespace logweaver::impl::query {

    [[nodiscard]] Program parse_program(std::string_view);
    [[nodiscard]] Expression parse_expression(std::string_view);

} // namespace logweaver::impl::query
