// File: src/query/lexer.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ir.hpp"
#include "source.hpp"

#include <stdexcept>
#include <string_view>


namespace logweaver::impl::query {

    enum class SyntaxCode {
        lexical, invalid_literal, incomplete_expression, unexpected_token,
        missing_delimiter, unknown_function, complexity_limit
    };

    struct SyntaxError : std::runtime_error {
        SyntaxCode code;
        SourceSpan span;
        std::string expected;

        SyntaxError(SyntaxCode code, SourceSpan span, const std::string& message, std::string expected = {})
            : std::runtime_error(message), code(code), span(span), expected(std::move(expected)) {}
    };

    enum class TokenKind { word, variable, constant, literal, symbol, end };

    struct Token {
        TokenKind kind{};
        SourceSpan span;
        std::string spelling;
        Value value{};
        bool requires_minus{}; // Magnitude 2^63, accepted only under unary minus.
    };

    [[nodiscard]] std::vector<Token> lex(std::string_view source);

} // namespace logweaver::impl::query
