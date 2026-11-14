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

#include <stdio.h>
#include <string.h>

#include "replay_core.h"
#include "time.h"

#define MS_PER_WEEK      604800000LL
// 2000-01-01 (the epoch of mk_gmtime) is 1042 weeks and 6 days after 1980-01-06
#define EPOCH_2000_MS    ((1042LL * 604800LL + 518400LL) * 1000LL)

#define MAX_DIGITS       15   // Digits of a number, so that it fits an int64_t once scaled

/* ------------------------------------------------------------------ */
/* Lines                                                              */
/* ------------------------------------------------------------------ */

void FS_ReplayLine_Reset(FS_ReplayLine_t *line)
{
	line->len = 0;
	line->overflow = false;
	line->buf[0] = '\0';
}

FS_ReplayLineResult_t FS_ReplayLine_Push(FS_ReplayLine_t *line, char ch)
{
	if (ch == '\n')
	{
		return FS_ReplayLine_Finish(line);
	}

	if (ch == '\r')
	{
		// The FlySight ends its lines with CR LF
		return FS_REPLAY_LINE_NONE;
	}

	if (line->len < FS_REPLAY_LINE_MAX - 1)
	{
		line->buf[line->len++] = ch;
	}
	else
	{
		line->overflow = true;
	}

	return FS_REPLAY_LINE_NONE;
}

FS_ReplayLineResult_t FS_ReplayLine_Finish(FS_ReplayLine_t *line)
{
	FS_ReplayLineResult_t result;

	if (line->overflow)
	{
		result = FS_REPLAY_LINE_TOO_LONG;
	}
	else if (line->len > 0)
	{
		result = FS_REPLAY_LINE_READY;
	}
	else
	{
		// An empty line, or nothing after the last line feed
		result = FS_REPLAY_LINE_NONE;
	}

	// The line stays in buf, terminated, until the next character
	line->buf[line->len] = '\0';
	line->len = 0;
	line->overflow = false;

	return result;
}

/* ------------------------------------------------------------------ */
/* Numbers                                                            */
/* ------------------------------------------------------------------ */

static bool is_digit(char ch)
{
	return (ch >= '0') && (ch <= '9');
}

// A decimal number, scaled by 10^dec and rounded: "-12.3456" with dec 3 is -12346
static bool parse_fixed(const char **s, uint8_t dec, int64_t *out)
{
	const char *p = *s;
	bool negative = false;
	bool round_up = false;
	int64_t value = 0;
	uint8_t digits = 0;
	uint8_t frac = 0;

	if (*p == '-')
	{
		negative = true;
		++p;
	}

	while (is_digit(*p))
	{
		if (++digits > MAX_DIGITS) return false;
		value = value * 10 + (*p - '0');
		++p;
	}

	if (*p == '.')
	{
		bool first_dropped = true;

		++p;
		while (is_digit(*p))
		{
			if (frac < dec)
			{
				if (++digits > MAX_DIGITS) return false;
				value = value * 10 + (*p - '0');
				++frac;
			}
			else if (first_dropped)
			{
				round_up = (*p >= '5');
				first_dropped = false;
			}
			++p;
		}

		// "." alone is not a number
		if (!is_digit(*(p - 1)) && (digits == 0)) return false;
	}

	if (digits == 0) return false;

	while (frac < dec)
	{
		if (++digits > MAX_DIGITS) return false;
		value *= 10;
		++frac;
	}

	if (round_up) ++value;

	*out = negative ? -value : value;
	*s = p;
	return true;
}

// One field of a line: the number, then a comma, or the end of the line for the last field
static bool parse_field(const char **s, uint8_t dec, int64_t lo, int64_t hi, bool last, int64_t *out)
{
	int64_t value;

	if (!parse_fixed(s, dec, &value)) return false;
	if ((value < lo) || (value > hi)) return false;

	if (last)
	{
		if (**s != '\0') return false;
	}
	else
	{
		if (**s != ',') return false;
		++(*s);
	}

	*out = value;
	return true;
}

