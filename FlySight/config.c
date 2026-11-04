/***************************************************************************
**                                                                        **
**  FlySight 2 firmware                                                   **
**  Copyright 2023 Bionic Avionics Inc.                                   **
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

#include <stdbool.h>

#include "main.h"
#include "app_common.h"
#include "config.h"
#include "ff.h"
#include "state.h"

#define CONFIG_FIRST_ALARM   0x01
#define CONFIG_FIRST_WINDOW  0x02
#define CONFIG_FIRST_SPEECH  0x04
#define CONFIG_FIRST_AL_LINE 0x08

static FS_Config_Data_t config;
static FS_Config_Data_t savedConfig;
static FIL configFile;

/* The configuration an application gives in APP mode, which becomes the configuration at
 * FS_Config_ApplyParams(), and the lists it has given since then */
static FS_Config_Data_t appConfig;
static uint8_t paramFlags;

/* The settings that can have no line in FS_Config_GetParam(): the items of a list, and a text
 * while it is empty. Every other setting always has one. */
static const char *const optionalParams[] =
{
	"Sp_Mode", "Sp_Units", "Sp_Dec", "Init_File", "Alarm_Elev", "Alarm_Type", "Alarm_File",
	"Win_Top", "Win_Bottom", "Device_ID", "AL_ID", "AL_Line", "AL_Units", "AL_Dec"
};

