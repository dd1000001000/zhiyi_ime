// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_PHRASE_CALENDAR_H_
#define CXXIME_PHRASE_CALENDAR_H_

#include <ctime>

namespace cxxime::phrase_calendar {

// Days since 1970-01-01 of a calendar date, and back (H. Hinnant's civil-date formulas).
inline long long days_from_civil(long long y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

inline void civil_from_days(long long z, long long* y, int* m, int* d) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    *d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    *m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

// `t` moved by `days` whole days; the time of day stays.
inline std::tm shift_days(const std::tm& t, int days) {
    long long y = 0;
    int m = 0, d = 0;
    const long long z = days_from_civil(t.tm_year + 1900LL, t.tm_mon + 1, t.tm_mday) + days;
    civil_from_days(z, &y, &m, &d);
    std::tm out = t;
    out.tm_year = static_cast<int>(y - 1900);
    out.tm_mon = m - 1;
    out.tm_mday = d;
    out.tm_wday = static_cast<int>(((z % 7) + 7 + 4) % 7); // 1970-01-01 was a Thursday
    out.tm_yday = static_cast<int>(z - days_from_civil(y, 1, 1));
    return out;
}

} // namespace cxxime::phrase_calendar

#endif // CXXIME_PHRASE_CALENDAR_H_
