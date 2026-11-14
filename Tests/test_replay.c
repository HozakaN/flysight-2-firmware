// tests/test_replay.c
// The replay of a track folder: the parsers of TRACK.CSV and SENSOR.CSV, the search of a complete
// folder under /REPLAY, and the engine that plays the files at their pace, shifted to the current
// time, in a loop. The files here are short and made up for the tests; the lines follow the
// format the firmware writes (log.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../FlySight/time.c"
#include "../FlySight/replay_core.c"

// Simple test framework
#define TEST(name) \
    printf("Testing: %s\n", #name); \
    test_##name(); \
    printf("✓ %s passed\n\n", #name);

#define ASSERT_EQ(expected, actual) \
    if ((long long)(expected) != (long long)(actual)) { \
        printf("✗ FAIL line %d: Expected %lld, got %lld\n", __LINE__, (long long)(expected), (long long)(actual)); \
        exit(1); \
    }

#define ASSERT_STR(expected, actual) \
    if (strcmp((expected), (actual)) != 0) { \
        printf("✗ FAIL line %d: Expected \"%s\", got \"%s\"\n", __LINE__, (expected), (actual)); \
        exit(1); \
    }

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static int64_t utc_of(uint16_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s, int ms)
{
    return (int64_t) mk_gmtime(y, mo, d, h, mi, s) * 1000 + ms;
}

// Feeds a whole text to a line splitter; returns the lines, joined by '|'
static void split(const char *text, char *out, size_t out_len, int *too_long)
{
    FS_ReplayLine_t line;
    FS_ReplayLineResult_t r;

    FS_ReplayLine_Reset(&line);
    out[0] = '\0';
    *too_long = 0;
    for (; *text; ++text) {
        r = FS_ReplayLine_Push(&line, *text);
        if (r == FS_REPLAY_LINE_READY) { strncat(out, line.buf, out_len - strlen(out) - 1); strncat(out, "|", out_len - strlen(out) - 1); }
        if (r == FS_REPLAY_LINE_TOO_LONG) ++*too_long;
    }
    r = FS_ReplayLine_Finish(&line);
    if (r == FS_REPLAY_LINE_READY) { strncat(out, line.buf, out_len - strlen(out) - 1); strncat(out, "|", out_len - strlen(out) - 1); }
    if (r == FS_REPLAY_LINE_TOO_LONG) ++*too_long;
}

/* ------------------------------------------------------------------ */
/* A fake card for the engine                                         */
/* ------------------------------------------------------------------ */

#define MAX_VALUES 256

typedef struct {
    const char *text[FS_REPLAY_STREAM_COUNT];
    size_t pos[FS_REPLAY_STREAM_COUNT];
    int closed[FS_REPLAY_STREAM_COUNT];
    int rewinds[FS_REPLAY_STREAM_COUNT];
    size_t bytes_per_read;
    int reads_left;              // Reads allowed before the time of a run is spent; -1 for no limit
    int fail_reads;              // Every read fails
    FS_ReplaySensor_t sensors[MAX_VALUES];
    int sensor_count;
    FS_ReplayGnss_t gnss[MAX_VALUES];
    int gnss_count;
    int order[2 * MAX_VALUES];   // 's' or 'g', in the order produced
    int order_count;
} Card;

static int card_read(void *ctx, uint8_t s, char *buf, uint16_t len)
{
    Card *c = ctx;
    size_t left, n;

    if (c->closed[s]) { printf("✗ FAIL: read of closed stream %d\n", s); exit(1); }
    if (c->fail_reads) return -1;
    if (c->reads_left > 0) --c->reads_left;
    left = strlen(c->text[s]) - c->pos[s];
    n = left < len ? left : len;
    if (n > c->bytes_per_read) n = c->bytes_per_read;
    memcpy(buf, c->text[s] + c->pos[s], n);
    c->pos[s] += n;
    return (int) n;
}

static bool card_rewind(void *ctx, uint8_t s)
{
    Card *c = ctx;
    c->pos[s] = 0;
    ++c->rewinds[s];
    return true;
}

static void card_close(void *ctx, uint8_t s)
{
    ((Card *) ctx)->closed[s] = 1;
}

static void card_sensor(void *ctx, const FS_ReplaySensor_t *v)
{
    Card *c = ctx;
    if (c->sensor_count < MAX_VALUES) c->sensors[c->sensor_count++] = *v;
    c->order[c->order_count++] = 's';
}

static void card_gnss(void *ctx, const FS_ReplayGnss_t *v)
{
    Card *c = ctx;
    if (c->gnss_count < MAX_VALUES) c->gnss[c->gnss_count++] = *v;
    c->order[c->order_count++] = 'g';
}

static bool card_out_of_time(void *ctx)
{
    Card *c = ctx;
    return c->reads_left == 0;
}

static const FS_ReplayIo_t card_io = {
    card_read, card_rewind, card_close, card_sensor, card_gnss, card_out_of_time
};

static void card_init(Card *c, const char *sensor, const char *track)
{
    memset(c, 0, sizeof(*c));
    c->text[FS_REPLAY_STREAM_SENSOR] = sensor;
    c->text[FS_REPLAY_STREAM_TRACK] = track;
    c->text[FS_REPLAY_STREAM_LOOKAHEAD] = sensor;
    c->bytes_per_read = 7;   // Lines straddle the reads
    c->reads_left = -1;
}

#define ALL (FS_REPLAY_ENABLE_BARO | FS_REPLAY_ENABLE_HUM | FS_REPLAY_ENABLE_MAG | \
             FS_REPLAY_ENABLE_IMU | FS_REPLAY_ENABLE_TIME | FS_REPLAY_ENABLE_GNSS)

static const char SENSOR_HEADER[] =
    "$FLYS,1\r\n"
    "$VAR,FIRMWARE_VER,v2025.09.20.develop-9-g961e669\r\n"
    "$COL,BARO,time,pressure,temperature\r\n"
    "$UNIT,BARO,s,Pa,deg C\r\n"
    "$COL,TIME,time,tow,week\r\n"
    "$DATA\r\n";

static const char TRACK_HEADER[] =
    "$FLYS,1\r\n"
    "$VAR,FIRMWARE_VER,v2025.09.20.develop-9-g961e669\r\n"
    "$COL,GNSS,time,lat,lon,hMSL,velN,velE,velD,hAcc,vAcc,sAcc,numSV\r\n"
    "$UNIT,GNSS,,deg,deg,m,m/s,m/s,m/s,m,m,m/s,\r\n"
    "$DATA\r\n";

// The time pulse at sensor time 100.5 s is 2025-04-14T07:55:28Z: week 2362, tow 114928 s
static char sensor_text[2048];
static char track_text[2048];

static void build_files(void)
{
    snprintf(sensor_text, sizeof(sensor_text), "%s%s", SENSOR_HEADER,
        "$BARO,100.000000,98451.40,25.98\r\n"
        "$TIME,100.500000,114928.000,2362\r\n"
        "$BARO,100.600000,98461.25,25.99\r\n"
        "$IMU,101.000000,3.234,-5.737,-1.098,-0.11181,0.20751,0.91748,24.54\r\n"
        "$VBAT,101.000000,4.012\r\n"
        "$BARO,102.000000,98448.57,26.00\r\n");
    snprintf(track_text, sizeof(track_text), "%s%s", TRACK_HEADER,
        "$GNSS,2025-04-14T07:55:28.200Z,45.8988390,3.1046827,3681.085,-0.520,-0.648,61.670,4.505,5.719,1.083,16\r\n"
        "$GNSS,2025-04-14T07:55:29.200Z,45.8988000,3.1046000,3620.000,-0.500,-0.600,60.000,4.000,5.000,1.000,17\r\n");
}

static const int64_t START_TICKS = 5000000;   // The session has run 5 s when the replay starts

/* ------------------------------------------------------------------ */
/* Lines                                                              */
/* ------------------------------------------------------------------ */

void test_lines_end_with_cr_lf_or_lf()
{
    char out[256];
    int too_long;

    split("$FLYS,1\r\n$DATA\n\r\n\n$BARO,1,2,3\r\n", out, sizeof(out), &too_long);
    ASSERT_STR("$FLYS,1|$DATA|$BARO,1,2,3|", out);
    ASSERT_EQ(0, too_long);
}

void test_a_last_line_without_its_line_feed_is_kept()
{
    char out[256];
    int too_long;

    split("$A\r\n$BARO,1.0,2.0", out, sizeof(out), &too_long);
    ASSERT_STR("$A|$BARO,1.0,2.0|", out);
}

void test_a_line_too_long_is_dropped_whole()
{
    char text[600], out[256];
    int too_long;

    memset(text, 'x', 400);
    strcpy(text + 400, "\r\n$DATA\r\n");
    split(text, out, sizeof(out), &too_long);
    ASSERT_STR("$DATA|", out);
    ASSERT_EQ(1, too_long);

    // The longest line kept
    memset(text, 'y', FS_REPLAY_LINE_MAX - 1);
    strcpy(text + FS_REPLAY_LINE_MAX - 1, "\n");
    split(text, out, sizeof(out), &too_long);
    ASSERT_EQ(0, too_long);
    ASSERT_EQ(FS_REPLAY_LINE_MAX, strlen(out));   // The line and its '|'
}

/* ------------------------------------------------------------------ */
/* SENSOR.CSV                                                         */
/* ------------------------------------------------------------------ */

void test_the_lines_of_sensor_csv()
{
    FS_ReplaySensor_t v;

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$BARO,455.423,98451.40,25.98", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_BARO, v.type);
    ASSERT_EQ(455423000, v.time);
    ASSERT_EQ(9845140, v.u.baro.pressure);
    ASSERT_EQ(2598, v.u.baro.temperature);

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$HUM,1.000001,45.3,-2.5", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_HUM, v.type);
    ASSERT_EQ(1000001, v.time);
    ASSERT_EQ(453, v.u.hum.humidity);
    ASSERT_EQ(-25, v.u.hum.temperature);

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$MAG,455.430,0.352,-0.405,-0.663,21.8", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_MAG, v.type);
    ASSERT_EQ(352, v.u.mag.x);
    ASSERT_EQ(-405, v.u.mag.y);
    ASSERT_EQ(-663, v.u.mag.z);
    ASSERT_EQ(218, v.u.mag.temperature);

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD,
        FS_Replay_ParseSensorLine("$IMU,4598.857,3.234,-5.737,-1.098,-0.11181,0.20751,0.91748,24.54", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_IMU, v.type);
    ASSERT_EQ(4598857000LL, v.time);
    ASSERT_EQ(3234, v.u.imu.wx);
    ASSERT_EQ(-5737, v.u.imu.wy);
    ASSERT_EQ(-1098, v.u.imu.wz);
    ASSERT_EQ(-11181, v.u.imu.ax);
    ASSERT_EQ(20751, v.u.imu.ay);
    ASSERT_EQ(91748, v.u.imu.az);
    ASSERT_EQ(2454, v.u.imu.temperature);

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$TIME,499.443,246244.000,2386", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, v.type);
    ASSERT_EQ(499443000, v.time);
    ASSERT_EQ(utc_of(2025, 9, 30, 20, 24, 4, 0), v.u.time.utc);

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$VBAT,4707.123,4.012", &v));
    ASSERT_EQ(FS_REPLAY_SENSOR_VBAT, v.type);
    ASSERT_EQ(4012, v.u.vbat.voltage);
}

void test_numbers_are_scaled_and_rounded()
{
    FS_ReplaySensor_t v;

    // More decimals than the unit keeps: rounded on the first one dropped
    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$BARO,1.0000005,100.005,-1.234", &v));
    ASSERT_EQ(1000001, v.time);
    ASSERT_EQ(10001, v.u.baro.pressure);
    ASSERT_EQ(-123, v.u.baro.temperature);

    // Fewer decimals, or none
    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$BARO,2,98000,0.5", &v));
    ASSERT_EQ(2000000, v.time);
    ASSERT_EQ(9800000, v.u.baro.pressure);
    ASSERT_EQ(50, v.u.baro.temperature);
    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseSensorLine("$BARO,.5,98000.,0", &v));
    ASSERT_EQ(500000, v.time);
}

