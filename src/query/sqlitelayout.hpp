// File: src/query/sqlitelayout.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"

#include <array>
#include <string>


namespace logweaver::impl::query::layout {

    // Stored fields match the first logical slots. The derived local_time
    // uses time and utc_offset. Event lookup substitutes size for content and
    // appends the ID and the requested position. Selection projects ingestion_id and utc_ns.
    inline constexpr std::array columns{
        "storage_id", "counter", "record_crc", "ring", "received_ns", "time_base", "monotonic_ns",
        "utc_ns", "hostname", "process", "pid", "tid", "severity", "tag", "message", "format", "blob",
        "utc_offset_minutes"
    };
    constexpr int slot(Field field) { return static_cast<int>(field); }
    inline constexpr int ingestion = static_cast<int>(columns.size());
    inline constexpr int position = ingestion + 1;
    inline constexpr int count = position + 1;
    static_assert(slot(Field::utc_offset) + 1 == ingestion);
    static_assert(slot(Field::local_time) == ingestion);

    constexpr const char* name(int index)
    {
        if (index == position)
            return "position";
        if (index == ingestion)
            return "ingestion_id";
        return index == slot(Field::blob) ? "attachment_size" : columns[index];
    }

    inline std::string event_lookup(std::size_t count_ids)
    {
        std::string sql = "WITH requested(position,id) AS (VALUES ";
        for (std::size_t i = 0; i < count_ids; ++i) {
            if (i)
                sql += ", ";
            sql += "(" + std::to_string(i) + ", ?" + std::to_string(i + 1) + ")";
        }
        sql += ") SELECT ";
        for (int i = 0; i < count; ++i) {
            if (i)
                sql += ", ";
            if (i == position)
                sql += "r.";
            else if (i == slot(Field::blob))
                sql += "length(m.blob) AS ";
            else
                sql += "m.";
            sql += name(i);
        }
        return sql + " FROM requested AS r LEFT JOIN events AS m ON m.ingestion_id = r.id";
    }

    // Guard the one-based conversion and handle zero-length blobs explicitly.
    inline constexpr auto attachment_lookup = R"(
        SELECT length(blob),
               CASE WHEN ?2 < length(blob) AND ?3 > 0 THEN substr(blob, ?2 + 1, min(?3, length(blob) - ?2))
                    ELSE X'' END
        FROM events WHERE ingestion_id = ?1
    )";

} // namespace logweaver::impl::query::layout
