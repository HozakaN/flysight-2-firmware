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

#include <string.h>

#include "app_arm_history.h"

// A ring: [newest] is the last arm recorded, [count] arms are kept
static FS_AppArm_Entry_t entries[FS_APP_ARM_HISTORY_LEN];
static uint8_t  newest;
static uint8_t  count;
static uint16_t last_number;

bool FS_AppArmHistory_IsValidId(const uint8_t *id, uint8_t len)
{
    uint8_t i;

    if (len > FS_APP_ARM_ID_MAX_LEN) {
        return false;
    }
    for (i = 0; i < len; ++i) {
        if ((id[i] < 0x20) || (id[i] > 0x7E)) {
            return false;
        }
    }
    return true;
}

void FS_AppArmHistory_Clear(void)
{
    newest = 0;
    count = 0;
    last_number = 0;
}

uint16_t FS_AppArmHistory_Arm(const char *id, uint8_t len)
{
    FS_AppArm_Entry_t *entry;

    if (len > FS_APP_ARM_ID_MAX_LEN) {
        len = FS_APP_ARM_ID_MAX_LEN;
    }

    // An arm that still runs is not ended by another one: APP mode arms from disarmed only
    newest = (uint8_t) ((newest + 1) % FS_APP_ARM_HISTORY_LEN);
    if (count < FS_APP_ARM_HISTORY_LEN) {
        ++count;
    }

    entry = &entries[newest];
    entry->number = ++last_number;
    entry->state = FS_APP_ARM_STATE_ARMED;
    entry->id_len = len;
    memcpy(entry->id, id, len);

    return entry->number;
}

void FS_AppArmHistory_End(FS_AppArm_State_t state)
{
    if ((count > 0) && (entries[newest].state == FS_APP_ARM_STATE_ARMED)) {
        entries[newest].state = (uint8_t) state;
    }
}

uint8_t FS_AppArmHistory_Count(void)
{
    return count;
}

const FS_AppArm_Entry_t *FS_AppArmHistory_Get(uint8_t index)
{
    if (index >= count) {
        return NULL;
    }
    return &entries[(newest + FS_APP_ARM_HISTORY_LEN - index) % FS_APP_ARM_HISTORY_LEN];
}

uint16_t FS_AppArmHistory_Encode(uint8_t *buffer, uint16_t size)
{
    const FS_AppArm_Entry_t *entry;
    uint16_t len = 0;
    uint8_t index;

    for (index = 0; (entry = FS_AppArmHistory_Get(index)) != NULL; ++index) {
        if (len + FS_APP_ARM_ENTRY_HEADER_LEN + entry->id_len > size) {
            break;
        }
        buffer[len++] = (uint8_t) (entry->number & 0xFF);
        buffer[len++] = (uint8_t) (entry->number >> 8);
        buffer[len++] = entry->state;
        buffer[len++] = entry->id_len;
        memcpy(&buffer[len], entry->id, entry->id_len);
        len += entry->id_len;
    }
    return len;
}