static const char defaultConfig[] =
		"; FlySight - http://flysight.ca\n"
		"\n"
		"; GPS settings\n"
		"\n"
		"Model:     7     ; Dynamic model\n"
		"                 ;   0 = Portable\n"
		"                 ;   2 = Stationary\n"
		"                 ;   3 = Pedestrian\n"
		"                 ;   4 = Automotive\n"
		"                 ;   5 = Sea\n"
		"                 ;   6 = Airborne with < 1 G acceleration\n"
		"                 ;   7 = Airborne with < 2 G acceleration\n"
		"                 ;   8 = Airborne with < 4 G acceleration\n"
		"Rate:      200   ; Measurement rate (ms)\n"
		"\n"
		"; Tone settings\n"
		"\n"
		"Mode:      2     ; Measurement mode\n"
		"                 ;   0 = Horizontal speed\n"
		"                 ;   1 = Vertical speed\n"
		"                 ;   2 = Glide ratio\n"
		"                 ;   3 = Inverse glide ratio\n"
		"                 ;   4 = Total speed\n"
		"                 ;   5 = Direction to destination\n"
		"                 ;   6 = Distance to destination\n"
		"                 ;   7 = Direction to bearing\n"
		"                 ;   11 = Dive angle\n"
		"Min:       0     ; Lowest pitch value\n"
		"                 ;   cm/s        in Mode 0, 1, or 4\n"
		"                 ;   ratio * 100 in Mode 2 or 3\n"
		"                 ;   degrees     in Mode 11\n"
		"Max:       300   ; Highest pitch value\n"
		"                 ;   cm/s        in Mode 0, 1, or 4\n"
		"                 ;   ratio * 100 in Mode 2 or 3\n"
		"                 ;   degrees     in Mode 11\n"
		"Limits:    1     ; Behaviour when outside bounds\n"
		"                 ;   0 = No tone\n"
		"                 ;   1 = Min/max tone\n"
		"                 ;   2 = Chirp up/down\n"
		"                 ;   3 = Chirp down/up\n"
		"Volume:    6     ; 0 (min) to 8 (max)\n"
		"\n"
		"; Rate settings\n"
		"\n"
		"Mode_2:    9     ; Determines tone rate\n"
		"                 ;   0 = Horizontal speed\n"
		"                 ;   1 = Vertical speed\n"
		"                 ;   2 = Glide ratio\n"
		"                 ;   3 = Inverse glide ratio\n"
		"                 ;   4 = Total speed\n"
		"                 ;   8 = Magnitude of Value 1\n"
		"                 ;   9 = Change in Value 1\n"
		"                 ;   11 = Dive angle\n"
		"Min_Val_2: 300   ; Lowest rate value\n"
		"                 ;   cm/s          when Mode 2 = 0, 1, or 4\n"
		"                 ;   ratio * 100   when Mode 2 = 2 or 3\n"
		"                 ;   percent * 100 when Mode 2 = 9\n"
		"                 ;   degrees       when Mode 2 = 11\n"
		"Max_Val_2: 1500  ; Highest rate value\n"
		"                 ;   cm/s          when Mode 2 = 0, 1, or 4\n"
		"                 ;   ratio * 100   when Mode 2 = 2 or 3\n"
		"                 ;   percent * 100 when Mode 2 = 9\n"
		"                 ;   degrees       when Mode 2 = 11\n"
		"Min_Rate:  100   ; Minimum rate (Hz * 100)\n"
		"Max_Rate:  500   ; Maximum rate (Hz * 100)\n"
		"Flatline:  0     ; Flatline at minimum rate\n"
		"                 ;   0 = No\n"
		"                 ;   1 = Yes\n"
		"\n"
		"; Speech settings\n"
		"\n"
		"Sp_Rate:   0     ; Speech rate (s)\n"
		"                 ;   0 = No speech\n"
		"Sp_Volume: 6     ; 0 (min) to 8 (max)\n"
		"\n"
		"Sp_Mode:   2     ; Speech mode\n"
		"                 ;   0 = Horizontal speed\n"
		"                 ;   1 = Vertical speed\n"
		"                 ;   2 = Glide ratio\n"
		"                 ;   3 = Inverse glide ratio\n"
		"                 ;   4 = Total speed\n"
		"                 ;   5 = Direction to destination\n"
		"                 ;   6 = Distance to destination\n"
		"                 ;   7 = Direction to bearing\n"
		"                 ;   11 = Dive angle\n"
		"                 ;   12 = Altitude above DZ_Elev\n"
		"Sp_Units:  1     ; Speech units\n"
		"                 ;   0 = km/h or m\n"
		"                 ;   1 = mph or feet\n"
		"Sp_Dec:    1     ; Speech precision\n"
		"                 ;   Altitude step in Mode 12\n"
		"                 ;   Decimal places in all other Modes\n"
		"\n"
		"; Thresholds\n"
		"\n"
		"V_Thresh:  1000  ; Minimum vertical speed for tone (cm/s)\n"
		"H_Thresh:  0     ; Minimum horizontal speed for tone (cm/s)\n"
		"\n"
		"; Miscellaneous\n"
		"\n"
		"Use_SAS:   1     ; Use skydiver's airspeed\n"
		"                 ;   0 = No\n"
		"                 ;   1 = Yes\n"
		"TZ_Offset: 0     ; Timezone offset of output files in seconds\n"
		"                 ;   -14400 = UTC-4 (EDT)\n"
		"                 ;   -18000 = UTC-5 (EST, CDT)\n"
		"                 ;   -21600 = UTC-6 (CST, MDT)\n"
		"                 ;   -25200 = UTC-7 (MST, PDT)\n"
		"                 ;   -28800 = UTC-8 (PST)\n"
		"\n"
		"; Initialization\n"
		"\n"
		"Init_Mode: 0     ; When the FlySight is powered on\n"
		"                 ;   0 = Do nothing\n"
		"                 ;   1 = Test speech mode\n"
		"                 ;   2 = Play file\n"
		"Init_File: 0     ; File to be played\n"
		"\n"
		"; Alarm settings\n"
		"\n"
		"; WARNING: GPS measurements depend on very weak signals\n"
		";          received from orbiting satellites. As such, they\n"
		";          are prone to interference, and should NEVER be\n"
		";          relied upon for life saving purposes.\n"
		"\n"
		";          UNDER NO CIRCUMSTANCES SHOULD THESE ALARMS BE\n"
		";          USED TO INDICATE DEPLOYMENT OR BREAKOFF ALTITUDE.\n"
		"\n"
		"; NOTE:    Alarm elevations are given in meters above ground\n"
		";          elevation, which is specified in DZ_Elev.\n"
		"\n"
		"Win_Above:     0 ; Window above each alarm (m)\n"
		"Win_Below:     0 ; Window below each alarm (m)\n"
		"DZ_Elev:       0 ; Ground elevation (m above sea level)\n"
		"\n"
		"Alarm_Elev:    0 ; Alarm elevation (m above ground level)\n"
		"Alarm_Type:    0 ; Alarm type\n"
		"                 ;   0 = No alarm\n"
		"                 ;   1 = Beep\n"
		"                 ;   2 = Chirp up\n"
		"                 ;   3 = Chirp down\n"
		"                 ;   4 = Play file\n"
		"Alarm_File:    0 ; File to be played\n"
		"\n"
		"; Altitude mode settings\n"
		"\n"
		"; WARNING: GPS measurements depend on very weak signals\n"
		";          received from orbiting satellites. As such, they\n"
		";          are prone to interference, and should NEVER be\n"
		";          relied upon for life saving purposes.\n"
		"\n"
		";          UNDER NO CIRCUMSTANCES SHOULD ALTITUDE MODE BE\n"
		";          USED TO INDICATE DEPLOYMENT OR BREAKOFF ALTITUDE.\n"
		"\n"
		"; NOTE:    Altitude is given relative to ground elevation,\n"
		";          which is specified in DZ_Elev. Altitude mode will\n"
		";          not function below 1500 m above ground.\n"
		"\n"
		"Alt_Units:     1 ; Altitude units\n"
		"                 ;   0 = m\n"
		"                 ;   1 = ft\n"
		"Alt_Step:      0 ; Altitude between announcements\n"
		"                 ;   0 = No altitude\n"
		"\n"
		"; Silence windows\n"
		"\n"
		"; NOTE:    Silence windows are given in meters above ground\n"
		";          elevation, which is specified in DZ_Elev. Tones\n"
		";          will be silenced during these windows and only\n"
		";          alarms will be audible.\n"
		"\n"
		"Win_Top:       0 ; Silence window top (m)\n"
		"Win_Bottom:    0 ; Silence window bottom (m)\n"
		"\n"
		"; Navigation settings\n"
		"\n"
		"; Activating navigation features requires the UNIQUE DEVICE ID\n"
		"; of this specific FlySight device to be entered below. This is\n"
		"; a deliberate step to ensure users understand the potential\n"
		"; implications of using navigation features.\n"
		"\n"
		"; BEFORE ENABLING THIS FEATURE, YOU MUST ACKNOWLEDGE THE\n"
		"; FOLLOWING:\n"
		"\n"
		"; 1. NAVIGATION DATA IS FOR SUPPLEMENTARY INFORMATION ONLY. It\n"
		";    should NEVER be your primary source of navigation or\n"
		";    situational awareness.\n"
		"\n"
		"; 2. DO NOT USE THIS FEATURE FOR SAFETY-CRITICAL DECISIONS.\n"
		";    Always prioritize visual confirmation, established safety\n"
		";    procedures, and communication.\n"
		"\n"
		"; 3. Be aware that other users may independently configure\n"
		";    similar navigation targets, potentially leading to\n"
		";    convergent flight paths. This system provides NO collision\n"
		";    avoidance.\n"
		"\n"
		"; 4. You are solely responsible for your flight path and safety.\n"
		"\n"
		"; ENTER YOUR FLYSIGHT'S UNIQUE DEVICE ID BELOW TO ACTIVATE\n"
		"; NAVIGATION FEATURES:\n"
		"\n"
		"Device_ID: 000000000000000000000000\n"
		"\n"
		"Lat:       510442700    ; Latitude (deg * 10,000,000)\n"
		"Lon:       -1140620190  ; Longitude (deg * 10,000,000)\n"
		"Bearing:   0            ; Bearing (deg)\n"
		"End_Nav:   1500         ; Minimum altitude (m)\n"
		"Max_Dist:  10000        ; Maximum distance (m)\n"
		"Min_Angle: 5            ; Minimum angle for direction (deg)\n"
		"\n"
		"; ActiveLook interface\n"
		"\n"
		"AL_ID:    000000 ; ActiveLook device ID\n"
		"AL_Mode:       1 ; ActiveLook mode\n"
		"                     0 = Not active\n"
		"                     1 = Default mode\n"
		"AL_Rate:    1000 ; ActiveLook rate (ms)\n"
		"AltW_Tau:     10 ; Glide smoothing time constant (s)\n"
		"                 ;   Used for altitude at destination\n"
		"                 ;   0 = No smoothing\n"
		"\n"
		"AL_Line:       0 ; ActiveLook line value\n"
		"                 ;   0 = Horizontal speed\n"
		"                 ;   1 = Vertical speed\n"
		"                 ;   2 = Glide ratio\n"
		"                 ;   3 = Inverse glide ratio\n"
		"                 ;   4 = Total speed\n"
		"                 ;   5 = Direction to destination\n"
		"                 ;   6 = Distance to destination\n"
		"                 ;   7 = Direction to bearing\n"
		"                 ;   11 = Dive angle\n"
		"                 ;   12 = Altitude above DZ_Elev\n"
		"                 ;   13 = Course\n"
		"                 ;   14 = Altitude at destination\n"
		"AL_Units:      0 ; ActiveLook units\n"
		"                 ;   0 = km/h or m\n"
		"                 ;   1 = mph or feet\n"
		"AL_Dec:        1 ; ActiveLook precision\n"
		"                 ;   Decimal places\n"
		"\n"
		"AL_Line:       1 ; Vertical speed\n"
		"AL_Units:      0 ; km/h\n"
		"AL_Dec:        1 ; Decimal places\n"
		"\n"
		"AL_Line:       2 ; Glide ratio\n"
		"AL_Units:      0 ; No units\n"
		"AL_Dec:        2 ; Decimal places\n"
		"\n"
		"AL_Line:      13 ; Course\n"
		"AL_Units:      0 ; Degrees\n"
		"AL_Dec:        0 ; Decimal places\n";

