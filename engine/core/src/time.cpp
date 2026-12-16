#include "slash/core/time.hpp"

namespace slash {
namespace {

std::string pad(std::int64_t value, int width) {
    std::string text = std::to_string(value);
    while (static_cast<int>(text.size()) < width) {
        text.insert(text.begin(), '0');
    }
    return text;
}

struct Civil {
    std::int64_t year = 0;
    std::int64_t month = 0;
    std::int64_t day = 0;
};

// The civil date of a day, after Howard Hinnant's algorithm (public domain).
Civil civil_from_days(std::int64_t days) {
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - (era * 146097);
    const std::int64_t yoe = (doe - (doe / 1460) + (doe / 36524) - (doe / 146096)) / 365;
    const std::int64_t doy = doe - ((365 * yoe) + (yoe / 4) - (yoe / 100));
    const std::int64_t mp = ((5 * doy) + 2) / 153;
    const std::int64_t day = doy - (((153 * mp) + 2) / 5) + 1;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    return {yoe + (era * 400) + (month <= 2 ? 1 : 0), month, day};
}

} // namespace

std::string format_utc_time(std::int64_t unix_milliseconds) {
    std::int64_t seconds = unix_milliseconds / 1000;
    std::int64_t millis = unix_milliseconds % 1000;
    if (millis < 0) {
        millis += 1000;
        --seconds;
    }
    std::int64_t days = seconds / 86400;
    std::int64_t of_day = seconds % 86400;
    if (of_day < 0) {
        of_day += 86400;
        --days;
    }
    const Civil date = civil_from_days(days);
    return pad(date.year, 4) + "-" + pad(date.month, 2) + "-" + pad(date.day, 2) + "T" +
           pad(of_day / 3600, 2) + ":" + pad((of_day / 60) % 60, 2) + ":" + pad(of_day % 60, 2) +
           "." + pad(millis, 3) + "Z";
}

} // namespace slash
