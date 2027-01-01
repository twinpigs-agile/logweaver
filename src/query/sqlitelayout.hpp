// File: src/query/sqlitelayout.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"

#include <array>
#include <string_view>


namespace logweaver::impl::query::layout {

    // Stored fields match the first logical slots. The derived local_time
    // uses time and utc_offset. Delivery substitutes size for content and
    // appends a private ingestion coordinate after the stored fields.
    inline constexpr std::array columns{
        "storage_id", "counter", "record_crc", "ring", "received_ns", "time_base", "monotonic_ns",
        "utc_ns", "hostname", "process", "pid", "tid", "severity", "tag", "message", "format", "blob",
        "utc_offset_minutes"
    };
    constexpr int slot(Field field) { return static_cast<int>(field); }
    inline constexpr int ingestion = static_cast<int>(columns.size());
    inline constexpr int count = ingestion + 1;
    static_assert(slot(Field::utc_offset) + 1 == ingestion);
    static_assert(slot(Field::local_time) == ingestion);

    constexpr const char* name(int index)
    {
        if (index == ingestion)
            return "ingestion_id";
        return index == slot(Field::blob) ? "attachment_size" : columns[index];
    }

    inline std::string select_events()
    {
        std::string sql = "SELECT ";
        for (int i = 0; i < count; ++i) {
            if (i)
                sql += ", ";
            if (i == slot(Field::blob))
                sql += "length(m.blob) AS ";
            else
                sql += "m.";
            sql += name(i);
        }
        return sql + " FROM events AS m WHERE ";
    }

    inline std::string event_lookup() { return select_events() + "m.ingestion_id = ?1"; }

    // Guard the one-based conversion and handle zero-length blobs explicitly.
    inline constexpr auto attachment_lookup = R"(
        SELECT length(blob),
               CASE WHEN ?2 < length(blob) AND ?3 > 0 THEN substr(blob, ?2 + 1, min(?3, length(blob) - ?2))
                    ELSE X'' END
        FROM events WHERE ingestion_id = ?1
    )";

} // namespace logweaver::impl::query::layout