#define FIELD(dec, lo, hi, last, var) \
	do { \
		int64_t v_; \
		if (!parse_field(&p, (dec), (lo), (hi), (last), &v_)) return FS_REPLAY_PARSE_MALFORMED; \
		(var) = v_; \
	} while (0)

#define INT16_MIN_   -32768
#define INT16_MAX_   32767
#define INT32_MIN_   (-2147483647LL - 1)
#define INT32_MAX_   2147483647LL
#define UINT32_MAX_  4294967295LL
#define TIME_MAX_    999999999999999LL

// The tag of a line, "$BARO," for example: true if the line starts with it
static bool has_tag(const char *line, const char *tag, const char **rest)
{
	size_t n = strlen(tag);

	if ((strncmp(line, tag, n) == 0) && ((line[n] == ',') || (line[n] == '\0')))
	{
		*rest = (line[n] == ',') ? (line + n + 1) : (line + n);
		return true;
	}

	return false;
}

/* ------------------------------------------------------------------ */
/* Records                                                            */
/* ------------------------------------------------------------------ */

FS_ReplayParseResult_t FS_Replay_ParseSensorLine(const char *line, FS_ReplaySensor_t *out)
{
	const char *p;
	FS_ReplaySensor_t r;
	int64_t tow, week;

	if (line[0] == '\0') return FS_REPLAY_PARSE_SKIP;
	if (line[0] != '$') return FS_REPLAY_PARSE_MALFORMED;

	memset(&r, 0, sizeof(r));

	if (has_tag(line, "$BARO", &p))
	{
		r.type = FS_REPLAY_SENSOR_BARO;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(2, INT32_MIN_, INT32_MAX_, false, r.u.baro.pressure);
		FIELD(2, INT16_MIN_, INT16_MAX_, true, r.u.baro.temperature);
	}
	else if (has_tag(line, "$HUM", &p))
	{
		r.type = FS_REPLAY_SENSOR_HUM;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(1, INT16_MIN_, INT16_MAX_, false, r.u.hum.humidity);
		FIELD(1, INT16_MIN_, INT16_MAX_, true, r.u.hum.temperature);
	}
	else if (has_tag(line, "$MAG", &p))
	{
		r.type = FS_REPLAY_SENSOR_MAG;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(3, INT16_MIN_, INT16_MAX_, false, r.u.mag.x);
		FIELD(3, INT16_MIN_, INT16_MAX_, false, r.u.mag.y);
		FIELD(3, INT16_MIN_, INT16_MAX_, false, r.u.mag.z);
		FIELD(1, INT16_MIN_, INT16_MAX_, true, r.u.mag.temperature);
	}
	else if (has_tag(line, "$IMU", &p))
	{
		r.type = FS_REPLAY_SENSOR_IMU;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(3, INT32_MIN_, INT32_MAX_, false, r.u.imu.wx);
		FIELD(3, INT32_MIN_, INT32_MAX_, false, r.u.imu.wy);
		FIELD(3, INT32_MIN_, INT32_MAX_, false, r.u.imu.wz);
		FIELD(5, INT32_MIN_, INT32_MAX_, false, r.u.imu.ax);
		FIELD(5, INT32_MIN_, INT32_MAX_, false, r.u.imu.ay);
		FIELD(5, INT32_MIN_, INT32_MAX_, false, r.u.imu.az);
		FIELD(2, INT16_MIN_, INT16_MAX_, true, r.u.imu.temperature);
	}
	else if (has_tag(line, "$TIME", &p))
	{
		r.type = FS_REPLAY_SENSOR_TIME;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(3, 0, MS_PER_WEEK - 1, false, tow);
		FIELD(0, 0, 65535, true, week);
		r.u.time.utc = FS_Replay_UtcFromWeekTow((uint16_t) week, (uint32_t) tow);
	}
	else if (has_tag(line, "$VBAT", &p))
	{
		r.type = FS_REPLAY_SENSOR_VBAT;
		FIELD(6, 0, TIME_MAX_, false, r.time);
		FIELD(3, INT32_MIN_, INT32_MAX_, true, r.u.vbat.voltage);
	}
	else
	{
		// "$FLYS", "$VAR", "$COL", "$UNIT", "$DATA", or a kind of value this firmware does not know
		return FS_REPLAY_PARSE_SKIP;
	}

	*out = r;
	return FS_REPLAY_PARSE_RECORD;
}