void test_the_header_and_unknown_kinds_are_skipped()
{
    FS_ReplaySensor_t v;

    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$FLYS,1", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$VAR,DEVICE_ID,004b0042484e501320353131", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$COL,BARO,time,pressure,temperature", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$UNIT,BARO,s,Pa,deg C", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$DATA", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$GYRO,1.0,2,3", &v));
    // A tag is the whole word
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseSensorLine("$BAROX,1.0,2,3", &v));
}

void test_malformed_sensor_lines()
{
    FS_ReplaySensor_t v;

    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("BARO,1.0,2,3", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,455.423,98451", &v));        // Truncated
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,455.423,98451.40,", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,455.423,98451.40,25.98,1", &v)); // A field too many
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,455.423,98x51.40,25.98", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,455.423,,25.98", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,-1.0,98451.40,25.98", &v));  // Before the timer
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,1.0,98451.40,25.98 ", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$MAG,1.0,40.000,0,0,0", &v));      // Out of int16
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$TIME,1.0,604800.000,2362", &v));  // Not a time of week
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$TIME,1.0,100.000,70000", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseSensorLine("$BARO,12345678901234567.0,1,1", &v));
}

/* ------------------------------------------------------------------ */
/* TRACK.CSV                                                          */
/* ------------------------------------------------------------------ */

