// File: src/query/calendar.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "calendar.hpp"
#include "sql.hpp"

#include <chrono>
#include <limits>


namespace logweaver::impl::query::calendar {

    using namespace std::chrono;
    using Error = GenerationErrorCode;

    namespace {

        constexpr std::int64_t billion = 1'000'000'000;
        constexpr std::int64_t low = std::numeric_limits<std::int64_t>::min();
        constexpr std::int64_t high = std::numeric_limits<std::int64_t>::max();

        // Split before applying an offset. A floored second by itself can
        // be outside the nanosecond range even for a valid final instant.
        struct Split {
            std::int64_t whole;
            std::int64_t fraction;
        };

        constexpr Split split(std::int64_t ns)
        {
            const auto remainder = ns % billion;
            return {ns / billion - (remainder < 0), remainder < 0 ? remainder + billion : remainder};
        }

        Timestamp combine(std::int64_t whole, std::int64_t fraction)
        {
            constexpr auto minimum = split(low);
            constexpr auto maximum = split(high);
            if (whole < minimum.whole || (whole == minimum.whole && fraction < minimum.fraction) ||
                whole > maximum.whole || (whole == maximum.whole && fraction > maximum.fraction))
                throw GenerationError(Error::timestamp_out_of_range, "Instant outside signed Unix nanoseconds");
            if (whole == minimum.whole)
                return {low + (fraction - minimum.fraction)};
            return {whole * billion + fraction};
        }

    } // namespace

    std::int64_t number(Date d)
    {
        return sys_days{year{d.year}/month{d.month}/day{d.day}}.time_since_epoch().count();
    }

    Offset::Offset(std::int64_t minutes) : minutes_(minutes)
    {
        if (!valid_utc_offset(minutes))
            throw GenerationError(Error::invalid_offset, "UTC offset must be between -1439 and 1439 minutes");
    }

    Timestamp Offset::resolve(LocalDateTime value) const
    {
        const auto offset = value.offset_minutes ? Offset{*value.offset_minutes} : *this;
        const auto [whole, fraction] = split(value.time.ns);
        return combine(number(value.date) * 86400 + whole - offset.minutes() * 60, fraction);
    }

    Components Offset::local(Timestamp stamp) const
    {
        const auto [whole, fraction] = split(stamp.ns);
        const seconds wall{whole + minutes_ * 60};
        const auto midnight = floor<days>(wall);
        return {midnight.count(), (wall - midnight).count() * billion + fraction};
    }

    Cut Offset::cut(std::int64_t day_number) const
    {
        // A midnight is an integral second. The minimum timestamp has a
        // positive fractional part, so its floored second already precedes it.
        const auto start = day_number * 86400 - minutes_ * 60;
        if (start <= split(low).whole)
            return {Cut::before, {}};
        if (start > split(high).whole)
            return {Cut::after, {}};
        return {Cut::finite, combine(start, 0)};
    }

} // namespace logweaver::impl::query::calendar
