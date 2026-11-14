/***************************************************************************
**                                                                        **
**  FlySight 2 firmware                                                   **
**  Copyright 2026 Bionic Avionics Inc.                                   **
**                                                                        **
**  This program is free software: you can redistribute it and/or modify  **
**  it under the terms of the GNU General Public License as published by  **
**  the Free Software Foundation, either version 3 of the License, or     **
**  (at your option) any later version.                                   **
**                                                                        **
**  This program is distributed in the hope that it will be useful,       **
**  but WITHOUT ANY WARRANTY; without even the implied warranty of        **
**  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         **
**  GNU General Public License for more details.                          **
**                                                                        **
**  You should have received a copy of the GNU General Public License     **
**  along with this program.  If not, see <http://www.gnu.org/licenses/>. **
**                                                                        **
****************************************************************************
**  Contact: Bionic Avionics Inc.                                         **
**  Website: http://flysight.ca/                                          **
****************************************************************************/

#ifndef REPLAY_CORE_H_
#define REPLAY_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The replay of a track folder (Docs/ble.md, "Replay"): the parsers of the lines of TRACK.CSV and
 * SENSOR.CSV, the search of a complete folder under /REPLAY, and the engine that plays the files
 * at the pace of their own timestamps, shifted to the current time, in a loop.
 *
 * This module has no dependency on the HAL nor on FatFs, so that it is built and tested on the
 * host: replay.c gives it the files and the clock, and takes the values it produces.
 *
 * Times:
 * - sensor time: microseconds of the sensor timer (FS_SensorTime_GetTicks), as in the "time"
 *   column of SENSOR.CSV;
 * - UTC: milliseconds since 2000-01-01T00:00:00Z, the epoch of mk_gmtime() (time.c);
 * - week and time of week: counted in UTC from 1980-01-06. That is what the $TIME lines of
 *   SENSOR.CSV carry: they are the UBX-TIM-TP messages of the receiver (gnss.c), which CFG-TP5
 *   aligns on the UTC grid, and the receiver gives them with its timeBase flag set to UTC (seen in
 *   the RAW.UBX of real jumps: the pulse of 12:08:10 UTC has towMS 475690000, while the NAV-PVT of
 *   12:08:09 UTC has iTOW 475707000). rtc_util.c reads them as UTC too.
 */

// GPS time minus UTC since 2017-01-01. Used in one place, FS_Replay_GpsTimeOfWeek: the files carry
// UTC only (TRACK.CSV its dates, SENSOR.CSV its UTC time pulses), and the iTOW a receiver gives
// with a solution, sent over BLE, is in GPS time.
#define FS_REPLAY_GPS_LEAP_SECONDS 18

#define FS_REPLAY_LINE_MAX   160        // Longest line kept, terminator included
#define FS_REPLAY_CHUNK_LEN  64         // Bytes read from a file at a time
#define FS_REPLAY_PATH_MAX   48         // "/REPLAY/xxxxxxxx.xxx/xxxxxxxx.xxx/SENSOR.CSV" and its terminator
#define FS_REPLAY_DIR_SCAN_MAX 64       // Entries of a folder looked at when searching
#define FS_REPLAY_PULSE_AGREE_US 50000  // Two $TIME lines agree when their spacing in sensor time and in UTC differ by this at most

/* ------------------------------------------------------------------ */
/* Lines                                                              */
/* ------------------------------------------------------------------ */

typedef struct
{
	char     buf[FS_REPLAY_LINE_MAX];
	uint16_t len;
	bool     overflow;   // The line in progress is longer than FS_REPLAY_LINE_MAX - 1
} FS_ReplayLine_t;

typedef enum
{
	FS_REPLAY_LINE_NONE = 0,  // No line yet
	FS_REPLAY_LINE_READY,     // A line is in buf, without its CR and LF, terminated
	FS_REPLAY_LINE_TOO_LONG   // A line ended that did not fit: it is dropped
} FS_ReplayLineResult_t;

void FS_ReplayLine_Reset(FS_ReplayLine_t *line);
FS_ReplayLineResult_t FS_ReplayLine_Push(FS_ReplayLine_t *line, char ch);
FS_ReplayLineResult_t FS_ReplayLine_Finish(FS_ReplayLine_t *line);   // At the end of the file

/* ------------------------------------------------------------------ */
/* Records                                                            */
/* ------------------------------------------------------------------ */

