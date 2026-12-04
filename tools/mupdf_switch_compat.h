#pragma once

#include <sys/types.h>
#include <time.h>

#undef quad

// devkitA64's newlib lacks timegm. Convert PDF metadata dates as UTC without
// changing process-global time zones or calling localtime/mktime.
static inline time_t qdnx_timegm(struct tm* date) {
    long long year = (long long)date->tm_year + 1900;
    const int month = date->tm_mon + 1;
    year -= month <= 2;
    const long long era = (year >= 0 ? year : year - 399) / 400;
    const int y = (int)(year - era * 400);
    const int m = month > 2 ? month - 3 : month + 9;
    const long long day = era * 146097 + y * 365 + y / 4 - y / 100 + (153 * m + 2) / 5 + date->tm_mday - 719469;
    const long long seconds = day * 86400 + date->tm_hour * 3600 + date->tm_min * 60 + date->tm_sec;
    return (long long)(time_t)seconds == seconds ? (time_t)seconds : (time_t)-1;
}

#define timegm qdnx_timegm
