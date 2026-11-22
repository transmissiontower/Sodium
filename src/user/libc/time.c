#include "time.h"
#include "sys/time.h"
#include "user/libc/libapi.h"

static const char *const weekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

int gettimeofday(struct timeval *out, void *timezone) {
    (void)timezone;
    if (!out) return -1;
    time_t seconds = time(0);
    if (seconds == (time_t)-1) return -1;
    out->tv_sec = seconds;
    out->tv_usec = 0;
    return 0;
}

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

time_t time(time_t *result) {
    qk_time_t now;
    if (qk_get_time(&now) != 0) return (time_t)-1;
    int64_t days = days_from_civil(now.year, now.month, now.day);
    time_t value = days * 86400 + now.hour * 3600 + now.minute * 60 + now.second;
    if (result) *result = value;
    return value;
}

clock_t clock(void) {
    return (clock_t)qk_get_uptime() * CLOCKS_PER_SEC / 1000;
}

int clock_gettime(int clock_id, struct timespec *result) {
    if (!result) return -1;
    if (clock_id == CLOCK_MONOTONIC) {
        uint64_t us;
        if (qk_get_monotonic_us(&us) != 0) return -1;
        result->tv_sec = (time_t)(us / 1000000ULL);
        result->tv_nsec = (long)((us % 1000000ULL) * 1000ULL);
        return 0;
    }
    if (clock_id == CLOCK_REALTIME) {
        time_t seconds = time(0);
        if (seconds == (time_t)-1) return -1;
        result->tv_sec = seconds;
        result->tv_nsec = 0;
        return 0;
    }
    return -1;
}

double difftime(time_t end, time_t start) { return (double)(end - start); }

struct tm *gmtime_r(const time_t *timep, struct tm *out) {
    if (!timep || !out) return 0;
    int64_t days = *timep / 86400;
    int64_t rem = *timep % 86400;
    if (rem < 0) { rem += 86400; --days; }
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : (unsigned)-9);
    y += m <= 2;
    out->tm_year = (int)y - 1900;
    out->tm_mon = (int)m - 1;
    out->tm_mday = (int)d;
    out->tm_hour = (int)(rem / 3600);
    out->tm_min = (int)((rem / 60) % 60);
    out->tm_sec = (int)(rem % 60);
    out->tm_wday = (int)((days + 4) % 7);
    if (out->tm_wday < 0) out->tm_wday += 7;
    out->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    out->tm_isdst = 0;
    return out;
}

struct tm *localtime_r(const time_t *timep, struct tm *out) { return gmtime_r(timep, out); }
struct tm *gmtime(const time_t *timep) { static struct tm out; return gmtime_r(timep, &out); }
struct tm *localtime(const time_t *timep) { return gmtime(timep); }

time_t mktime(struct tm *value) {
    if (!value) return (time_t)-1;
    int64_t year = value->tm_year + 1900;
    int64_t month = value->tm_mon;
    year += month / 12;
    month %= 12;
    if (month < 0) { month += 12; --year; }
    time_t result = days_from_civil(year, (unsigned)month + 1, 1) * 86400 +
                    (value->tm_mday - 1) * 86400LL + value->tm_hour * 3600LL +
                    value->tm_min * 60LL + value->tm_sec;
    gmtime_r(&result, value);
    return result;
}

static size_t append_text(char *out, size_t pos, size_t max, const char *s) {
    while (*s) { if (pos + 1 < max) out[pos] = *s; ++pos; ++s; }
    return pos;
}
static size_t append_num(char *out, size_t pos, size_t max, int value, int width) {
    char digits[12]; int n = 0;
    if (value < 0) { if (pos + 1 < max) out[pos] = '-'; ++pos; value = -value; }
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < 10);
    while (n < width) digits[n++] = '0';
    while (n) { if (pos + 1 < max) out[pos] = digits[--n]; else --n; ++pos; }
    return pos;
}
size_t strftime(char *buffer, size_t max, const char *format, const struct tm *t) {
    if (!buffer || !max || !format || !t) return 0;
    size_t pos = 0;
    while (*format) {
        if (*format != '%') {
            if (pos + 1 < max) buffer[pos] = *format;
            ++pos; ++format; continue;
        }
        ++format;
        switch (*format++) {
        case '%': if (pos + 1 < max) buffer[pos] = '%'; ++pos; break;
        case 'Y': pos = append_num(buffer, pos, max, t->tm_year + 1900, 4); break;
        case 'y': pos = append_num(buffer, pos, max, (t->tm_year + 1900) % 100, 2); break;
        case 'm': pos = append_num(buffer, pos, max, t->tm_mon + 1, 2); break;
        case 'd': pos = append_num(buffer, pos, max, t->tm_mday, 2); break;
        case 'H': pos = append_num(buffer, pos, max, t->tm_hour, 2); break;
        case 'M': pos = append_num(buffer, pos, max, t->tm_min, 2); break;
        case 'S': pos = append_num(buffer, pos, max, t->tm_sec, 2); break;
        case 'a': if (t->tm_wday >= 0 && t->tm_wday < 7) pos = append_text(buffer, pos, max, weekdays[t->tm_wday]); break;
        case 'b': if (t->tm_mon >= 0 && t->tm_mon < 12) pos = append_text(buffer, pos, max, months[t->tm_mon]); break;
        case 'w': pos = append_num(buffer, pos, max, t->tm_wday, 1); break;
        case 'j': pos = append_num(buffer, pos, max, t->tm_yday + 1, 3); break;
        case 'F':
            pos = append_num(buffer, pos, max, t->tm_year + 1900, 4);
            if (pos + 1 < max) buffer[pos] = '-';
            ++pos;
            pos = append_num(buffer, pos, max, t->tm_mon + 1, 2);
            if (pos + 1 < max) buffer[pos] = '-';
            ++pos;
            pos = append_num(buffer, pos, max, t->tm_mday, 2);
            break;
        case 'T':
            pos = append_num(buffer, pos, max, t->tm_hour, 2);
            if (pos + 1 < max) buffer[pos] = ':';
            ++pos;
            pos = append_num(buffer, pos, max, t->tm_min, 2);
            if (pos + 1 < max) buffer[pos] = ':';
            ++pos;
            pos = append_num(buffer, pos, max, t->tm_sec, 2);
            break;
        case 'Z': pos = append_text(buffer, pos, max, "UTC"); break;
        default: --format; break;
        }
    }
    if (pos >= max) { buffer[max - 1] = 0; return 0; }
    buffer[pos] = 0;
    return pos;
}