typedef enum
{
	FS_REPLAY_SENSOR_BARO = 0,
	FS_REPLAY_SENSOR_HUM,
	FS_REPLAY_SENSOR_MAG,
	FS_REPLAY_SENSOR_IMU,
	FS_REPLAY_SENSOR_TIME,
	FS_REPLAY_SENSOR_VBAT
} FS_ReplaySensorType_t;

// What is replayed, one bit per kind of value
#define FS_REPLAY_ENABLE_BARO  (1u << FS_REPLAY_SENSOR_BARO)
#define FS_REPLAY_ENABLE_HUM   (1u << FS_REPLAY_SENSOR_HUM)
#define FS_REPLAY_ENABLE_MAG   (1u << FS_REPLAY_SENSOR_MAG)
#define FS_REPLAY_ENABLE_IMU   (1u << FS_REPLAY_SENSOR_IMU)
#define FS_REPLAY_ENABLE_TIME  (1u << FS_REPLAY_SENSOR_TIME)
#define FS_REPLAY_ENABLE_VBAT  (1u << FS_REPLAY_SENSOR_VBAT)
#define FS_REPLAY_ENABLE_GNSS  0x80u

// A line of SENSOR.CSV, in the units of the drivers (baro.h, hum.h, mag.h, imu.h, gnss.h)
typedef struct
{
	FS_ReplaySensorType_t type;
	int64_t time;   // us: the time of the file when parsed, the sensor time of the session when produced
	union
	{
		struct { int32_t pressure; int16_t temperature; } baro;          // Pa * 100, deg C * 100
		struct { int16_t humidity; int16_t temperature; } hum;           // % * 10, deg C * 10
		struct { int16_t x, y, z, temperature; } mag;                    // gauss * 1000, deg C * 10
		struct { int32_t wx, wy, wz, ax, ay, az; int16_t temperature; } imu; // deg/s * 1000, g * 100000, deg C * 100
		struct { int64_t utc; } time;                                    // UTC (ms) of the time pulse
		struct { int32_t voltage; } vbat;                                // mV
	} u;
} FS_ReplaySensor_t;

// A line of TRACK.CSV, in the units of FS_GNSS_Data_t
typedef struct
{
	int64_t  utc;        // ms
	int32_t  lat;        // deg * 1e7
	int32_t  lon;        // deg * 1e7
	int32_t  hMSL;       // mm
	int32_t  velN;       // mm/s
	int32_t  velE;       // mm/s
	int32_t  velD;       // mm/s
	uint32_t hAcc;       // mm
	uint32_t vAcc;       // mm
	uint32_t sAcc;       // mm/s
	uint8_t  numSV;
} FS_ReplayGnss_t;

typedef enum
{
	FS_REPLAY_PARSE_RECORD = 0,  // A value
	FS_REPLAY_PARSE_SKIP,        // A header line, an empty line or a kind of value not replayed
	FS_REPLAY_PARSE_MALFORMED    // A line that is not one the FlySight writes
} FS_ReplayParseResult_t;

FS_ReplayParseResult_t FS_Replay_ParseSensorLine(const char *line, FS_ReplaySensor_t *out);
FS_ReplayParseResult_t FS_Replay_ParseGnssLine(const char *line, FS_ReplayGnss_t *out);

/* ------------------------------------------------------------------ */
/* Time                                                               */
/* ------------------------------------------------------------------ */

int64_t  FS_Replay_UtcFromWeekTow(uint16_t week, uint32_t tow_ms);
void     FS_Replay_WeekTowFromUtc(int64_t utc, uint16_t *week, uint32_t *tow_ms);
uint32_t FS_Replay_GpsTimeOfWeek(int64_t utc);   // iTOW (ms) of a solution dated utc
int64_t  FS_Replay_FloorDiv(int64_t a, int64_t b);

/* ------------------------------------------------------------------ */
/* The folder                                                         */
/* ------------------------------------------------------------------ */

typedef struct
{
	// True if path is a file that starts with "$FLYS"
	bool (*is_track_file)(void *ctx, const char *path);
	// The name of the index-th folder in dir, in the order of the directory; false past the last
	bool (*folder_at)(void *ctx, const char *dir, uint16_t index, char *name, size_t name_len);
} FS_ReplayFs_t;

// The first complete track folder under /REPLAY: the folder itself, else each folder in it and
// then each folder in that one, in the order of the directory. False if there is none.
bool FS_Replay_FindFolder(const FS_ReplayFs_t *fs, void *ctx, char *folder, size_t folder_len);