static void FS_Config_Defaults(FS_Config_Data_t *c)
{
	c->model             = FS_CONFIG_MODEL_AIRBORNE_2G;
	c->rate              = 200;

	c->mode              = FS_CONFIG_MODE_GLIDE_RATIO;
	c->min               = 0;
	c->max               = 300;
	c->limits            = 1;
	c->volume            = 2;

	c->mode_2            = FS_CONFIG_MODE_CHANGE_IN_VALUE_1;
	c->min_2             = 300;
	c->max_2             = 1500;
	c->min_rate          = FS_CONFIG_RATE_ONE_HZ;
	c->max_rate          = 5 * FS_CONFIG_RATE_ONE_HZ;
	c->flatline          = 0;

	c->sp_rate           = 0;
	c->sp_volume         = 0;
	c->num_speech        = 0;

	c->threshold         = 1000;
	c->hThreshold        = 0;

	c->use_sas           = 1;
	c->tz_offset         = 0;

	c->init_mode         = 0;
	*(c->init_filename) = '\0';

	c->alarm_window_above     = 0;
	c->alarm_window_below     = 0;
	c->dz_elev           = 0;

	c->num_alarms        = 0;

	c->alt_units         = FS_CONFIG_UNITS_FEET;
	c->alt_step          = 0;

	c->num_windows       = 0;

	c->enable_audio       = 1;
	c->enable_logging     = 1;
	c->enable_vbat        = 1;
	c->enable_mic         = 1;
	c->enable_imu         = 1;
	c->enable_gnss        = 1;
	c->enable_baro        = 1;
	c->enable_hum         = 1;
	c->enable_mag         = 1;
	c->ble_tx_power       = 25;
	c->enable_raw         = 1;
	c->cold_start         = 0;

	c->baro_odr           = 2;
	c->hum_odr            = 1;
	c->mag_odr            = 0;
	c->accel_odr          = 1;
	c->accel_fs           = 1;
	c->gyro_odr           = 1;
	c->gyro_fs            = 3;

	c->lat                = 0;
	c->lon                = 0;
	c->bearing            = 0;
	c->end_nav            = 0;
	c->max_dist           = 10000;
	c->min_angle          = 5;

	*(c->al_id) = '\0';
	c->al_mode            = 1;
	c->al_rate            = 1000;
	c->altw_tau           = 10;
	c->num_al_lines       = 0;

	// IMPORTANT: Navigation disabled by default
	c->enable_nav         = 0;
}