void test_the_lines_of_track_csv()
{
    FS_ReplayGnss_t v;

    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200Z,45.8997302,3.1038790,426.974,0.319,0.154,-0.535,36.012,42.183,1.720,9", &v));
    ASSERT_EQ(utc_of(2025, 9, 30, 20, 24, 0, 200), v.utc);
    ASSERT_EQ(458997302, v.lat);
    ASSERT_EQ(31038790, v.lon);
    ASSERT_EQ(426974, v.hMSL);
    ASSERT_EQ(319, v.velN);
    ASSERT_EQ(154, v.velE);
    ASSERT_EQ(-535, v.velD);
    ASSERT_EQ(36012, v.hAcc);
    ASSERT_EQ(42183, v.vAcc);
    ASSERT_EQ(1720, v.sAcc);
    ASSERT_EQ(9, v.numSV);

    // Southern and western, below the sea, no fraction of a second
    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseGnssLine(
        "$GNSS,2099-12-31T23:59:59Z,-33.8688000,-151.2093000,-12.000,0,0,0,1,1,1,0", &v));
    ASSERT_EQ(utc_of(2099, 12, 31, 23, 59, 59, 0), v.utc);
    ASSERT_EQ(-338688000, v.lat);
    ASSERT_EQ(-1512093000, v.lon);
    ASSERT_EQ(-12000, v.hMSL);

    // A fraction of a second of more than three digits is rounded to the millisecond
    ASSERT_EQ(FS_REPLAY_PARSE_RECORD, FS_Replay_ParseGnssLine(
        "$GNSS,2025-01-01T00:00:00.9996Z,0,0,0,0,0,0,0,0,0,0", &v));
    ASSERT_EQ(utc_of(2025, 1, 1, 0, 0, 1, 0), v.utc);

    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseGnssLine("$COL,GNSS,time,lat,lon", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_SKIP, FS_Replay_ParseGnssLine("", &v));
}

void test_malformed_track_lines()
{
    FS_ReplayGnss_t v;

    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200Z,45.8997302,3.1038790,426.974,0.319,0.154,0.535,36.012,42.183,1.720", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine("$GNSS,2025-09-30T20:24:00.2", &v));   // Truncated
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-13-30T20:24:00.200Z,45,3,426,0,0,0,1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,1999-12-31T23:59:59.000Z,45,3,426,0,0,0,1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30 20:24:00.200Z,45,3,426,0,0,0,1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200,45,3,426,0,0,0,1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200Z,95.0,3,426,0,0,0,1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200Z,45,3,426,0,0,0,-1,1,1,9", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine(
        "$GNSS,2025-09-30T20:24:00.200Z,45,3,426,0,0,0,1,1,1,256", &v));
    ASSERT_EQ(FS_REPLAY_PARSE_MALFORMED, FS_Replay_ParseGnssLine("GNSS,2025-09-30T20:24:00.200Z", &v));
}

/* ------------------------------------------------------------------ */
/* Time                                                               */
/* ------------------------------------------------------------------ */

void test_week_and_time_of_week()
{
    uint16_t week;
    uint32_t tow;
    const int64_t utc = utc_of(2026, 11, 14, 10, 0, 0, 123);

    FS_Replay_WeekTowFromUtc(utc, &week, &tow);
    ASSERT_EQ(utc, FS_Replay_UtcFromWeekTow(week, tow));

    // Saturday 2026-11-14 is in the week that started on Sunday 2026-11-08
    ASSERT_EQ(utc_of(2026, 11, 8, 0, 0, 0, 0), FS_Replay_UtcFromWeekTow(week, 0));
    ASSERT_EQ(6 * 86400000LL + 10 * 3600000LL + 123, tow);

    // 1980-01-06 is week 0
    ASSERT_EQ(utc_of(2000, 1, 1, 0, 0, 0, 0), FS_Replay_UtcFromWeekTow(1042, 518400000));
}

