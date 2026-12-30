// File: src/daemon/sqliteretention.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace logweaver::impl::daemon::retention {

    // Keep these statements separate. A composite IN subquery can cause
    // SQLite to scan the entire outer index even when the subquery is empty.
    inline constexpr auto select_keys = R"(
        SELECT storage_id, counter FROM events INDEXED BY events_utc_ns
        WHERE utc_ns < ? ORDER BY utc_ns LIMIT ?
    )";

    inline constexpr auto delete_event = "DELETE FROM events WHERE storage_id = ? AND counter = ?";

} // namespace logweaver::impl::daemon::retention
