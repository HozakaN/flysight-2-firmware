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

#ifndef APP_MODE_H_
#define APP_MODE_H_

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

/*
 * APP mode: an application connected over BLE runs the FlySight with its own settings, without
 * writing config.txt (Docs/ble.md, "APP mode").
 *
 * The application builds a configuration from the initial one of the firmware (FS_Config_Init):
 * no file is read, and each setting it gives goes on top of it, in memory. Settings can be given
 * armed or not; they are applied when APP mode is armed: armed, the FlySight runs as in active
 * mode with that configuration, and a setting given then waits for the next arming. When APP mode
 * ends, the configuration is put back as it was: nothing the application set outlives it.
 */

/* Enters APP mode, disarmed */
void FS_AppMode_Init(void);
/* Leaves APP mode, armed or not */
void FS_AppMode_DeInit(void);

/* Applies the settings given until now, and starts active mode with them; the arm goes in the
 * history of the arms (app_arm_history.h) with the id given by FS_AppMode_SetArmId */
void FS_AppMode_Arm(void);
/* The id of who arms next, checked with FS_AppArmHistory_IsValidId: given when DS_CMD_APP_ARM is
 * accepted, used by the FS_AppMode_Arm that follows, empty for an arm that gives none */
void FS_AppMode_SetArmId(const char *id, uint8_t len);
/* Stops active mode */
void FS_AppMode_Disarm(void);

/* Takes a setting of the application (FS_Config_SetParam), for the next arming */
FS_Config_Result_t FS_AppMode_SetParam(const char *line);

#endif /* APP_MODE_H_ */
