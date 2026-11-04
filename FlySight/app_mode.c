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

#include "main.h"
#include "active_mode.h"
#include "app_common.h"
#include "app_mode.h"
#include "config.h"
#include "led.h"
#include "log.h"

static bool armed;

static void FS_AppMode_ShowDisarmed(void)
{
	FS_LED_SetColour(FS_LED_ORANGE);
	FS_LED_Pulse();
}

void FS_AppMode_Init(void)
{
	/* The configuration of the application starts from the initial one of the firmware, without
	 * any file */
	FS_Config_Save();
	FS_Config_BeginParams();
	armed = false;

	FS_AppMode_ShowDisarmed();
}

void FS_AppMode_DeInit(void)
{
	if (armed)
	{
		FS_ActiveMode_DeInit();
		armed = false;
	}

	FS_LED_Off();

	/* Nothing the application set outlives APP mode */
	FS_Config_Restore();
}

void FS_AppMode_Arm(void)
{
	char     line[FS_CONFIG_LINE_MAX_LEN + 1];
	uint16_t index;

	FS_LED_Off();

	/* The settings given until now, armed or not, are the ones the FlySight runs with */
	FS_Config_ApplyParams();
	FS_ActiveMode_InitWithConfig();
	armed = true;

	/* The configuration of the session, in its log */
	FS_Log_WriteEvent("APP mode: configuration of the application");
	for (index = 0; FS_Config_GetParam(index, line, sizeof(line)); ++index)
	{
		FS_Log_WriteEvent("APP setting: %s", line);
	}
}

void FS_AppMode_Disarm(void)
{
	FS_ActiveMode_DeInit();
	armed = false;

	FS_AppMode_ShowDisarmed();
}

FS_Config_Result_t FS_AppMode_SetParam(const char *line)
{
	return FS_Config_SetParam(line);
}
