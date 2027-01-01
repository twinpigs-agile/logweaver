// File: src/daemon/sqliteretention.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace logweaver::impl::daemon::retention {

    // The UTC index carries the integer primary key. Finish the bounded
    // read before deleting and take no writer lock on an empty pass.
    inline constexpr auto select_keys = R"(
        SELECT ingestion_id FROM events INDEXED BY events_utc_ns
        WHERE utc_ns < ? ORDER BY utc_ns LIMIT ?
    )";

    inline constexpr auto delete_event = "DELETE FROM events WHERE ingestion_id = ?";

} // namespace logweaver::impl::daemon::retention