void FS_Config_Init(void)
{
	FS_Config_Defaults(&config);
}

static void FS_Config_WriteHex_32(char *result, const uint32_t *data, uint32_t count)
{
	uint32_t i;

	for (i = 0; i < count; ++i)
	{
		sprintf(result + 8 * i, "%08lx", data[i]);
	}
}

/* Copies [text] into a setting of [size] characters, cut to what it keeps, and terminated */
static void FS_Config_CopyText(char *dest, const char *text, size_t size)
{
	strncpy(dest, text, size - 1);
	dest[size - 1] = '\0';
}

/*
 * Makes room in a list for one more item of the source of [flags], and says whether there is.
 *
 * The first item a source gives restarts the list. An application always replaces the list of
 * the files. A file restarts it only when there is room left in it, as config.txt has always
 * been read: a list config.txt filled stays.
 */
static bool FS_Config_ListAdd(uint8_t *count, uint8_t max, uint8_t *flags, uint8_t flag, bool strict)
{
	if (strict && !(*flags & flag))
	{
		*count = 0;
		*flags |= flag;
	}

	if (*count >= max) return false;

	if (!(*flags & flag))
	{
		*count = 0;
		*flags |= flag;
	}

	++(*count);
	return true;
}

/*
 * Applies one line of config.txt ("Name: value ; comment") to the configuration.
 *
 * [flags] holds the lists the source of the line has started (FS_Config_ListAdd). An attribute
 * of a list item (Alarm_Type, Sp_Units...) applies to the last item of the list, and is ignored
 * when the list is empty; with [strict], only to an item that same source gave.
 *
 * Returns FS_CONFIG_OK when the line names a setting and gives it a value it accepts. A blank line
 * or a comment is FS_CONFIG_ERR, which a file ignores. [strict] is for an application: a number
 * has to be written as one ("Rate: 5x" is refused instead of being read as 5), and its lists
 * replace those of the files.
 */
