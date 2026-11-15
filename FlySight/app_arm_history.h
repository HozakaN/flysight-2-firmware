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

#ifndef APP_ARM_HISTORY_H_
#define APP_ARM_HISTORY_H_

#include <stdbool.h>
#include <stdint.h>

/*
 * The history of the arms of APP mode (Docs/ble.md, "APP Mode"): who armed the FlySight, and how
 * each arm stands or ended, so that an application that reconnects can tell its own jump from the
 * jump of another application.
 *
 * The id of an arm is chosen by the application that arms: printable ASCII (0x20 to 0x7E), 0 to
 * 19 bytes, no terminator; empty when the application gives none. The history keeps the last
 * FS_APP_ARM_HISTORY_LEN arms in RAM: it outlives a lost link, a disarm and the end of APP mode,
 * and a reset or a power off clears it.
 *
 * This module has no dependency on the HAL, so that it is built and tested on the host.
 */

/* An id fills what a write to DS_Control_Point leaves after the opcode */
#define FS_APP_ARM_ID_MAX_LEN   19
/* The last arms kept, newest first */
#define FS_APP_ARM_HISTORY_LEN  8

/* An arm on the wire: [number, uint16 LE] [state] [id length] [id] */
#define FS_APP_ARM_ENTRY_HEADER_LEN   4
#define FS_APP_ARM_ENTRY_MAX_BYTES    (FS_APP_ARM_ENTRY_HEADER_LEN + FS_APP_ARM_ID_MAX_LEN)
#define FS_APP_ARM_HISTORY_MAX_BYTES  (FS_APP_ARM_HISTORY_LEN * FS_APP_ARM_ENTRY_MAX_BYTES)

/* How an arm stands or ended. Only the newest arm can be ARMED: it is the arm that runs now. */
typedef enum
{
    FS_APP_ARM_STATE_ARMED    = 0x01,   // Runs now
    FS_APP_ARM_STATE_DISARMED = 0x02,   // Ended by DS_CMD_APP_DISARM
    FS_APP_ARM_STATE_BUTTON   = 0x03    // Ended by the button, held as in active mode
} FS_AppArm_State_t;

typedef struct
{
    uint16_t number;                    // Arms since the FlySight started: 1 for the first
    uint8_t  state;                     // FS_AppArm_State_t
    uint8_t  id_len;
    char     id[FS_APP_ARM_ID_MAX_LEN]; // No terminator
} FS_AppArm_Entry_t;

/* Whether [len] bytes at [id] make an id: 0 to FS_APP_ARM_ID_MAX_LEN printable ASCII bytes */
bool FS_AppArmHistory_IsValidId(const uint8_t *id, uint8_t len);

/* Forgets every arm, and numbers the next one 1 */
void FS_AppArmHistory_Clear(void);
/* Records a new arm, ARMED, with its id (checked with FS_AppArmHistory_IsValidId); the oldest
 * arm is forgotten when the history is full. Returns its number. */
uint16_t FS_AppArmHistory_Arm(const char *id, uint8_t len);
/* Records how the arm that runs now ended; nothing when none runs */
void FS_AppArmHistory_End(FS_AppArm_State_t state);

/* The number of arms kept, 0 to FS_APP_ARM_HISTORY_LEN */
uint8_t FS_AppArmHistory_Count(void);
/* An arm kept, 0 being the newest; NULL past the last one */
const FS_AppArm_Entry_t *FS_AppArmHistory_Get(uint8_t index);

/* Writes the arms kept, newest first, as they go on the wire, and returns the number of bytes
 * written: nothing past [size], and never half an arm */
uint16_t FS_AppArmHistory_Encode(uint8_t *buffer, uint16_t size);

#endif /* APP_ARM_HISTORY_H_ */
