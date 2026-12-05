/* Kestrel C library: time.
 * The PC's clock chip only counts whole seconds and is slow to read, so the wall clock
 * is read once, then carried forward with the kernel's millisecond timer.
 * Kestrel treats the clock chip as UTC and has no time zones yet. */
#include <time.h>
#include <sys/time.h>
#include <stdint.h>

struct date { int year, month, day, hour, minute, second; };
void get_date(struct date *d);
unsigned uptime_ms(void);

static int64_t days_from_civil(int y, int m, int d)          /* days since 1970-01-01 */
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int64_t base_ms;          /* wall clock time at uptime 0 */
static int have_base;

static int64_t now_ms(void)
{
    if (!have_base) {
        struct date d;
        get_date(&d);
        int64_t secs = days_from_civil(d.year, d.month, d.day) * 86400 + d.hour * 3600 + d.minute * 60 + d.second;
        base_ms = secs * 1000 - (int64_t)uptime_ms();
        have_base = 1;
    }
    return base_ms + (int64_t)uptime_ms();
}

int clock_gettime(clockid_t id, struct timespec *ts)
{
    int64_t ms = id == CLOCK_MONOTONIC ? (int64_t)uptime_ms() : now_ms();
    ts->tv_sec = ms / 1000;
    ts->tv_nsec = (long)(ms % 1000) * 1000000;
    return 0;
}

int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    int64_t ms = now_ms();
    tv->tv_sec = ms / 1000;
    tv->tv_usec = (long)(ms % 1000) * 1000;
    return 0;
}

time_t time(time_t *t)
{
    time_t s = now_ms() / 1000;
    if (t) *t = s;
    return s;
}

clock_t clock(void) { return (clock_t)uptime_ms(); }

struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    int64_t s = *t, days = s / 86400, rem = s % 86400;
    if (rem < 0) { rem += 86400; days--; }
    out->tm_hour = (int)(rem / 3600);
    out->tm_min = (int)(rem / 60 % 60);
    out->tm_sec = (int)(rem % 60);
    out->tm_wday = (int)((days % 7 + 11) % 7);         /* 1970-01-01 was a Thursday */
    /* civil date from day number (Howard Hinnant's algorithm) */
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    int d = doy - (153 * mp + 2) / 5 + 1;
    int m = mp + (mp < 10 ? 3 : -9);
    int64_t y = yoe + era * 400 + (m <= 2);
    out->tm_year = (int)(y - 1900);
    out->tm_mon = m - 1;
    out->tm_mday = d;
    out->tm_yday = (int)(days - days_from_civil((int)y, 1, 1));
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = "UTC";
    return out;
}

struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
static struct tm shared_tm;
struct tm *gmtime(const time_t *t) { return gmtime_r(t, &shared_tm); }
struct tm *localtime(const time_t *t) { return gmtime_r(t, &shared_tm); }

time_t mktime(struct tm *tm)
{
    return days_from_civil(tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday) * 86400 +
           tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
}