static FS_Config_Result_t FS_Config_ApplyLine(FS_Config_Data_t *c, char *buffer, uint8_t *flags, bool strict)
{
	size_t  len;

	char    *name;
	char    *result;
	char    *end;
	int32_t val;

	bool    number;
	bool    known = false;
	bool    accepted = false;

	len = strcspn(buffer, ";");
	buffer[len] = '\0';

	name = strtok(buffer, " \r\n\t:");
	if (name == 0) return FS_CONFIG_ERR;

	result = strtok(0, " \r\n\t:");
	if (result == 0) return FS_CONFIG_ERR;

	val = strtol(result, &end, 10);
	number = !strict || (*end == '\0');

	#define HANDLE_VALUE(s,w,r,t) \
		if (!strcmp(name, (s))) { known = true; if (number && (t)) { (w) = (r); accepted = true; } }

	HANDLE_VALUE("Model",     c->model,            val, val >= 0 && val <= 8);
	HANDLE_VALUE("Rate",      c->rate,             val, val >= 40 && val <= 1000);
	HANDLE_VALUE("Mode",      c->mode,             val, (val >= 0 && val <= 7) || (val == 11));
	HANDLE_VALUE("Min",       c->min,              val, TRUE);
	HANDLE_VALUE("Max",       c->max,              val, TRUE);
	HANDLE_VALUE("Limits",    c->limits,           val, val >= 0 && val <= 3);
	HANDLE_VALUE("Volume",    c->volume,           8 - val, val >= 0 && val <= 8);
	HANDLE_VALUE("Mode_2",    c->mode_2,           val, (val >= 0 && val <= 9) || (val == 11));
	HANDLE_VALUE("Min_Val_2", c->min_2,            val, TRUE);
	HANDLE_VALUE("Max_Val_2", c->max_2,            val, TRUE);
	HANDLE_VALUE("Min_Rate",  c->min_rate,         val * FS_CONFIG_RATE_ONE_HZ / 100, val >= 0);
	HANDLE_VALUE("Max_Rate",  c->max_rate,         val * FS_CONFIG_RATE_ONE_HZ / 100, val >= 0);
	HANDLE_VALUE("Flatline",  c->flatline,         val, val == 0 || val == 1);
	HANDLE_VALUE("Sp_Rate",   c->sp_rate,          val * 1000, val >= 0 && val <= 32);
	HANDLE_VALUE("Sp_Volume", c->sp_volume,        8 - val, val >= 0 && val <= 8);
	HANDLE_VALUE("V_Thresh",  c->threshold,        val, TRUE);
	HANDLE_VALUE("H_Thresh",  c->hThreshold,       val, TRUE);
	HANDLE_VALUE("Use_SAS",   c->use_sas,          val, val == 0 || val == 1);
	HANDLE_VALUE("Window",    c->alarm_window_above,     val * 1000, TRUE);
	HANDLE_VALUE("Window",    c->alarm_window_below,     val * 1000, TRUE);
	HANDLE_VALUE("Win_Above", c->alarm_window_above,     val * 1000, TRUE);
	HANDLE_VALUE("Win_Below", c->alarm_window_below,     val * 1000, TRUE);
	HANDLE_VALUE("DZ_Elev",   c->dz_elev,          val * 1000, TRUE);
	HANDLE_VALUE("TZ_Offset", c->tz_offset,        val, TRUE);
	HANDLE_VALUE("Init_Mode", c->init_mode,        val, val >= 0 && val <= 2);
	HANDLE_VALUE("Alt_Units", c->alt_units,        val, val >= 0 && val <= 1);
	HANDLE_VALUE("Alt_Step",  c->alt_step,         val, val >= 0);

	HANDLE_VALUE("Enable_Audio",   c->enable_audio,       val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Logging", c->enable_logging,     val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Vbat",    c->enable_vbat,        val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Mic",     c->enable_mic,         val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Imu",     c->enable_imu,         val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Gnss",    c->enable_gnss,        val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Baro",    c->enable_baro,        val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Hum",     c->enable_hum,         val, val == 0 || val == 1);
	HANDLE_VALUE("Enable_Mag",     c->enable_mag,         val, val == 0 || val == 1);
	HANDLE_VALUE("Ble_Tx_Power",   c->ble_tx_power,       val, val >= 0 && val <= 31);
	HANDLE_VALUE("Enable_Raw",     c->enable_raw,         val, val == 0 || val == 1);
	HANDLE_VALUE("Cold_Start",     c->cold_start,         val, val == 0 || val == 1);

	HANDLE_VALUE("Baro_ODR",  c->baro_odr,         val, val >= 0 && val <= 7);
	HANDLE_VALUE("Hum_ODR",   c->hum_odr,          val, val >= 0 && val <= 3);
	HANDLE_VALUE("Mag_ODR",   c->mag_odr,          val, val >= 0 && val <= 3);
	HANDLE_VALUE("Accel_ODR", c->accel_odr,        val, val >= 0 && val <= 11);
	HANDLE_VALUE("Accel_FS",  c->accel_fs,         val, val >= 0 && val <= 3);
	HANDLE_VALUE("Gyro_ODR",  c->gyro_odr,         val, val >= 0 && val <= 10);
	HANDLE_VALUE("Gyro_FS",   c->gyro_fs,          val, val >= 0 && val <= 3);

	HANDLE_VALUE("Lat",       c->lat,              val, val >= -900000000 && val <= 900000000);
	HANDLE_VALUE("Lon",       c->lon,              val, val >= -1800000000 && val <= 1800000000);
	HANDLE_VALUE("Bearing",   c->bearing,          val, val >= 0 && val <= 360);
	HANDLE_VALUE("End_Nav",   c->end_nav,          val * 1000, TRUE);
	HANDLE_VALUE("Max_Dist",  c->max_dist,         val, val >= 0 && val <= 10000);
	HANDLE_VALUE("Min_Angle", c->min_angle,        val, val >= 0 && val <= 360);

	HANDLE_VALUE("AL_Mode",   c->al_mode,          val, val >= 0 && val <= 1);
	HANDLE_VALUE("AL_Rate",   c->al_rate,          val, val >= 100);
	HANDLE_VALUE("AltW_Tau",  c->altw_tau,         val, val >= 0);

	#undef HANDLE_VALUE

	if (!strcmp(name, "Init_File"))
	{
		known = accepted = true;
		FS_Config_CopyText(c->init_filename, result, sizeof(c->init_filename));
	}

	if (!strcmp(name, "Alarm_Elev"))
	{
		known = true;
		if (number && FS_Config_ListAdd(&c->num_alarms, FS_CONFIG_MAX_ALARMS, flags, CONFIG_FIRST_ALARM, strict))
		{
			c->alarms[c->num_alarms - 1].elev = val * 1000;
			c->alarms[c->num_alarms - 1].type = 0;
			c->alarms[c->num_alarms - 1].filename[0] = '\0';
			accepted = true;
		}
	}
	if (!strcmp(name, "Alarm_Type"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_ALARM)) && c->num_alarms > 0)
		{
			c->alarms[c->num_alarms - 1].type = val;
			accepted = true;
		}
	}
	if (!strcmp(name, "Alarm_File"))
	{
		known = true;
		if ((!strict || (*flags & CONFIG_FIRST_ALARM)) && c->num_alarms > 0)
		{
			FS_Config_CopyText(c->alarms[c->num_alarms - 1].filename, result,
					sizeof(c->alarms[c->num_alarms - 1].filename));
			accepted = true;
		}
	}

	if (!strcmp(name, "Win_Top"))
	{
		known = true;
		if (number && FS_Config_ListAdd(&c->num_windows, FS_CONFIG_MAX_WINDOWS, flags, CONFIG_FIRST_WINDOW, strict))
		{
			c->windows[c->num_windows - 1].top = val * 1000;
			accepted = true;
		}
	}
	if (!strcmp(name, "Win_Bottom"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_WINDOW)) && c->num_windows > 0)
		{
			c->windows[c->num_windows - 1].bottom = val * 1000;
			accepted = true;
		}
	}

	if (!strcmp(name, "Sp_Mode"))
	{
		known = true;
		if (number && FS_Config_ListAdd(&c->num_speech, FS_CONFIG_MAX_SPEECH, flags, CONFIG_FIRST_SPEECH, strict))
		{
			c->speech[c->num_speech - 1].mode = val;
			c->speech[c->num_speech - 1].units = FS_CONFIG_UNITS_MPH;
			c->speech[c->num_speech - 1].decimals = 1;
			accepted = true;
		}
	}
	if (!strcmp(name, "Sp_Units"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_SPEECH)) && c->num_speech > 0)
		{
			c->speech[c->num_speech - 1].units = val;
			accepted = true;
		}
	}
	if (!strcmp(name, "Sp_Dec"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_SPEECH)) && c->num_speech > 0)
		{
			c->speech[c->num_speech - 1].decimals = val;
			accepted = true;
		}
	}

	if (!strcmp(name, "AL_Line"))
	{
		known = true;
		if (number && FS_Config_ListAdd(&c->num_al_lines, FS_CONFIG_MAX_AL_LINES, flags, CONFIG_FIRST_AL_LINE, strict))
		{
			c->al_lines[c->num_al_lines - 1].mode = val;
			c->al_lines[c->num_al_lines - 1].units = FS_UNIT_SYSTEM_IMPERIAL;
			c->al_lines[c->num_al_lines - 1].decimals = 1;
			accepted = true;
		}
	}
	if (!strcmp(name, "AL_Units"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_AL_LINE)) && c->num_al_lines > 0)
		{
			c->al_lines[c->num_al_lines - 1].units = val;
			accepted = true;
		}
	}
	if (!strcmp(name, "AL_Dec"))
	{
		known = true;
		if (number && (!strict || (*flags & CONFIG_FIRST_AL_LINE)) && c->num_al_lines > 0)
		{
			c->al_lines[c->num_al_lines - 1].decimals = val;
			accepted = true;
		}
	}

	if (!strcmp(name, "AL_ID"))
	{
		// Six characters, as the name of the glasses has them: no room is left for a terminator
		known = accepted = true;
		strncpy(c->al_id, result, sizeof(c->al_id));
	}

	// Compare config Device_ID with actual hardware device ID.
	// If it matches, enable navigation.
	if (!strcmp(name, "Device_ID"))
	{
		// Build 24-hex-digit string from the hardware ID
		const uint32_t *hwId = FS_State_Get()->device_id; // 3 x 32-bit
		char hwIdString[25];  // 24 hex digits + null
		FS_Config_WriteHex_32(hwIdString, hwId, 3);

		known = true;
		if (!strcmp(result, hwIdString))
		{
			c->enable_nav = 1;
			accepted = true;
		}
	}

	return (known && accepted) ? FS_CONFIG_OK : FS_CONFIG_ERR;
}

