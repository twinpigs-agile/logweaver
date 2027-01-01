// File: src/query/parameters.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "parameters.hpp"
#include "names.hpp"

#include <cmath>


namespace logweaver::impl::query {

    namespace {

        using Error = SemanticErrorCode;

        AnalyzedExpression checked(const Expression& input, const ResultType& declared)
        {
            if (const auto* literal = std::get_if<Value>(&input)) {
                if (std::holds_alternative<std::nullptr_t>(*literal)) {
                    if (!declared.nullable)
                        throw SemanticError(Error::invalid_null, "Parameter does not allow NULL");
                    return {*literal, declared};
                }
                if (const auto* real = std::get_if<double>(literal); real && !std::isfinite(*real))
                    throw SemanticError(Error::parameter_type, "Expected a finite real");
                auto value = SemanticAnalyzer::literal(*literal);
                if (!std::holds_alternative<LocalDateTime>(*literal) && value.type.shape == declared.shape) {
                    value.type = declared;
                    return value;
                }
            } else if (const auto* op = std::get_if<Operation>(&input)) {
                const auto* tuple = std::get_if<TupleType>(&declared.shape);
                const auto* list = std::get_if<SequenceType>(&declared.shape);
                if ((tuple && op->opcode == Opcode::tuple && tuple->elements.size() == op->operands.size()) ||
                    (list && op->opcode == Opcode::list)) {
                    AnalyzedOperation result{op->opcode, {}};
                    for (std::size_t i = 0; i < op->operands.size(); ++i)
                        result.operands.push_back(checked(op->operands[i], list ? *list->element : tuple->elements[i]));
                    return {std::move(result), declared};
                }
            }
            throw SemanticError(Error::parameter_type, "Expected literal data of type " + type_name(declared));
        }

    } // namespace

    bool ParameterDeclaration::operator==(const ParameterDeclaration& other) const
    {
        return folded(name) == folded(other.name) && type == other.type;
    }

    Parameters bind_parameters(const AnalyzedProgram& program, const ParameterValues& supplied)
    {
        std::map<std::string, const Expression*> values;
        for (const auto& item : supplied)
            if (!values.emplace(folded(item.name), &item.expression).second)
                throw SemanticError(Error::duplicate_parameter, "Duplicate value $" + item.name, {}, item.name);

        auto result = std::shared_ptr<BoundParameters>(new BoundParameters(program.parameters));
        for (const auto& p : program.parameters) {
            const auto it = values.find(folded(p.name));
            if (it == values.end())
                throw SemanticError(Error::missing_parameter, "Missing value $" + p.name, {}, p.name, p.first_use);
            try {
                result->values_.push_back(checked(*it->second, p.type));
            } catch (const SemanticError& e) {
                throw SemanticError(e.code, "Invalid value for $" + p.name + " (" + e.what() + ")", {}, p.name, p.first_use);
            }
            values.erase(it);
        }
        if (!values.empty()) {
            for (const auto& item : supplied)
                if (values.contains(folded(item.name)))
                    throw SemanticError(Error::unexpected_parameter, "Unexpected value $" + item.name, {}, item.name);
        }
        return result;
    }

} // namespace logweaver::impl::query
