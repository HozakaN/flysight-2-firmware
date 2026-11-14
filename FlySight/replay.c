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

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "main.h"
#include "app_common.h"
#include "baro.h"
#include "config.h"
#include "ff.h"
#include "gnss.h"
#include "hum.h"
#include "imu.h"
#include "log.h"
#include "mag.h"
#include "replay.h"
#include "replay_core.h"
#include "rtc_util.h"
#include "sensor_time.h"
#include "stm32_seq.h"
#include "time.h"

#define REPLAY_UPDATE_MSEC  10
#define REPLAY_UPDATE_RATE  (REPLAY_UPDATE_MSEC*1000/CFG_TS_TICK_VAL)
#define REPLAY_BUDGET_MSEC  5     // Time a run of the update task may spend reading the files

extern RTC_HandleTypeDef hrtc;

static FIL files[FS_REPLAY_STREAM_COUNT];
static bool fileOpen[FS_REPLAY_STREAM_COUNT];

static FS_ReplayEngine_t engine;
static char folder[FS_REPLAY_PATH_MAX];

static volatile bool active = false;
static bool waitingLogged;
static bool endedLogged;

static uint8_t timer_id;
static uint32_t runStart;

static void FS_Replay_Update(void);

/* ------------------------------------------------------------------ */
/* The card                                                           */
/* ------------------------------------------------------------------ */

static bool FS_Replay_IsTrackFile(void *ctx, const char *path)
{
	FIL *probe = &files[FS_REPLAY_STREAM_SENSOR];   // Not open yet: no FIL on the stack
	char head[5];
	UINT br;
	bool ok;

	(void) ctx;

	if (f_open(probe, path, FA_READ) != FR_OK) return false;
	ok = (f_read(probe, head, sizeof(head), &br) == FR_OK) && (br == sizeof(head)) &&
			(memcmp(head, "$FLYS", sizeof(head)) == 0);
	f_close(probe);

	return ok;
}

static bool FS_Replay_FolderAt(void *ctx, const char *dir, uint16_t index, char *name, size_t name_len)
{
	DIR d;
	FILINFO fno;
	bool found = false;

	(void) ctx;

	if (f_opendir(&d, dir) != FR_OK) return false;

	while ((f_readdir(&d, &fno) == FR_OK) && (fno.fname[0] != '\0'))
	{
		if (!(fno.fattrib & AM_DIR) || (fno.fattrib & (AM_HID | AM_SYS))) continue;
		if (index-- == 0)
		{
			snprintf(name, name_len, "%s", fno.fname);
			found = true;
			break;
		}
	}

	f_closedir(&d);
	return found;
}

static const FS_ReplayFs_t replayFs =
{
	FS_Replay_IsTrackFile,
	FS_Replay_FolderAt
};

static bool FS_Replay_Open(uint8_t stream, const char *name)
{
	char path[FS_REPLAY_PATH_MAX + 12];

	snprintf(path, sizeof(path), "%s/%s", folder, name);
	fileOpen[stream] = (f_open(&files[stream], path, FA_READ) == FR_OK);
	return fileOpen[stream];
}

static void FS_Replay_Close(void *ctx, uint8_t stream)
{
	(void) ctx;

	if (fileOpen[stream])
	{
		f_close(&files[stream]);
		fileOpen[stream] = false;
	}
}

/* ------------------------------------------------------------------ */
/* What the engine needs                                              */
/* ------------------------------------------------------------------ */

static int FS_Replay_Read(void *ctx, uint8_t stream, char *buf, uint16_t len)
{
	UINT br;

	(void) ctx;

	if (!fileOpen[stream]) return -1;
	if (f_read(&files[stream], buf, len, &br) != FR_OK) return -1;
	return (int) br;
}

static bool FS_Replay_Rewind(void *ctx, uint8_t stream)
{
	(void) ctx;

	return fileOpen[stream] && (f_lseek(&files[stream], 0) == FR_OK);
}

static bool FS_Replay_OutOfTime(void *ctx)
{
	(void) ctx;

	return (HAL_GetTick() - runStart) >= REPLAY_BUDGET_MSEC;
}