static bool parse_digits(const char **s, uint8_t n, uint32_t *out)
{
	uint32_t value = 0;

	while (n-- > 0)
	{
		if (!is_digit(**s)) return false;
		value = value * 10 + (**s - '0');
		++(*s);
	}

	*out = value;
	return true;
}

static bool parse_char(const char **s, char ch)
{
	if (**s != ch) return false;
	++(*s);
	return true;
}

// "2025-04-14T07:55:24.200Z," as the FlySight writes it, to UTC (ms)
static bool parse_date(const char **s, int64_t *utc)
{
	uint32_t year, month, day, hour, min, sec, ms = 0;
	uint8_t frac = 0;
	bool round_up = false;

	if (!parse_digits(s, 4, &year) || !parse_char(s, '-') ||
	    !parse_digits(s, 2, &month) || !parse_char(s, '-') ||
	    !parse_digits(s, 2, &day) || !parse_char(s, 'T') ||
	    !parse_digits(s, 2, &hour) || !parse_char(s, ':') ||
	    !parse_digits(s, 2, &min) || !parse_char(s, ':') ||
	    !parse_digits(s, 2, &sec))
	{
		return false;
	}

	if ((year < 2000) || (year > 2099) || (month < 1) || (month > 12) ||
	    (day < 1) || (day > 31) || (hour > 23) || (min > 59) || (sec > 60))
	{
		return false;
	}

	if (**s == '.')
	{
		++(*s);
		if (!is_digit(**s)) return false;
		while (is_digit(**s))
		{
			if (frac < 3)
			{
				ms = ms * 10 + (**s - '0');
			}
			else if (frac == 3)
			{
				round_up = (**s >= '5');
			}
			++frac;
			++(*s);
		}
		while (frac < 3)
		{
			ms *= 10;
			++frac;
		}
		if (round_up) ++ms;
	}

	if (!parse_char(s, 'Z') || !parse_char(s, ',')) return false;

	*utc = (int64_t) mk_gmtime((uint16_t) year, (uint8_t) month, (uint8_t) day,
			(uint8_t) hour, (uint8_t) min, (uint8_t) sec) * 1000 + ms;
	return true;
}

FS_ReplayParseResult_t FS_Replay_ParseGnssLine(const char *line, FS_ReplayGnss_t *out)
{
	const char *p;
	FS_ReplayGnss_t r;

	if (line[0] == '\0') return FS_REPLAY_PARSE_SKIP;
	if (line[0] != '$') return FS_REPLAY_PARSE_MALFORMED;

	if (!has_tag(line, "$GNSS", &p))
	{
		// The header lines, or a kind of line this firmware does not know
		return FS_REPLAY_PARSE_SKIP;
	}

	memset(&r, 0, sizeof(r));

	if (!parse_date(&p, &r.utc)) return FS_REPLAY_PARSE_MALFORMED;

	FIELD(7, -900000000, 900000000, false, r.lat);
	FIELD(7, -1800000000, 1800000000, false, r.lon);
	FIELD(3, INT32_MIN_, INT32_MAX_, false, r.hMSL);
	FIELD(3, INT32_MIN_, INT32_MAX_, false, r.velN);
	FIELD(3, INT32_MIN_, INT32_MAX_, false, r.velE);
	FIELD(3, INT32_MIN_, INT32_MAX_, false, r.velD);
	FIELD(3, 0, UINT32_MAX_, false, r.hAcc);
	FIELD(3, 0, UINT32_MAX_, false, r.vAcc);
	FIELD(3, 0, UINT32_MAX_, false, r.sAcc);
	FIELD(0, 0, 255, true, r.numSV);

	*out = r;
	return FS_REPLAY_PARSE_RECORD;
}