FS_Config_Result_t FS_Config_Read(const char *filename)
{
	char    buffer[100];
	uint8_t flags = 0;

	if (f_open(&configFile, filename, FA_READ) != FR_OK)
		return FS_CONFIG_ERR;

	while (!f_eof(&configFile))
	{
		f_gets(buffer, sizeof(buffer), &configFile);
		FS_Config_ApplyLine(&config, buffer, &flags, false);
	}

	f_close(&configFile);

	return FS_CONFIG_OK;
}

FS_Config_Result_t FS_Config_Write(const char *filename)
{
	FRESULT res;

	res = f_open(&configFile, filename, FA_WRITE|FA_CREATE_ALWAYS);
	if (res != FR_OK) return FS_CONFIG_ERR;

	f_puts(defaultConfig, &configFile);

	f_close(&configFile);

	return FS_CONFIG_OK;
}

const FS_Config_Data_t *FS_Config_Get(void)
{
	return &config;
}

void FS_Config_Save(void)
{
	savedConfig = config;
}

void FS_Config_Restore(void)
{
	config = savedConfig;
}

void FS_Config_BeginParams(void)
{
	FS_Config_Defaults(&appConfig);
	paramFlags = 0;
}

FS_Config_Result_t FS_Config_SetParam(const char *line)
{
	char   buffer[FS_CONFIG_LINE_MAX_LEN + 1];
	size_t len = strlen(line);

	if (len > FS_CONFIG_LINE_MAX_LEN) return FS_CONFIG_ERR;
	memcpy(buffer, line, len + 1);

	return FS_Config_ApplyLine(&appConfig, buffer, &paramFlags, true);
}