/* ------------------------------------------------------------------ */
/* The engine                                                         */
/* ------------------------------------------------------------------ */

#define FS_REPLAY_STREAM_SENSOR    0   // SENSOR.CSV, played
#define FS_REPLAY_STREAM_TRACK     1   // TRACK.CSV, played
#define FS_REPLAY_STREAM_LOOKAHEAD 2   // SENSOR.CSV again, read ahead for its $TIME lines
#define FS_REPLAY_STREAM_COUNT     3

typedef struct
{
	// Up to len bytes of the stream; 0 at its end, negative on an error (taken as its end)
	int  (*read)(void *ctx, uint8_t stream, char *buf, uint16_t len);
	// Back to the start of the stream; false on an error (the stream then stays at its end)
	bool (*rewind)(void *ctx, uint8_t stream);
	// The stream is no longer needed
	void (*close)(void *ctx, uint8_t stream);
	// A value, its time and dates already those of the session
	void (*sensor)(void *ctx, const FS_ReplaySensor_t *value);
	void (*gnss)(void *ctx, const FS_ReplayGnss_t *value);
	// True when the time given to this call of FS_ReplayEngine_Run is spent
	bool (*out_of_time)(void *ctx);
} FS_ReplayIo_t;

typedef struct
{
	char    chunk[FS_REPLAY_CHUNK_LEN];
	uint8_t pos;
	uint8_t len;
	bool    end;
	FS_ReplayLine_t line;
} FS_ReplayReader_t;

typedef enum
{
	FS_REPLAY_ANCHOR_UNKNOWN = 0,  // The read ahead is looking for a $TIME line
	FS_REPLAY_ANCHOR_KNOWN,        // From the $TIME lines of SENSOR.CSV
	FS_REPLAY_ANCHOR_NONE          // SENSOR.CSV has no $TIME line
} FS_ReplayAnchor_t;

typedef enum
{
	FS_REPLAY_RUN_WAITING = 0,  // Not started
	FS_REPLAY_RUN_PLAYING,
	FS_REPLAY_RUN_ENDED         // A pass produced nothing: the files hold no value to play
} FS_ReplayRun_t;

typedef struct
{
	const FS_ReplayIo_t *io;
	void   *ctx;
	uint8_t enable;

	FS_ReplayReader_t readers[FS_REPLAY_STREAM_COUNT];

	bool              sensor_pending;
	FS_ReplaySensor_t sensor;
	bool              sensor_done;
	bool              gnss_pending;
	FS_ReplayGnss_t   gnss;
	bool              gnss_done;

	// The session
	bool     started;        // FS_ReplayEngine_Start called
	uint64_t request_ticks;  // Sensor time of the session then
	int64_t  request_utc;    // UTC then
	bool     placed;         // The first values of the files are read and placed: the replay plays
	uint64_t start_ticks;    // Sensor time of the session when the replay started to play
	int64_t  start_utc;      // UTC then

	// The files: the start of their timeline (t0: their first value, or earlier when their track
	// starts before their sensors), and how their sensor time and their UTC relate
	bool    have_t0;
	int64_t t0;              // us
	FS_ReplayAnchor_t anchor;
	bool    have_pulse;      // The last $TIME line read ahead, while the anchor is unknown
	int64_t pulse_time;
	int64_t pulse_utc;
	bool    have_f0;
	int64_t f0;              // UTC of the files at t0

	// The passes
	int64_t  pass_offset;    // us from the start of the replay to the start of this pass
	int64_t  pass_last;      // us from the start of this pass to its last value
	bool     pass_produced;
	bool     ended;

	uint32_t passes;         // Passes started
	uint32_t values;         // Values produced
	uint32_t malformed;      // Lines dropped
} FS_ReplayEngine_t;

void FS_ReplayEngine_Init(FS_ReplayEngine_t *engine, const FS_ReplayIo_t *io, void *ctx, uint8_t enable);
// The current time is now_utc at now_ticks. The replay starts to play once its first values are
// read and placed (FS_ReplayEngine_Run): the first value of the files is produced then, dated then.
void FS_ReplayEngine_Start(FS_ReplayEngine_t *engine, uint64_t now_ticks, int64_t now_utc);
// Produces every value due at now_ticks, until the time given to the call is spent
FS_ReplayRun_t FS_ReplayEngine_Run(FS_ReplayEngine_t *engine, uint64_t now_ticks);

#endif /* REPLAY_CORE_H_ */