void test_the_time_of_week_of_a_fix_is_gps_time()
{
    // 18 s ahead of UTC
    ASSERT_EQ(6 * 86400000LL + 10 * 3600000LL + 18000 + 123,
        FS_Replay_GpsTimeOfWeek(utc_of(2026, 11, 14, 10, 0, 0, 123)));

    // Across the end of the week: Saturday 23:59:50 UTC is already the next GPS week
    ASSERT_EQ(8000, FS_Replay_GpsTimeOfWeek(utc_of(2026, 11, 14, 23, 59, 50, 0)));
}

/* ------------------------------------------------------------------ */
/* The folder                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *files[16];     // Track files, starting with "$FLYS"
    const char *folders[16];   // "parent|name", in the order of the directory
} FakeCard;

static bool fake_is_track_file(void *ctx, const char *path)
{
    FakeCard *c = ctx;
    int i;
    for (i = 0; c->files[i]; ++i) {
        if (strcmp(c->files[i], path) == 0) return true;
    }
    return false;
}

static bool fake_folder_at(void *ctx, const char *dir, uint16_t index, char *name, size_t name_len)
{
    FakeCard *c = ctx;
    size_t n = strlen(dir);
    int i;
    for (i = 0; c->folders[i]; ++i) {
        if ((strncmp(c->folders[i], dir, n) == 0) && (c->folders[i][n] == '|')) {
            if (index-- == 0) {
                snprintf(name, name_len, "%s", c->folders[i] + n + 1);
                return true;
            }
        }
    }
    return false;
}

static const FS_ReplayFs_t fake_fs = { fake_is_track_file, fake_folder_at };

void test_a_folder_directly_under_replay()
{
    FakeCard c = { { "/REPLAY/TRACK.CSV", "/REPLAY/SENSOR.CSV", NULL }, { NULL } };
    char folder[FS_REPLAY_PATH_MAX];

    ASSERT_EQ(1, FS_Replay_FindFolder(&fake_fs, &c, folder, sizeof(folder)));
    ASSERT_STR("/REPLAY", folder);
}

void test_the_first_complete_folder_is_taken()
{
    FakeCard c = {
        {
            "/REPLAY/25-04-14/07-38-32/TRACK.CSV",                     // No SENSOR.CSV
            "/REPLAY/25-04-14/07-55-24/TRACK.CSV", "/REPLAY/25-04-14/07-55-24/SENSOR.CSV",
            "/REPLAY/25-04-14/08-26-31/TRACK.CSV", "/REPLAY/25-04-14/08-26-31/SENSOR.CSV",
            "/REPLAY/JUMP/TRACK.CSV", "/REPLAY/JUMP/SENSOR.CSV",
            NULL
        },
        {
            "/REPLAY|EMPTY", "/REPLAY|25-04-14", "/REPLAY|JUMP",
            "/REPLAY/25-04-14|07-38-32", "/REPLAY/25-04-14|07-55-24", "/REPLAY/25-04-14|08-26-31",
            NULL
        }
    };
    char folder[FS_REPLAY_PATH_MAX];

    ASSERT_EQ(1, FS_Replay_FindFolder(&fake_fs, &c, folder, sizeof(folder)));
    ASSERT_STR("/REPLAY/25-04-14/07-55-24", folder);
}

void test_no_complete_folder()
{
    FakeCard none = { { NULL }, { NULL } };
    FakeCard track_only = { { "/REPLAY/A/TRACK.CSV", NULL }, { "/REPLAY|A", NULL } };
    FakeCard too_deep = { { "/REPLAY/A/B/C/TRACK.CSV", "/REPLAY/A/B/C/SENSOR.CSV", NULL },
                          { "/REPLAY|A", "/REPLAY/A|B", "/REPLAY/A/B|C", NULL } };
    char folder[FS_REPLAY_PATH_MAX];

    ASSERT_EQ(0, FS_Replay_FindFolder(&fake_fs, &none, folder, sizeof(folder)));
    ASSERT_EQ(0, FS_Replay_FindFolder(&fake_fs, &track_only, folder, sizeof(folder)));
    ASSERT_EQ(0, FS_Replay_FindFolder(&fake_fs, &too_deep, folder, sizeof(folder)));
}

/* ------------------------------------------------------------------ */
/* The engine                                                         */
/* ------------------------------------------------------------------ */

static FS_ReplayEngine_t engine;

void test_nothing_before_the_start()
{
    Card c;

    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    ASSERT_EQ(FS_REPLAY_RUN_WAITING, FS_ReplayEngine_Run(&engine, 1000000000));
    ASSERT_EQ(0, c.sensor_count + c.gnss_count);
}