void FS_Config_ApplyParams(void)
{
	config = appConfig;

	// A list given from now on replaces the one given before
	paramFlags = 0;
}

/* The value of Min_Rate or Max_Rate that gives [rate] (Hz * 100 into FS_CONFIG_RATE_ONE_HZ) */
static int32_t FS_Config_RateValue(int32_t rate)
{
	return (rate * 100 + FS_CONFIG_RATE_ONE_HZ - 1) / FS_CONFIG_RATE_ONE_HZ;
}

bool FS_Config_GetParam(uint16_t index, char *line, size_t size)
{
	const FS_Config_Data_t *c = &appConfig;
	uint16_t n = 0;
	uint8_t  i;

	#define PARAM_VALUE(s,v) \
		if (n++ == index) { snprintf(line, size, "%s %ld", (s), (long) (v)); return true; }
	#define PARAM_TEXT(s,t) \
		if (((t)[0] != '\0') && (n++ == index)) { snprintf(line, size, "%s %.*s", (s), (int) sizeof(t), (t)); return true; }

	PARAM_VALUE("Model",     c->model);
	PARAM_VALUE("Rate",      c->rate);
	PARAM_VALUE("Mode",      c->mode);
	PARAM_VALUE("Min",       c->min);
	PARAM_VALUE("Max",       c->max);
	PARAM_VALUE("Limits",    c->limits);
	PARAM_VALUE("Volume",    8 - c->volume);
	PARAM_VALUE("Mode_2",    c->mode_2);
	PARAM_VALUE("Min_Val_2", c->min_2);
	PARAM_VALUE("Max_Val_2", c->max_2);
	PARAM_VALUE("Min_Rate",  FS_Config_RateValue(c->min_rate));
	PARAM_VALUE("Max_Rate",  FS_Config_RateValue(c->max_rate));
	PARAM_VALUE("Flatline",  c->flatline);
	PARAM_VALUE("Sp_Rate",   c->sp_rate / 1000);
	PARAM_VALUE("Sp_Volume", 8 - c->sp_volume);

	for (i = 0; i < c->num_speech; ++i)
	{
		PARAM_VALUE("Sp_Mode",  c->speech[i].mode);
		PARAM_VALUE("Sp_Units", c->speech[i].units);
		PARAM_VALUE("Sp_Dec",   c->speech[i].decimals);
	}

	PARAM_VALUE("V_Thresh",  c->threshold);
	PARAM_VALUE("H_Thresh",  c->hThreshold);
	PARAM_VALUE("Use_SAS",   c->use_sas);
	PARAM_VALUE("TZ_Offset", c->tz_offset);
	PARAM_VALUE("Init_Mode", c->init_mode);
	PARAM_TEXT("Init_File", c->init_filename);
	PARAM_VALUE("Win_Above", c->alarm_window_above / 1000);
	PARAM_VALUE("Win_Below", c->alarm_window_below / 1000);
	PARAM_VALUE("DZ_Elev",   c->dz_elev / 1000);

	for (i = 0; i < c->num_alarms; ++i)
	{
		PARAM_VALUE("Alarm_Elev", c->alarms[i].elev / 1000);
		PARAM_VALUE("Alarm_Type", c->alarms[i].type);
		PARAM_TEXT("Alarm_File", c->alarms[i].filename);
	}

	PARAM_VALUE("Alt_Units", c->alt_units);
	PARAM_VALUE("Alt_Step",  c->alt_step);

	for (i = 0; i < c->num_windows; ++i)
	{
		PARAM_VALUE("Win_Top",    c->windows[i].top / 1000);
		PARAM_VALUE("Win_Bottom", c->windows[i].bottom / 1000);
	}

	PARAM_VALUE("Enable_Audio",   c->enable_audio);
	PARAM_VALUE("Enable_Logging", c->enable_logging);
	PARAM_VALUE("Enable_Vbat",    c->enable_vbat);
	PARAM_VALUE("Enable_Mic",     c->enable_mic);
	PARAM_VALUE("Enable_Imu",     c->enable_imu);
	PARAM_VALUE("Enable_Gnss",    c->enable_gnss);
	PARAM_VALUE("Enable_Baro",    c->enable_baro);
	PARAM_VALUE("Enable_Hum",     c->enable_hum);
	PARAM_VALUE("Enable_Mag",     c->enable_mag);
	PARAM_VALUE("Ble_Tx_Power",   c->ble_tx_power);
	PARAM_VALUE("Enable_Raw",     c->enable_raw);
	PARAM_VALUE("Cold_Start",     c->cold_start);

	PARAM_VALUE("Baro_ODR",  c->baro_odr);
	PARAM_VALUE("Hum_ODR",   c->hum_odr);
	PARAM_VALUE("Mag_ODR",   c->mag_odr);
	PARAM_VALUE("Accel_ODR", c->accel_odr);
	PARAM_VALUE("Accel_FS",  c->accel_fs);
	PARAM_VALUE("Gyro_ODR",  c->gyro_odr);
	PARAM_VALUE("Gyro_FS",   c->gyro_fs);

	// Navigation is on when the Device_ID given is the one of this FlySight
	if (c->enable_nav && (n++ == index))
	{
		char id[25];
		FS_Config_WriteHex_32(id, FS_State_Get()->device_id, 3);
		snprintf(line, size, "Device_ID %s", id);
		return true;
	}

	PARAM_VALUE("Lat",       c->lat);
	PARAM_VALUE("Lon",       c->lon);
	PARAM_VALUE("Bearing",   c->bearing);
	PARAM_VALUE("End_Nav",   c->end_nav / 1000);
	PARAM_VALUE("Max_Dist",  c->max_dist);
	PARAM_VALUE("Min_Angle", c->min_angle);

	PARAM_TEXT("AL_ID",     c->al_id);
	PARAM_VALUE("AL_Mode",   c->al_mode);
	PARAM_VALUE("AL_Rate",   c->al_rate);
	PARAM_VALUE("AltW_Tau",  c->altw_tau);

	for (i = 0; i < c->num_al_lines; ++i)
	{
		PARAM_VALUE("AL_Line",  c->al_lines[i].mode);
		PARAM_VALUE("AL_Units", c->al_lines[i].units);
		PARAM_VALUE("AL_Dec",   c->al_lines[i].decimals);
	}

	#undef PARAM_VALUE
	#undef PARAM_TEXT

	return false;
}

bool FS_Config_ParamIs(const char *line, const char *name)
{
	size_t len = strlen(name);

	return !strncmp(line, name, len) && (line[len] == ' ');
}

bool FS_Config_IsParam(const char *name)
{
	char     line[FS_CONFIG_LINE_MAX_LEN + 1];
	uint16_t index;
	size_t   i;

	for (i = 0; i < sizeof(optionalParams) / sizeof(optionalParams[0]); ++i)
	{
		if (!strcmp(name, optionalParams[i])) return true;
	}

	for (index = 0; FS_Config_GetParam(index, line, sizeof(line)); ++index)
	{
		if (FS_Config_ParamIs(line, name)) return true;
	}

	return false;
}
