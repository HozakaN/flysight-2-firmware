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

#ifndef REPLAY_H_
#define REPLAY_H_

#include <stdbool.h>

/*
 * The replay of a track folder (Docs/ble.md, "Replay"). When the microSD card holds a complete
 * track folder under /REPLAY, an active session (Active mode, or APP mode armed) takes the values
 * of its sensors and of its GNSS receiver from the files instead of the real ones, which stay
 * powered and running: the drivers drop what they measure while FS_Replay_IsActive() is true, and
 * replay.c hands them the values of the files.
 */

// At the start of an active session, once the log is open: finds the folder and starts the replay
void FS_Replay_Start(void);
// At the end of an active session, before the log is closed
void FS_Replay_Stop(void);
// True while a session runs on a replay: the values measured are dropped. Read in interrupts.
bool FS_Replay_IsActive(void);

#endif /* REPLAY_H_ */
