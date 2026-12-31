// File: src/query/sqlitegenerator.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "sql.hpp"


namespace logweaver::impl::query {

    class SQLiteGenerator final : public SqlGenerator {
    public:
        [[nodiscard]] GeneratedQuery generate(
            const AnalyzedProgram&, const QueryContext&, const DeliveryContext&) const override;
        [[nodiscard]] GeneratedQuery generate(
            const AnalyzedSearch&, const QueryContext&, const DeliveryContext&) const override;
    };

} // namespace logweaver::impl::query