void test_the_files_are_played_at_their_pace_from_now()
{
    Card c;
    // Half a second into a second, as the files are when their first value is played
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 500);
    uint16_t week;
    uint32_t tow;

    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The first value of the replay is produced at once, at the sensor time of the start
    ASSERT_EQ(FS_REPLAY_RUN_PLAYING, FS_ReplayEngine_Run(&engine, START_TICKS));
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_BARO, c.sensors[0].type);
    ASSERT_EQ(START_TICKS, c.sensors[0].time);
    ASSERT_EQ(9845140, c.sensors[0].u.baro.pressure);
    ASSERT_EQ(0, c.gnss_count);

    // Nothing more until the next value is due, 0.5 s later
    FS_ReplayEngine_Run(&engine, START_TICKS + 499999);
    ASSERT_EQ(1, c.sensor_count);

    // The time pulse, dated now + 0.5 s
    FS_ReplayEngine_Run(&engine, START_TICKS + 500000);
    ASSERT_EQ(2, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, c.sensors[1].type);
    ASSERT_EQ(START_TICKS + 500000, c.sensors[1].time);
    ASSERT_EQ(now + 500, c.sensors[1].u.time.utc);
    FS_Replay_WeekTowFromUtc(c.sensors[1].u.time.utc, &week, &tow);
    ASSERT_EQ(6 * 86400000LL + 10 * 3600000LL + 1000, tow);   // On a whole second

    // The fix of 07:55:28.200 is 0.7 s after the first value
    FS_ReplayEngine_Run(&engine, START_TICKS + 699999);
    ASSERT_EQ(0, c.gnss_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 700000);
    ASSERT_EQ(3, c.sensor_count);
    ASSERT_EQ(1, c.gnss_count);
    ASSERT_EQ(now + 700, c.gnss[0].utc);
    ASSERT_EQ(458988390, c.gnss[0].lat);
    ASSERT_EQ(3681085, c.gnss[0].hMSL);
    ASSERT_EQ(61670, c.gnss[0].velD);
    ASSERT_EQ(16, c.gnss[0].numSV);

    // The IMU at 1.0 s; the battery of the files is not played
    FS_ReplayEngine_Run(&engine, START_TICKS + 1000000);
    ASSERT_EQ(4, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_IMU, c.sensors[3].type);
    ASSERT_EQ(START_TICKS + 1000000, c.sensors[3].time);

    // The second fix, 1 s after the first
    FS_ReplayEngine_Run(&engine, START_TICKS + 1700000);
    ASSERT_EQ(2, c.gnss_count);
    ASSERT_EQ(now + 1700, c.gnss[1].utc);

    FS_ReplayEngine_Run(&engine, START_TICKS + 2000000);
    ASSERT_EQ(5, c.sensor_count);
    ASSERT_EQ(0, engine.malformed);
    // The files are over: the second pass has started, its first value due 1 ms later
    ASSERT_EQ(2, engine.passes);
    ASSERT_EQ(5, c.sensor_count);
}

void test_the_replay_loops_forward_in_time()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 500);
    int i, pass;
    int64_t last_time = -1, last_utc = -1;

    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The last value of a pass is at 2.000 s: the next pass starts on the next whole second
    // at least 1 ms later, 3 s after the start of the pass
    for (i = 0; i <= 70; ++i) {
        FS_ReplayEngine_Run(&engine, START_TICKS + i * 100000);
    }
    ASSERT_EQ(3, engine.passes);
    ASSERT_EQ(2, c.rewinds[FS_REPLAY_STREAM_SENSOR]);
    ASSERT_EQ(2, c.rewinds[FS_REPLAY_STREAM_TRACK]);
    ASSERT_EQ(0, c.rewinds[FS_REPLAY_STREAM_LOOKAHEAD]);
    ASSERT_EQ(1, c.closed[FS_REPLAY_STREAM_LOOKAHEAD]);

    // 5 sensor values and 2 fixes per pass; by 7.0 s the third pass (from 6.0 s) has played its
    // values of 6.0, 6.5, 6.6 and 7.0 s and its fix of 6.7 s
    ASSERT_EQ(2 * 5 + 4, c.sensor_count);
    ASSERT_EQ(2 * 2 + 1, c.gnss_count);

    // The second pass starts 3 s after the first one, and keeps its spacing
    ASSERT_EQ(START_TICKS + 3000000, c.sensors[5].time);
    ASSERT_EQ(START_TICKS + 3500000, c.sensors[6].time);
    ASSERT_EQ(now + 3000 + 500, c.sensors[6].u.time.utc);
    ASSERT_EQ(now + 3000 + 700, c.gnss[2].utc);
    ASSERT_EQ(now + 3000 + 1700, c.gnss[3].utc);
    ASSERT_EQ(now + 6000 + 700, c.gnss[4].utc);

    // Time never goes back, across the passes
    for (i = 0; i < c.sensor_count; ++i) {
        if (c.sensors[i].time <= last_time) { printf("✗ FAIL: sensor time back at %d\n", i); exit(1); }
        last_time = c.sensors[i].time;
    }
    for (i = 0; i < c.gnss_count; ++i) {
        if (c.gnss[i].utc <= last_utc) { printf("✗ FAIL: fix back at %d\n", i); exit(1); }
        last_utc = c.gnss[i].utc;
    }
    // A fix and the time pulses agree in every pass, and the pulses stay on whole seconds
    for (pass = 0; pass < 3; ++pass) {
        ASSERT_EQ(c.sensors[5 * pass + 1].u.time.utc + 200, c.gnss[2 * pass].utc);
        ASSERT_EQ(0, c.sensors[5 * pass + 1].u.time.utc % 1000);
    }
}

void test_the_dates_move_by_whole_seconds()
{
    Card c;
    // The files are half a second into a second at their first value, the session 0.3 s
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 300);

    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The replay starts 0.2 s later, at 10:00:00.500, the same fraction of a second as the files
    FS_ReplayEngine_Run(&engine, START_TICKS);
    ASSERT_EQ(0, c.sensor_count);
    ASSERT_EQ(START_TICKS + 200000, engine.start_ticks);
    ASSERT_EQ(utc_of(2026, 11, 14, 10, 0, 0, 500), engine.start_utc);
    FS_ReplayEngine_Run(&engine, START_TICKS + 199999);
    ASSERT_EQ(0, c.sensor_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 200000);
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(START_TICKS + 200000, c.sensors[0].time);

    // The pulse comes 0.5 s later, dated exactly on the whole second, and the fix 0.2 s after it
    FS_ReplayEngine_Run(&engine, START_TICKS + 900000);
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, c.sensors[1].type);
    ASSERT_EQ(START_TICKS + 700000, c.sensors[1].time);
    ASSERT_EQ(utc_of(2026, 11, 14, 10, 0, 1, 0), c.sensors[1].u.time.utc);
    ASSERT_EQ(utc_of(2026, 11, 14, 10, 0, 1, 200), c.gnss[0].utc);
}