/* ------------------------------------------------------------------ */
/* Time                                                               */
/* ------------------------------------------------------------------ */

int64_t FS_Replay_FloorDiv(int64_t a, int64_t b)
{
	int64_t q = a / b;

	if (((a % b) != 0) && ((a < 0) != (b < 0)))
	{
		--q;
	}

	return q;
}

int64_t FS_Replay_UtcFromWeekTow(uint16_t week, uint32_t tow_ms)
{
	return (int64_t) week * MS_PER_WEEK + tow_ms - EPOCH_2000_MS;
}

void FS_Replay_WeekTowFromUtc(int64_t utc, uint16_t *week, uint32_t *tow_ms)
{
	const int64_t t = utc + EPOCH_2000_MS;
	const int64_t w = FS_Replay_FloorDiv(t, MS_PER_WEEK);

	*week = (uint16_t) w;
	*tow_ms = (uint32_t) (t - w * MS_PER_WEEK);
}

uint32_t FS_Replay_GpsTimeOfWeek(int64_t utc)
{
	uint16_t week;
	uint32_t tow;

	FS_Replay_WeekTowFromUtc(utc + FS_REPLAY_GPS_LEAP_SECONDS * 1000LL, &week, &tow);
	return tow;
}

/* ------------------------------------------------------------------ */
/* The folder                                                         */
/* ------------------------------------------------------------------ */

static bool is_complete(const FS_ReplayFs_t *fs, void *ctx, const char *dir)
{
	char path[FS_REPLAY_PATH_MAX];
	int n;

	n = snprintf(path, sizeof(path), "%s/TRACK.CSV", dir);
	if ((n < 0) || ((size_t) n >= sizeof(path)) || !fs->is_track_file(ctx, path)) return false;

	n = snprintf(path, sizeof(path), "%s/SENSOR.CSV", dir);
	if ((n < 0) || ((size_t) n >= sizeof(path)) || !fs->is_track_file(ctx, path)) return false;

	return true;
}

static bool join(char *out, size_t out_len, const char *dir, const char *name)
{
	int n = snprintf(out, out_len, "%s/%s", dir, name);
	return (n > 0) && ((size_t) n < out_len);
}

bool FS_Replay_FindFolder(const FS_ReplayFs_t *fs, void *ctx, char *folder, size_t folder_len)
{
	static const char root[] = "/REPLAY";
	char name[16];
	char dir1[FS_REPLAY_PATH_MAX];
	char dir2[FS_REPLAY_PATH_MAX];
	uint16_t i, j;

	if (is_complete(fs, ctx, root))
	{
		return snprintf(folder, folder_len, "%s", root) < (int) folder_len;
	}

	for (i = 0; (i < FS_REPLAY_DIR_SCAN_MAX) && fs->folder_at(ctx, root, i, name, sizeof(name)); ++i)
	{
		if (!join(dir1, sizeof(dir1), root, name)) continue;

		if (is_complete(fs, ctx, dir1))
		{
			return snprintf(folder, folder_len, "%s", dir1) < (int) folder_len;
		}

		for (j = 0; (j < FS_REPLAY_DIR_SCAN_MAX) && fs->folder_at(ctx, dir1, j, name, sizeof(name)); ++j)
		{
			if (!join(dir2, sizeof(dir2), dir1, name)) continue;

			if (is_complete(fs, ctx, dir2))
			{
				return snprintf(folder, folder_len, "%s", dir2) < (int) folder_len;
			}
		}
	}

	return false;
}

