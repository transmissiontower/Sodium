#ifndef SODIUM_TIME_H
#define SODIUM_TIME_H
#include "stdint.h"
#include "stddef.h"
typedef int64_t time_t;
typedef int64_t clock_t;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year;
    int tm_wday, tm_yday, tm_isdst;
};
struct timespec { time_t tv_sec; long tv_nsec; };
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCKS_PER_SEC 1000
time_t time(time_t *result);
clock_t clock(void);
int clock_gettime(int clock_id, struct timespec *result);
double difftime(time_t end, time_t start);
struct tm *gmtime(const time_t *timep);
struct tm *localtime(const time_t *timep);
struct tm *gmtime_r(const time_t *timep, struct tm *result);
struct tm *localtime_r(const time_t *timep, struct tm *result);
time_t mktime(struct tm *timeptr);
size_t strftime(char *buffer, size_t max, const char *format, const struct tm *timeptr);
#endif
