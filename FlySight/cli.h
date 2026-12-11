/***************************************************************************
**                                                                        **
**  FlySight 2 firmware                                                   **
**  Copyright 2024 Bionic Avionics Inc.                                   **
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

#ifndef CLI_H_
#define CLI_H_

#include <stdint.h>

void FS_CLI_Init(void);
void FS_CLI_DeInit(void);

/* Room left in the receive ring, in bytes: the CDC interface takes the next USB packet only when
 * a whole one fits, so that the host waits instead of bytes being dropped */
uint32_t FS_CLI_RxSpace(void);

/* Called from CDC receive callback (USB interrupt context) */
void FS_CLI_RxCallback(const uint8_t *data, uint32_t len);

/* Called from the CDC SET_CONTROL_LINE_STATE request (USB interrupt context): bit 0 is DTR, which
 * the host drops when it closes the port */
void FS_CLI_LineStateCallback(uint16_t line_state);

#endif /* CLI_H_ */
