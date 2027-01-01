// File: src/query/text.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "parser.hpp"
#include "executor.hpp"


namespace logweaver::impl::query {

    [[nodiscard]] inline AnalyzedProgram analyze_text(std::string_view program,
                                                      const ParameterDeclarations& declarations = {})
    {
        return SemanticAnalyzer::analyze(parse_program(program), declarations);
    }

    [[nodiscard]] inline AnalyzedSearch analyze_navigation(std::string_view program, std::string_view expression,
                                                          const ParameterDeclarations& declarations = {})
    {
        return SemanticAnalyzer::analyze_search(parse_program(program), parse_expression(expression), declarations);
    }

    [[nodiscard]] inline QueryChunk execute_text(QueryExecutor& executor, std::string_view program,
                                                 InitialRequest request, const ParameterDeclarations& declarations = {},
                                                 const ParameterValues& values = {})
    {
        auto plan = analyze_text(program, declarations);
        if (request.parameters && !values.empty())
            throw SemanticError(SemanticErrorCode::duplicate_parameter, "Supply one set of parameter values");
        if (!request.parameters)
            request.parameters = bind_parameters(plan, values);
        return executor.execute(plan, request);
    }

} // namespace logweaver::impl::query