static void FS_Replay_Sensor(void *ctx, const FS_ReplaySensor_t *value)
{
	(void) ctx;

	switch (value->type)
	{
	case FS_REPLAY_SENSOR_BARO:
	{
		const FS_Baro_Data_t data =
		{
			.time        = (uint64_t) value->time,
			.pressure    = value->u.baro.pressure,
			.temperature = value->u.baro.temperature
		};
		FS_Baro_Replay(&data);
		break;
	}
	case FS_REPLAY_SENSOR_HUM:
	{
		const FS_Hum_Data_t data =
		{
			.time        = (uint64_t) value->time,
			.humidity    = (uint16_t) value->u.hum.humidity,
			.temperature = (uint16_t) value->u.hum.temperature
		};
		FS_Hum_Replay(&data);
		break;
	}
	case FS_REPLAY_SENSOR_MAG:
	{
		const FS_Mag_Data_t data =
		{
			.time        = (uint64_t) value->time,
			.x           = value->u.mag.x,
			.y           = value->u.mag.y,
			.z           = value->u.mag.z,
			.temperature = value->u.mag.temperature
		};
		FS_Mag_Replay(&data);
		break;
	}
	case FS_REPLAY_SENSOR_IMU:
	{
		const FS_IMU_Data_t data =
		{
			.time        = (uint64_t) value->time,
			.wx          = value->u.imu.wx,
			.wy          = value->u.imu.wy,
			.wz          = value->u.imu.wz,
			.ax          = value->u.imu.ax,
			.ay          = value->u.imu.ay,
			.az          = value->u.imu.az,
			.temperature = value->u.imu.temperature
		};
		FS_IMU_Replay(&data);
		break;
	}
	case FS_REPLAY_SENSOR_TIME:
	{
		FS_GNSS_Time_t data;

		data.time = (uint64_t) value->time;
		FS_Replay_WeekTowFromUtc(value->u.time.utc, &data.week, &data.towMS);
		FS_GNSS_Replay_Time(&data);
		break;
	}
	case FS_REPLAY_SENSOR_VBAT:
		// Not replayed: the FlySight measures its own battery
		break;
	}
}

static void FS_Replay_Gnss(void *ctx, const FS_ReplayGnss_t *value)
{
	FS_GNSS_Data_t data;
	const int64_t seconds = FS_Replay_FloorDiv(value->utc, 1000);
	const int32_t ms = (int32_t) (value->utc - seconds * 1000);
	const double velN = value->velN, velE = value->velE, velD = value->velD;
	double heading;

	(void) ctx;

	memset(&data, 0, sizeof(data));

	// What UBX-NAV-PVT and UBX-NAV-VELNED would have given for this solution
	data.iTOW = FS_Replay_GpsTimeOfWeek(value->utc);
	gmtime_r((uint32_t) seconds, &data.year, &data.month, &data.day,
			&data.hour, &data.min, &data.sec);
	data.nano = ms * 1000000;

	data.lat = value->lat;
	data.lon = value->lon;
	data.hMSL = value->hMSL;
	data.velN = value->velN;
	data.velE = value->velE;
	data.velD = value->velD;

	data.gSpeed = (int32_t) lround(sqrt(velN * velN + velE * velE) / 10);               // cm/s
	data.speed = (int32_t) lround(sqrt(velN * velN + velE * velE + velD * velD) / 10);  // cm/s
	heading = atan2(velE, velN) * 180.0 / M_PI;
	if (heading < 0) heading += 360.0;
	data.heading = (int32_t) lround(heading * 100000);                                 // deg * 1e5

	data.hAcc = value->hAcc;
	data.vAcc = value->vAcc;
	data.sAcc = value->sAcc;

	// TRACK.CSV holds the 3D fixes only
	data.gpsFix = 3;
	data.numSV = value->numSV;

	FS_GNSS_Replay_Data(&data);
}

static const FS_ReplayIo_t replayIo =
{
	FS_Replay_Read,
	FS_Replay_Rewind,
	FS_Replay_Close,
	FS_Replay_Sensor,
	FS_Replay_Gnss,
	FS_Replay_OutOfTime
};

/* ------------------------------------------------------------------ */
/* The current time                                                   */
/* ------------------------------------------------------------------ */

// The RTC, set from the GNSS receiver at its last 3D fix and kept since on the LSE crystal
static bool FS_Replay_RtcNow(int64_t *utc)
{
	RTC_TimeTypeDef sTime;
	RTC_DateTypeDef sDate;
	int64_t ms;

	if (!FS_RTC_IsValid()) return false;

	// Read time before date, as the HAL requires
	HAL_RTC_GetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
	HAL_RTC_GetDate(&hrtc, &sDate, RTC_FORMAT_BIN);

	ms = ((int64_t) (sTime.SecondFraction - sTime.SubSeconds) * 1000) / (sTime.SecondFraction + 1);
	*utc = (int64_t) mk_gmtime(2000 + sDate.Year, sDate.Month, sDate.Date,
			sTime.Hours, sTime.Minutes, sTime.Seconds) * 1000 + ms;
	return true;
}