void test_a_track_without_time_pulse_starts_with_the_first_value()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 0);
    static char sensor[1024];

    snprintf(sensor, sizeof(sensor), "%s%s", SENSOR_HEADER,
        "$BARO,100.000000,98451.40,25.98\r\n"
        "$BARO,101.000000,98451.40,25.98\r\n");
    build_files();
    card_init(&c, sensor, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The first fix is at .200 of its second: the replay starts at the next .200, dated so
    FS_ReplayEngine_Run(&engine, START_TICKS);
    ASSERT_EQ(FS_REPLAY_ANCHOR_NONE, engine.anchor);
    ASSERT_EQ(0, c.sensor_count + c.gnss_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 200000);
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(1, c.gnss_count);
    ASSERT_EQ(START_TICKS + 200000, c.sensors[0].time);
    ASSERT_EQ(now + 200, c.gnss[0].utc);
    FS_ReplayEngine_Run(&engine, START_TICKS + 1200000);
    ASSERT_EQ(2, c.gnss_count);
    ASSERT_EQ(now + 1200, c.gnss[1].utc);
}

void test_a_late_time_pulse_still_places_the_track()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 500);
    static char sensor[1024];

    // The first fix (07:55:28.200) comes before the first time pulse of the file (07:55:30 at 102.5 s)
    snprintf(sensor, sizeof(sensor), "%s%s", SENSOR_HEADER,
        "$BARO,100.000000,98451.40,25.98\r\n"
        "$BARO,101.000000,98451.40,25.98\r\n"
        "$TIME,102.500000,114930.000,2362\r\n");
    build_files();
    card_init(&c, sensor, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    FS_ReplayEngine_Run(&engine, START_TICKS);
    ASSERT_EQ(FS_REPLAY_ANCHOR_KNOWN, engine.anchor);
    ASSERT_EQ(0, c.gnss_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 700000);
    ASSERT_EQ(1, c.gnss_count);
    ASSERT_EQ(now + 700, c.gnss[0].utc);
}

void test_the_read_ahead_waits_for_the_time_of_the_run()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 500);
    int runs = 0;
    int64_t placed;

    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // No time at all: nothing read, nothing produced, and nothing lost
    c.reads_left = 0;
    ASSERT_EQ(FS_REPLAY_RUN_PLAYING, FS_ReplayEngine_Run(&engine, START_TICKS));
    ASSERT_EQ(0, c.sensor_count + c.gnss_count);
    ASSERT_EQ(0, engine.placed);

    // A few reads per run, a run every 10 ms: the replay starts once its first values are read and
    // placed, on the next instant at the fraction of a second of the files (.500)
    while (!engine.placed) {
        c.reads_left = 3;
        FS_ReplayEngine_Run(&engine, START_TICKS + ++runs * 10000);
    }
    placed = START_TICKS + runs * 10000;
    ASSERT_EQ(0, c.sensor_count);
    ASSERT_EQ(500, engine.start_utc % 1000);
    ASSERT_EQ(1, engine.start_utc >= now + runs * 10);
    ASSERT_EQ(1, engine.start_utc < now + runs * 10 + 1000);
    ASSERT_EQ(placed + (engine.start_utc - now - runs * 10) * 1000, (int64_t) engine.start_ticks);
    placed = engine.start_ticks;
    c.reads_left = -1;
    FS_ReplayEngine_Run(&engine, placed);
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(placed, c.sensors[0].time);

    // Then the values keep their own spacing, however late a run reads them
    while (c.gnss_count == 0) {
        c.reads_left = 3;
        FS_ReplayEngine_Run(&engine, placed + 700000);
    }
    ASSERT_EQ(3, c.sensor_count);
    ASSERT_EQ(placed + 600000, c.sensors[2].time);
}

void test_malformed_and_truncated_lines_are_dropped()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 0);
    static char sensor[1024], track[1024];

    snprintf(sensor, sizeof(sensor), "%s%s", SENSOR_HEADER,
        "$BARO,100.000000,98451.40,25.98\r\n"
        "garbage\r\n"
        "$BARO,100.500000,98x51.40,25.98\r\n"
        "$BARO,101.000000,98451.40,25.98\r\n"
        "$BARO,102.000000,984");                       // Cut in the middle of a line
    snprintf(track, sizeof(track), "%s%s", TRACK_HEADER,
        "$GNSS,2025-04-14T07:55:28.200Z,45.8988390,3.1046827,3681.085,-0.520,-0.648,61.670,4.505,5.719,1.083,16\r\n"
        "$GNSS,2025-04-14T07:55:28.400Z,45.8988390,3.1046827,3681.085,-0.520,-0.648,61.670,4.505,5.719,1.083,16"); // No line feed
    card_init(&c, sensor, track);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL & ~FS_REPLAY_ENABLE_TIME);
    // Without the time pulses, the track is placed by its first fix
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The replay starts at the next .200 (the first fix's fraction of a second); the last value of
    // the pass is 1.0 s later, and the next pass would start 2.0 s after the start
    FS_ReplayEngine_Run(&engine, START_TICKS);
    FS_ReplayEngine_Run(&engine, START_TICKS + 1200000);
    ASSERT_EQ(2, c.sensor_count);
    ASSERT_EQ(START_TICKS + 1200000, c.sensors[1].time);
    ASSERT_EQ(2, c.gnss_count);                        // A last line without its line feed is played
    ASSERT_EQ(now + 400, c.gnss[1].utc);
    ASSERT_EQ(3, engine.malformed);
}

void test_files_without_values_produce_nothing()
{
    Card c;

    card_init(&c, SENSOR_HEADER, TRACK_HEADER);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, 0);
    ASSERT_EQ(FS_REPLAY_RUN_ENDED, FS_ReplayEngine_Run(&engine, START_TICKS + 10000000));
    ASSERT_EQ(FS_REPLAY_RUN_ENDED, FS_ReplayEngine_Run(&engine, START_TICKS + 20000000));
    ASSERT_EQ(0, c.sensor_count + c.gnss_count);

    // A card that cannot be read: the same
    build_files();
    card_init(&c, sensor_text, track_text);
    c.fail_reads = 1;
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, 0);
    ASSERT_EQ(FS_REPLAY_RUN_ENDED, FS_ReplayEngine_Run(&engine, START_TICKS));
}

