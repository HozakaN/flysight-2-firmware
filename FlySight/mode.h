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

#ifndef MODE_H_
#define MODE_H_

#include <stdbool.h>

typedef enum
{
	FS_MODE_EVENT_BUTTON_PRESSED,
	FS_MODE_EVENT_BUTTON_RELEASED,
	FS_MODE_EVENT_TIMER,
	FS_MODE_EVENT_VBUS_HIGH,
	FS_MODE_EVENT_VBUS_LOW,
	FS_MODE_EVENT_FORCE_UPDATE,
	FS_MODE_EVENT_REQUEST_STATE,
	FS_MODE_EVENT_TERMINAL_ACTION,
	FS_MODE_EVENT_USB_TERMINAL_ACTION,
	// The events of APP mode stay last (FS_Mode_Update)
	FS_MODE_EVENT_APP_ENTER,
	FS_MODE_EVENT_APP_ARM,
	FS_MODE_EVENT_APP_DISARM,
	FS_MODE_EVENT_APP_EXIT
} FS_Mode_Event_t;

typedef enum
{
	FS_MODE_STATE_SLEEP,
	FS_MODE_STATE_ACTIVE,
	FS_MODE_STATE_CONFIG,
	FS_MODE_STATE_USB,
	FS_MODE_STATE_PAIRING,
	FS_MODE_STATE_START,
	FS_MODE_STATE_APP,
	FS_MODE_STATE_APP_ARMED,

	// Number of modes
	FS_MODE_STATE_COUNT
} FS_Mode_State_t;

typedef enum
{
	FS_MODE_REQUEST_ACCEPTED,
	FS_MODE_REQUEST_INVALID,
	FS_MODE_REQUEST_BUSY,
	FS_MODE_REQUEST_NOT_ALLOWED
} FS_Mode_RequestResult_t;

typedef enum
{
	FS_TERMINAL_ACTION_NONE,
	FS_TERMINAL_ACTION_RESET,
	FS_TERMINAL_ACTION_INSTALL_UPLOADED_FIRMWARE,

	FS_TERMINAL_ACTION_COUNT
} FS_TerminalAction_t;

void FS_Mode_Init(void);
void FS_Mode_PushQueue(FS_Mode_Event_t event);
FS_Mode_State_t FS_Mode_State(void);
FS_Mode_RequestResult_t FS_Mode_RequestState(FS_Mode_State_t target_state);
FS_Mode_RequestResult_t FS_Mode_RequestTerminalAction(FS_TerminalAction_t action);
/* A reset or a firmware install asked over the USB CLI (fast_usb mode, CDC only). Accepted in USB
 * mode only, where the requests of BLE are refused: the mode task leaves USB mode, then resets. */
FS_Mode_RequestResult_t FS_Mode_RequestUsbTerminalAction(FS_TerminalAction_t action);

/* A request of an application to change APP mode (FS_MODE_EVENT_APP_*). Accepted when the
 * FlySight is in the mode the request starts from; the mode task then makes the change, and
 * DS_Mode tells the application. BUSY while a request already accepted waits for the mode task. */
FS_Mode_RequestResult_t FS_Mode_RequestApp(FS_Mode_Event_t event);
/* Whether the FlySight is in APP mode, armed or not: the requests of DS_Control_Point other than
 * those of APP mode are refused there, APP mode being left with DS_CMD_REQUEST_APP_MODE_OFF only */
bool FS_Mode_InApp(void);
/* Whether an application may give or read settings now: in APP mode, armed or not, with no request waiting */
bool FS_Mode_AppSettingsOpen(void);
/* The application's link has ended: a disarmed APP mode ends with it, an armed one goes on */
void FS_Mode_AppDisconnected(void);

#endif /* MODE_H_ */