// The time of the real GNSS receiver, when it gives a date and a time it has resolved
static bool FS_Replay_ReceiverNow(int64_t *utc, uint64_t now)
{
	FS_GNSS_UtcTime_t t;

	if (!FS_GNSS_GetReceiverTime(&t)) return false;

	*utc = (int64_t) mk_gmtime(t.year, t.month, t.day, t.hour, t.min, t.sec) * 1000
			+ FS_Replay_FloorDiv(t.nano, 1000000)
			+ (int64_t) ((now - t.time) / 1000);
	return true;
}

/* ------------------------------------------------------------------ */
/* The session                                                        */
/* ------------------------------------------------------------------ */

static void FS_Replay_Timer(void)
{
	// Call update task
	UTIL_SEQ_SetTask(1<<CFG_TASK_FS_REPLAY_UPDATE_ID, CFG_SCH_PRIO_1);
}

static void FS_Replay_Update(void)
{
	if (!active) return;

	runStart = HAL_GetTick();

	if (!engine.started)
	{
		const uint64_t now = FS_SensorTime_GetTicks();
		const char *source;
		int64_t utc;

		if (FS_Replay_RtcNow(&utc))
		{
			source = "the RTC";
		}
		else if (FS_Replay_ReceiverNow(&utc, now))
		{
			source = "the GNSS receiver";
		}
		else
		{
			if (!waitingLogged)
			{
				FS_Log_WriteEvent("Replay: waiting for the current time");
				waitingLogged = true;
			}
			return;
		}

		FS_ReplayEngine_Start(&engine, now, utc);
		FS_Log_WriteEvent("Replay: dated from %s", source);
	}

	if ((FS_ReplayEngine_Run(&engine, FS_SensorTime_GetTicks()) == FS_REPLAY_RUN_ENDED) && !endedLogged)
	{
		FS_Log_WriteEvent("Replay: no value in the files");
		endedLogged = true;
		HW_TS_Stop(timer_id);
	}
}

void FS_Replay_Start(void)
{
	const FS_Config_Data_t *config = FS_Config_Get();
	uint8_t enable = 0;
	uint8_t i;

	active = false;
	for (i = 0; i < FS_REPLAY_STREAM_COUNT; ++i)
	{
		fileOpen[i] = false;
	}

	if (!FS_Replay_FindFolder(&replayFs, NULL, folder, sizeof(folder)))
	{
		// No replay: the session runs on its sensors, as it always has
		return;
	}

	// What the configuration enables, as the real sensors would be
	if (config->enable_baro) enable |= FS_REPLAY_ENABLE_BARO;
	if (config->enable_hum)  enable |= FS_REPLAY_ENABLE_HUM;
	if (config->enable_mag)  enable |= FS_REPLAY_ENABLE_MAG;
	if (config->enable_imu)  enable |= FS_REPLAY_ENABLE_IMU;
	if (config->enable_gnss) enable |= FS_REPLAY_ENABLE_GNSS | FS_REPLAY_ENABLE_TIME;

	if (!FS_Replay_Open(FS_REPLAY_STREAM_SENSOR, "SENSOR.CSV") ||
			((enable & FS_REPLAY_ENABLE_GNSS) &&
			 (!FS_Replay_Open(FS_REPLAY_STREAM_TRACK, "TRACK.CSV") ||
			  !FS_Replay_Open(FS_REPLAY_STREAM_LOOKAHEAD, "SENSOR.CSV"))))
	{
		for (i = 0; i < FS_REPLAY_STREAM_COUNT; ++i)
		{
			FS_Replay_Close(NULL, i);
		}
		FS_Log_WriteEvent("Replay: cannot open %s", folder);
		return;
	}

	FS_ReplayEngine_Init(&engine, &replayIo, NULL, enable);

	waitingLogged = false;
	endedLogged = false;
	active = true;

	FS_Log_WriteEvent("Replay of %s: no value of this session is measured", folder);

	// Initialize update task
	UTIL_SEQ_RegTask(1<<CFG_TASK_FS_REPLAY_UPDATE_ID, UTIL_SEQ_RFU, FS_Replay_Update);

	// Initialize update timer
	HW_TS_Create(CFG_TIM_PROC_ID_ISR, &timer_id, hw_ts_Repeated, FS_Replay_Timer);
	HW_TS_Start(timer_id, REPLAY_UPDATE_RATE);
}

void FS_Replay_Stop(void)
{
	uint8_t i;

	if (!active) return;

	// Delete timer
	HW_TS_Delete(timer_id);

	for (i = 0; i < FS_REPLAY_STREAM_COUNT; ++i)
	{
		FS_Replay_Close(NULL, i);
	}

	FS_Log_WriteEvent("Replay: %lu passes, %lu values, %lu lines dropped",
			(unsigned long) engine.passes, (unsigned long) engine.values,
			(unsigned long) engine.malformed);

	active = false;
}

bool FS_Replay_IsActive(void)
{
	return active;
}
