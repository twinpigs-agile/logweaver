// File: src/query/parameters.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "semantic.hpp"


namespace logweaver::impl::query {

    // Only Value and literal list/tuple constructors are accepted here.
    using ParameterValues = std::vector<Binding>;

    class BoundParameters;
    using Parameters = std::shared_ptr<const BoundParameters>;
    [[nodiscard]] Parameters bind_parameters(const AnalyzedProgram&, const ParameterValues&);

    class BoundParameters {
    public:
        const AnalyzedExpression& at(std::size_t i) const { return values_.at(i); }
        bool matches(const AnalyzedProgram& p) const { return declarations_ == p.parameters; }

    private:
        friend Parameters bind_parameters(const AnalyzedProgram&, const ParameterValues&);
        explicit BoundParameters(const ParameterDeclarations& declarations) : declarations_(declarations) {}
        ParameterDeclarations declarations_;
        std::vector<AnalyzedExpression> values_;
    };

} // namespace logweaver::impl::query