/* ------------------------------------------------------------------ */
/* The engine                                                         */
/* ------------------------------------------------------------------ */

#define LINE_READY  1
#define LINE_END    0
#define LINE_BUSY  -1

static void reader_reset(FS_ReplayReader_t *reader)
{
	reader->pos = 0;
	reader->len = 0;
	reader->end = false;
	FS_ReplayLine_Reset(&reader->line);
}

static void reader_close(FS_ReplayEngine_t *e, uint8_t stream)
{
	e->readers[stream].end = true;
	e->readers[stream].pos = e->readers[stream].len = 0;
	e->io->close(e->ctx, stream);
}

// The next line of a stream, in readers[stream].line.buf
static int reader_line(FS_ReplayEngine_t *e, uint8_t stream, bool count_malformed)
{
	FS_ReplayReader_t *r = &e->readers[stream];
	FS_ReplayLineResult_t res;
	int n;

	for (;;)
	{
		if (r->pos == r->len)
		{
			if (r->end) return LINE_END;
			if (e->io->out_of_time(e->ctx)) return LINE_BUSY;

			n = e->io->read(e->ctx, stream, r->chunk, sizeof(r->chunk));
			if (n <= 0)
			{
				// The end of the file, read or not: a last line without its line feed is kept
				r->end = true;
				r->pos = r->len = 0;
				res = FS_ReplayLine_Finish(&r->line);
				if (res == FS_REPLAY_LINE_READY) return LINE_READY;
				if ((res == FS_REPLAY_LINE_TOO_LONG) && count_malformed) ++e->malformed;
				return LINE_END;
			}

			r->pos = 0;
			r->len = (uint8_t) n;
		}

		res = FS_ReplayLine_Push(&r->line, r->chunk[r->pos++]);
		if (res == FS_REPLAY_LINE_READY) return LINE_READY;
		if ((res == FS_REPLAY_LINE_TOO_LONG) && count_malformed) ++e->malformed;
	}
}

static bool plays(const FS_ReplayEngine_t *e, FS_ReplaySensorType_t type)
{
	// The battery is not replayed: the FlySight measures its own
	return (type != FS_REPLAY_SENSOR_VBAT) && ((e->enable & (1u << type)) != 0);
}

static void set_anchor(FS_ReplayEngine_t *e, int64_t time, int64_t utc)
{
	e->anchor = FS_REPLAY_ANCHOR_KNOWN;
	e->f0 = utc - FS_Replay_FloorDiv(time - e->t0, 1000);
	e->have_f0 = true;

	if (!e->readers[FS_REPLAY_STREAM_LOOKAHEAD].end)
	{
		reader_close(e, FS_REPLAY_STREAM_LOOKAHEAD);
	}
}

// A value of SENSOR.CSV that is played, read by either stream: the first one is t0
static void note_value(FS_ReplayEngine_t *e, const FS_ReplaySensor_t *value)
{
	if (!e->have_t0)
	{
		e->t0 = value->time;
		e->have_t0 = true;
	}
}

// A $TIME line read ahead. The first one a FlySight writes can be stamped on the wrong pulse (real
// files: about 0.95 s off the next ones), so the sensor time of the files is tied to their UTC by
// the first $TIME line that agrees with the one before it
static void note_pulse(FS_ReplayEngine_t *e, const FS_ReplaySensor_t *value)
{
	int64_t gap;

	if (e->have_pulse)
	{
		gap = (value->time - e->pulse_time) - (value->u.time.utc - e->pulse_utc) * 1000;
		if ((gap >= -FS_REPLAY_PULSE_AGREE_US) && (gap <= FS_REPLAY_PULSE_AGREE_US))
		{
			set_anchor(e, value->time, value->u.time.utc);
			return;
		}
	}

	e->have_pulse = true;
	e->pulse_time = value->time;
	e->pulse_utc = value->u.time.utc;
}

