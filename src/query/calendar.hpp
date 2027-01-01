// File: src/query/calendar.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"


namespace logweaver::impl::query::calendar {

    struct Components {
        std::int64_t day;
        std::int64_t tod;
    };

    struct Cut {
        enum Kind { before, finite, after } kind;
        Timestamp instant;
    };

    std::int64_t number(Date);

    class Offset {
    public:
        explicit Offset(std::int64_t minutes);
        [[nodiscard]] std::int64_t minutes() const { return minutes_; }
        [[nodiscard]] Timestamp resolve(LocalDateTime) const;
        [[nodiscard]] Components local(Timestamp) const;
        [[nodiscard]] Cut cut(std::int64_t day_number) const;

    private:
        std::int64_t minutes_;
    };

} // namespace logweaver::impl::query::calendar