void test_only_what_the_configuration_enables_is_played()
{
    Card c;
    int i;

    // No GNSS: neither the track nor the time pulses, and TRACK.CSV is not read
    build_files();
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, FS_REPLAY_ENABLE_BARO);
    ASSERT_EQ(1, c.closed[FS_REPLAY_STREAM_TRACK]);
    ASSERT_EQ(1, c.closed[FS_REPLAY_STREAM_LOOKAHEAD]);
    FS_ReplayEngine_Start(&engine, START_TICKS, 0);
    FS_ReplayEngine_Run(&engine, START_TICKS);
    FS_ReplayEngine_Run(&engine, START_TICKS + 1999999);
    ASSERT_EQ(2, c.sensor_count);
    for (i = 0; i < c.sensor_count; ++i) ASSERT_EQ(FS_REPLAY_SENSOR_BARO, c.sensors[i].type);
    ASSERT_EQ(0, c.gnss_count);

    // GNSS only: the time pulses come with it, the sensors do not, and t0 is the first pulse
    card_init(&c, sensor_text, track_text);
    FS_ReplayEngine_Init(&engine, &card_io, &c, FS_REPLAY_ENABLE_GNSS | FS_REPLAY_ENABLE_TIME);
    FS_ReplayEngine_Start(&engine, START_TICKS, utc_of(2026, 11, 14, 10, 0, 0, 0));
    FS_ReplayEngine_Run(&engine, START_TICKS);
    FS_ReplayEngine_Run(&engine, START_TICKS + 200000);
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, c.sensors[0].type);
    ASSERT_EQ(START_TICKS, c.sensors[0].time);
    ASSERT_EQ(1, c.gnss_count);
    ASSERT_EQ(utc_of(2026, 11, 14, 10, 0, 0, 200), c.gnss[0].utc);
}

// Rows of a real jump (FlySight 2, firmware v2023.09.22.1, 2024-10-11): a folder cut by hand, its
// track from the fix of 12:22:49.000 and its sensors from the time pulse of 12:23:07. The $TIME
// lines carry UTC (TIM-TP on the UTC grid): 476587 s is Friday 12:23:07 UTC.
static const char REAL_SENSOR[] =
    "$FLYS,1\r\n"
    "$VAR,FIRMWARE_VER,v2023.09.22.1\r\n"
    "$DATA\r\n"
    "$TIME,90442.792,476587.000,2335\r\n"
    "$HUM,90442.800,30.0,22.2\r\n"
    "$BARO,90442.813,68342.35,22.05\r\n"
    "$IMU,90442.829,-4.577,-9.155,-7.934,-0.17529,0.81640,0.60742,22.31\r\n"
    "$MAG,90442.870,0.195,-1.234,-1.069,19.0\r\n"
    "$VBAT,90443.327,4.116\r\n"
    "$TIME,90443.792,476588.000,2335\r\n";
static const char REAL_TRACK[] =
    "$FLYS,1\r\n"
    "$VAR,FIRMWARE_VER,v2023.09.22.1\r\n"
    "$COL,GNSS,time,lat,lon,hMSL,velN,velE,velD,hAcc,vAcc,sAcc,numSV\r\n"
    "$DATA\r\n"
    "$GNSS,2024-10-11T12:22:49.000Z,34.7514126,-76.6096763,3351.155,13.05,-56.00,-0.21,3.591,4.711,1.09,21\r\n"
    "$GNSS,2024-10-11T12:22:49.200Z,34.7514358,-76.6097985,3351.138,12.78,-55.77,-0.08,3.597,4.711,1.08,21\r\n"
    "$GNSS,2024-10-11T12:23:07.000Z,34.7545019,-76.6203706,3344.377,25.05,-51.88,0.02,3.628,4.925,0.96,21\r\n"
    "$GNSS,2024-10-11T12:23:08.000Z,34.7547314,-76.6209415,3343.581,25.72,-52.82,0.73,3.653,5.005,1.12,20\r\n";

void test_a_real_jump_cut_before_its_sensors()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 0);
    int i;

    card_init(&c, REAL_SENSOR, REAL_TRACK);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);

    // The first fix of the track is played first, at once, dated now
    FS_ReplayEngine_Run(&engine, START_TICKS);
    ASSERT_EQ(1, c.gnss_count);
    ASSERT_EQ(0, c.sensor_count);
    ASSERT_EQ(now, c.gnss[0].utc);
    ASSERT_EQ(347514126, c.gnss[0].lat);
    ASSERT_EQ(13050, c.gnss[0].velN);   // Two decimals in this firmware's TRACK.CSV

    // Then at its pace: the next fix 0.2 s later, nothing in between
    FS_ReplayEngine_Run(&engine, START_TICKS + 199999);
    ASSERT_EQ(1, c.gnss_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 200000);
    ASSERT_EQ(2, c.gnss_count);
    ASSERT_EQ(now + 200, c.gnss[1].utc);

    // The fix of 12:23:07.000 is played with the time pulse of 12:23:07, 18 s after the first
    // fix, at the same sensor time, and dated the same second
    FS_ReplayEngine_Run(&engine, START_TICKS + 17999999);
    ASSERT_EQ(2, c.gnss_count);
    ASSERT_EQ(0, c.sensor_count);
    FS_ReplayEngine_Run(&engine, START_TICKS + 18000000);
    ASSERT_EQ(3, c.gnss_count);
    ASSERT_EQ(1, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, c.sensors[0].type);
    ASSERT_EQ(START_TICKS + 18000000, c.sensors[0].time);
    ASSERT_EQ(now + 18000, c.sensors[0].u.time.utc);
    ASSERT_EQ(now + 18000, c.gnss[2].utc);
    ASSERT_EQ(347545019, c.gnss[2].lat);

    // The sensors measured with it follow at their own times; the battery is not replayed
    FS_ReplayEngine_Run(&engine, START_TICKS + 19000000);
    ASSERT_EQ(6, c.sensor_count);
    ASSERT_EQ(FS_REPLAY_SENSOR_HUM, c.sensors[1].type);
    ASSERT_EQ(START_TICKS + 18008000, c.sensors[1].time);
    ASSERT_EQ(FS_REPLAY_SENSOR_BARO, c.sensors[2].type);
    ASSERT_EQ(START_TICKS + 18021000, c.sensors[2].time);
    ASSERT_EQ(6834235, c.sensors[2].u.baro.pressure);
    ASSERT_EQ(FS_REPLAY_SENSOR_TIME, c.sensors[5].type);
    ASSERT_EQ(START_TICKS + 19000000, c.sensors[5].time);
    ASSERT_EQ(now + 19000, c.sensors[5].u.time.utc);
    ASSERT_EQ(4, c.gnss_count);
    ASSERT_EQ(now + 19000, c.gnss[3].utc);   // 12:23:08.000 with the pulse of 12:23:08
    for (i = 0; i < c.sensor_count; ++i) ASSERT_EQ(1, c.sensors[i].type != FS_REPLAY_SENSOR_VBAT);
    ASSERT_EQ(0, engine.malformed);
}

