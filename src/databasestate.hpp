// File: src/databasestate.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "clockmetadata.hpp"


namespace logweaver::impl {

    struct DatabaseState {
        Uuid database_id;
        std::int64_t last_ingestion_id;
        bool operator==(const DatabaseState&) const = default;
    };

} // namespace logweaver::impl