static int next_sensor(FS_ReplayEngine_t *e)
{
	FS_ReplaySensor_t value;
	int r;

	for (;;)
	{
		r = reader_line(e, FS_REPLAY_STREAM_SENSOR, true);
		if (r != LINE_READY) return r;

		switch (FS_Replay_ParseSensorLine(e->readers[FS_REPLAY_STREAM_SENSOR].line.buf, &value))
		{
		case FS_REPLAY_PARSE_MALFORMED:
			++e->malformed;
			break;
		case FS_REPLAY_PARSE_SKIP:
			break;
		case FS_REPLAY_PARSE_RECORD:
			if (plays(e, value.type))
			{
				note_value(e, &value);
				e->sensor = value;
				return LINE_READY;
			}
			break;
		}
	}
}

static int next_gnss(FS_ReplayEngine_t *e)
{
	FS_ReplayGnss_t value;
	int r;

	for (;;)
	{
		r = reader_line(e, FS_REPLAY_STREAM_TRACK, true);
		if (r != LINE_READY) return r;

		switch (FS_Replay_ParseGnssLine(e->readers[FS_REPLAY_STREAM_TRACK].line.buf, &value))
		{
		case FS_REPLAY_PARSE_MALFORMED:
			++e->malformed;
			break;
		case FS_REPLAY_PARSE_SKIP:
			break;
		case FS_REPLAY_PARSE_RECORD:
			e->gnss = value;
			return LINE_READY;
		}
	}
}

// Reads SENSOR.CSV ahead of the replay for its first $TIME line
static int look_ahead(FS_ReplayEngine_t *e)
{
	FS_ReplaySensor_t value;
	int r;

	while (e->anchor == FS_REPLAY_ANCHOR_UNKNOWN)
	{
		r = reader_line(e, FS_REPLAY_STREAM_LOOKAHEAD, false);
		if (r == LINE_BUSY) return LINE_BUSY;
		if (r == LINE_END)
		{
			if (e->have_pulse)
			{
				// A single $TIME line, or none that agree: the last one read
				set_anchor(e, e->pulse_time, e->pulse_utc);
			}
			else
			{
				e->anchor = FS_REPLAY_ANCHOR_NONE;
			}
			reader_close(e, FS_REPLAY_STREAM_LOOKAHEAD);
			break;
		}

		if ((FS_Replay_ParseSensorLine(e->readers[FS_REPLAY_STREAM_LOOKAHEAD].line.buf, &value)
				== FS_REPLAY_PARSE_RECORD) && plays(e, value.type))
		{
			note_value(e, &value);
			if (value.type == FS_REPLAY_SENSOR_TIME)
			{
				note_pulse(e, &value);
			}
		}
	}

	return LINE_READY;
}

// From the files to the session: how much later the session is than the files, a whole number of
// seconds (see the start in FS_ReplayEngine_Run)
static int64_t utc_shift(const FS_ReplayEngine_t *e)
{
	return FS_Replay_FloorDiv(e->start_utc - e->f0 + 500, 1000) * 1000 + e->pass_offset / 1000;
}

static void produced(FS_ReplayEngine_t *e, int64_t p)
{
	if (!e->pass_produced || (p > e->pass_last))
	{
		e->pass_last = p;
	}
	e->pass_produced = true;
	++e->values;
}

static void produce_sensor(FS_ReplayEngine_t *e, int64_t p)
{
	FS_ReplaySensor_t value = e->sensor;

	value.time = (int64_t) e->start_ticks + e->pass_offset + p;
	if (value.type == FS_REPLAY_SENSOR_TIME)
	{
		value.u.time.utc += utc_shift(e);
	}

	e->io->sensor(e->ctx, &value);
	produced(e, p);
}

static void produce_gnss(FS_ReplayEngine_t *e, int64_t p)
{
	FS_ReplayGnss_t value = e->gnss;

	value.utc += utc_shift(e);

	e->io->gnss(e->ctx, &value);
	produced(e, p);
}