// Rows of another real jump (firmware v2023.09.22.1, 2024-10-11): its first $TIME line is stamped
// 0.95 s early (the next one follows 1.946 s later), as in about a third of the real files
static const char STRAY_SENSOR[] =
    "$FLYS,1\r\n"
    "$DATA\r\n"
    "$IMU,104147.690,1.159,-2.685,1.464,0.07421,0.12255,0.92285,37.59\r\n"
    "$TIME,104159.822,497783.000,2335\r\n"
    "$TIME,104161.768,497784.000,2335\r\n"
    "$TIME,104162.768,497785.000,2335\r\n";
static const char STRAY_TRACK[] =
    "$FLYS,1\r\n"
    "$DATA\r\n"
    "$GNSS,2024-10-11T18:16:23.000Z,34.7333747,-76.6555429,10.925,-0.02,-0.06,0.02,8.516,12.626,0.47,20\r\n"
    "$GNSS,2024-10-11T18:16:24.000Z,34.7333751,-76.6555435,9.178,0.91,0.11,-0.44,6.673,9.910,0.76,22\r\n"
    "$GNSS,2024-10-11T18:16:25.000Z,34.7333750,-76.6555320,7.682,-0.15,0.56,0.52,5.597,8.363,0.65,24\r\n";

void test_a_stray_first_time_pulse_does_not_move_the_track()
{
    Card c;
    const int64_t now = utc_of(2026, 11, 14, 10, 0, 0, 0);
    int64_t t;

    card_init(&c, STRAY_SENSOR, STRAY_TRACK);
    FS_ReplayEngine_Init(&engine, &card_io, &c, ALL);
    FS_ReplayEngine_Start(&engine, START_TICKS, now);
    for (t = START_TICKS; t <= START_TICKS + 16500000; t += 1000) FS_ReplayEngine_Run(&engine, t);
    t = (int64_t) engine.start_ticks;   // The next instant at the fraction of a second of the files

    // The fixes are tied by the two pulses that agree (18:16:24 and 18:16:25): each is played at
    // the sensor time of the pulse of its second, not 0.95 s after it
    ASSERT_EQ(3, c.gnss_count);
    ASSERT_EQ(4, c.sensor_count);
    ASSERT_EQ(t + 14078000, c.sensors[2].time);   // The pulse of 18:16:24
    ASSERT_EQ(c.sensors[2].u.time.utc, c.gnss[1].utc);
    ASSERT_EQ(t + 15078000, c.sensors[3].time);   // The pulse of 18:16:25
    ASSERT_EQ(c.sensors[3].u.time.utc, c.gnss[2].utc);
    // The stray pulse is played as the file has it
    ASSERT_EQ(t + 12132000, c.sensors[1].time);
    // The fix of 18:16:23 is played 1 s before the one of 18:16:24
    ASSERT_EQ(c.gnss[1].utc - 1000, c.gnss[0].utc);
}

int main()
{
    TEST(lines_end_with_cr_lf_or_lf);
    TEST(a_last_line_without_its_line_feed_is_kept);
    TEST(a_line_too_long_is_dropped_whole);
    TEST(the_lines_of_sensor_csv);
    TEST(numbers_are_scaled_and_rounded);
    TEST(the_header_and_unknown_kinds_are_skipped);
    TEST(malformed_sensor_lines);
    TEST(the_lines_of_track_csv);
    TEST(malformed_track_lines);
    TEST(week_and_time_of_week);
    TEST(the_time_of_week_of_a_fix_is_gps_time);
    TEST(a_folder_directly_under_replay);
    TEST(the_first_complete_folder_is_taken);
    TEST(no_complete_folder);
    TEST(nothing_before_the_start);
    TEST(the_files_are_played_at_their_pace_from_now);
    TEST(the_replay_loops_forward_in_time);
    TEST(the_dates_move_by_whole_seconds);
    TEST(a_track_without_time_pulse_starts_with_the_first_value);
    TEST(a_late_time_pulse_still_places_the_track);
    TEST(the_read_ahead_waits_for_the_time_of_the_run);
    TEST(malformed_and_truncated_lines_are_dropped);
    TEST(files_without_values_produce_nothing);
    TEST(only_what_the_configuration_enables_is_played);
    TEST(a_real_jump_cut_before_its_sensors);
    TEST(a_stray_first_time_pulse_does_not_move_the_track);

    printf("All tests passed! ✓\n");
    return 0;
}