static void start_pass(FS_ReplayEngine_t *e, bool rewind)
{
	e->sensor_pending = false;
	e->gnss_pending = false;
	e->pass_produced = false;
	e->pass_last = 0;
	++e->passes;

	if (!rewind)
	{
		// The first pass: the files are at their start
		return;
	}

	e->sensor_done = ((e->enable & 0x3f) == 0);
	if (!e->sensor_done)
	{
		reader_reset(&e->readers[FS_REPLAY_STREAM_SENSOR]);
		if (!e->io->rewind(e->ctx, FS_REPLAY_STREAM_SENSOR))
		{
			e->sensor_done = true;
		}
	}

	e->gnss_done = ((e->enable & FS_REPLAY_ENABLE_GNSS) == 0);
	if (!e->gnss_done)
	{
		reader_reset(&e->readers[FS_REPLAY_STREAM_TRACK]);
		if (!e->io->rewind(e->ctx, FS_REPLAY_STREAM_TRACK))
		{
			e->gnss_done = true;
		}
	}
}

void FS_ReplayEngine_Init(FS_ReplayEngine_t *e, const FS_ReplayIo_t *io, void *ctx, uint8_t enable)
{
	uint8_t i;

	memset(e, 0, sizeof(*e));
	e->io = io;
	e->ctx = ctx;
	e->enable = enable;

	for (i = 0; i < FS_REPLAY_STREAM_COUNT; ++i)
	{
		reader_reset(&e->readers[i]);
	}

	e->sensor_done = ((enable & 0x3f) == 0);
	if (e->sensor_done)
	{
		reader_close(e, FS_REPLAY_STREAM_SENSOR);
	}

	e->gnss_done = ((enable & FS_REPLAY_ENABLE_GNSS) == 0);
	if (e->gnss_done)
	{
		// Neither the track nor the time of the files is needed
		e->anchor = FS_REPLAY_ANCHOR_NONE;
		reader_close(e, FS_REPLAY_STREAM_TRACK);
		reader_close(e, FS_REPLAY_STREAM_LOOKAHEAD);
	}
	else
	{
		e->anchor = FS_REPLAY_ANCHOR_UNKNOWN;
	}
}

void FS_ReplayEngine_Start(FS_ReplayEngine_t *e, uint64_t now_ticks, int64_t now_utc)
{
	e->started = true;
	e->request_ticks = now_ticks;
	e->request_utc = now_utc;
	e->placed = false;
	e->pass_offset = 0;
	e->passes = 0;
	start_pass(e, false);
}

// Reads the first value of each file, and ties the track to the sensor time, before anything is
// produced: the timeline of the files starts with their earliest value, sensor or fix, so that a
// track that starts before the sensors (a folder cut by hand, say) is played from its first fix,
// at its pace, rather than its first fixes all at once
static int place(FS_ReplayEngine_t *e)
{
	int r;

	if (!e->sensor_done && !e->sensor_pending)
	{
		r = next_sensor(e);
		if (r == LINE_BUSY) return LINE_BUSY;
		if (r == LINE_END) e->sensor_done = true;
		else e->sensor_pending = true;
	}

	if (e->anchor == FS_REPLAY_ANCHOR_UNKNOWN)
	{
		if (look_ahead(e) == LINE_BUSY) return LINE_BUSY;
	}

	if (!e->gnss_done && !e->gnss_pending)
	{
		r = next_gnss(e);
		if (r == LINE_BUSY) return LINE_BUSY;
		if (r == LINE_END) e->gnss_done = true;
		else e->gnss_pending = true;
	}

	if (!e->have_t0)
	{
		// No sensor value: the timeline is the one of the track
		e->t0 = 0;
		e->have_t0 = true;
	}

	if (e->gnss_pending)
	{
		if (!e->have_f0)
		{
			// SENSOR.CSV has no $TIME line: the first fix is played with the first value
			e->f0 = e->gnss.utc;
			e->have_f0 = true;
		}
		else if (e->gnss.utc < e->f0)
		{
			// The track starts before the sensors: the timeline starts with its first fix
			e->t0 -= (e->f0 - e->gnss.utc) * 1000;
			e->f0 = e->gnss.utc;
		}
	}

	return LINE_READY;
}

FS_ReplayRun_t FS_ReplayEngine_Run(FS_ReplayEngine_t *e, uint64_t now_ticks)
{
	int64_t elapsed, p;
	int r;

	if (!e->started) return FS_REPLAY_RUN_WAITING;
	if (e->ended) return FS_REPLAY_RUN_ENDED;

	if (!e->placed)
	{
		if (place(e) == LINE_BUSY) return FS_REPLAY_RUN_PLAYING;

		// The first value is produced now, dated now
		e->placed = true;
		e->start_ticks = now_ticks;
		e->start_utc = e->request_utc + (int64_t) (now_ticks - e->request_ticks) / 1000;

		if (e->have_f0)
		{
			// Unless now is not at the same fraction of a second as the files at their start: then
			// it is the next instant that is, less than 1 s later. The dates then move by a whole
			// number of seconds exactly: the time pulses stay on whole seconds, as a receiver gives
			// them, and the RTC set from them (FS_RTC_SetFromGNSS keeps whole seconds) is set to
			// the time it already had, instead of moving by up to half a second each session
			const int64_t wait = e->f0 - e->start_utc - FS_Replay_FloorDiv(e->f0 - e->start_utc, 1000) * 1000;

			e->start_ticks += (uint64_t) wait * 1000;
			e->start_utc += wait;
		}
	}

	elapsed = (int64_t) (now_ticks - e->start_ticks);

	for (;;)
	{
		while (!e->sensor_done)
		{
			if (!e->sensor_pending)
			{
				r = next_sensor(e);
				if (r == LINE_BUSY) return FS_REPLAY_RUN_PLAYING;
				if (r == LINE_END)
				{
					e->sensor_done = true;
					break;
				}
				e->sensor_pending = true;
			}

			p = e->sensor.time - e->t0;
			if (e->pass_offset + p > elapsed) break;

			produce_sensor(e, p);
			e->sensor_pending = false;
		}

		while (!e->gnss_done)
		{
			if (!e->gnss_pending)
			{
				r = next_gnss(e);
				if (r == LINE_BUSY) return FS_REPLAY_RUN_PLAYING;
				if (r == LINE_END)
				{
					e->gnss_done = true;
					break;
				}
				e->gnss_pending = true;
			}

			if (!e->have_f0)
			{
				// Wait for the read ahead to tie the track to the sensor time
				if (e->anchor == FS_REPLAY_ANCHOR_UNKNOWN) break;

				// SENSOR.CSV has no $TIME line: the first fix is played with the first value
				e->f0 = e->gnss.utc;
				e->have_f0 = true;
			}

			p = (e->gnss.utc - e->f0) * 1000;
			if (e->pass_offset + p > elapsed) break;

			produce_gnss(e, p);
			e->gnss_pending = false;
		}

		if (e->anchor == FS_REPLAY_ANCHOR_UNKNOWN)
		{
			if (look_ahead(e) == LINE_BUSY) return FS_REPLAY_RUN_PLAYING;
			// The track can be placed now
			continue;
		}

		if (!e->sensor_done || !e->gnss_done) return FS_REPLAY_RUN_PLAYING;

		// The end of the files
		if (!e->pass_produced)
		{
			e->ended = true;
			return FS_REPLAY_RUN_ENDED;
		}

		// The next pass starts on the first whole second at least 1 ms after the last value of
		// this one, so that its time pulses are on whole seconds too
		e->pass_offset += FS_Replay_FloorDiv(e->pass_last + 1000 + 999999, 1000000) * 1000000;
		start_pass(e, true);
	}
}
