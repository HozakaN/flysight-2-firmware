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

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#include "main.h"
#include "cli.h"
#include "app_ble.h"
#include "app_common.h"
#include "ff.h"
#include "mode.h"
#include "resource_manager.h"
#include "state.h"
#include "stm32_seq.h"
#include "usbd_cdc_if.h"
#include "usbd_composite.h"
#include "version.h"

/* Room the ring must have before the OUT endpoint takes the next USB packet (CDC_DATA_FS_MAX_PACKET_SIZE) */
#define CLI_RX_PACKET_ROOM  64

#define CLI_RX_BUF_SIZE   1024
#define CLI_CMD_MAX_LEN   128
#define CLI_TX_BUF_SIZE   256
#define CLI_PATH_MAX      64

#define CLI_EOF_CHAR      0x04  /* Ctrl-D */

/* A write goes to this file first, and takes the place of the file only once it is whole */
#define CLI_WRITE_TMP     "/CLI_WR.TMP"

/* CLI modes */
typedef enum
{
	CLI_MODE_COMMAND,
	CLI_MODE_FILE_WRITE,
	CLI_MODE_BINARY_WRITE
} CLI_Mode_t;

/* Ring buffer for USB -> CLI data */
static uint8_t rx_buf[CLI_RX_BUF_SIZE];
static volatile uint16_t rx_head;
static volatile uint16_t rx_tail;

/* Command line accumulator */
static char cmd_buf[CLI_CMD_MAX_LEN];
static uint16_t cmd_len;

/* The last line ended with CR: an LF right after it ends the same line */
static uint8_t skip_lf;

/* Transmit buffer (also used for file chunk reads) */
static char tx_buf[CLI_TX_BUF_SIZE];

/* Path buffer for file operations */
static char path_buf[CLI_PATH_MAX];

/* File write state */
static CLI_Mode_t cli_mode;
static FIL write_file;
static char write_path[CLI_CMD_MAX_LEN];  /* the path of 'put' is taken from the command line */
static uint32_t write_total;
static uint32_t write_expected;
static uint8_t  write_ok;

/* Echo of the typed characters: on for a terminal, off for a program ('echo off') */
static uint8_t echo_enabled;

/* DTR: the host raises it when it opens the port and drops it when it closes it */
static uint8_t host_dtr;

/* The host closed the port. Set in the USB interrupt with rx_head at that moment: the bytes before
 * it are the closed session's. */
static volatile uint8_t port_closed;
static volatile uint16_t port_closed_head;

static void FS_CLI_ProcessTask(void);
static void FS_CLI_Send(const char *str);
static void FS_CLI_SendBuf(const char *buf, uint16_t len);
static void FS_CLI_Execute(const char *cmd);
static void FS_CLI_FinishWrite(void);
static void FS_CLI_EndWrite(void);

void FS_CLI_Init(void)
{
	rx_head = 0;
	rx_tail = 0;
	cmd_len = 0;
	skip_lf = 0;
	cli_mode = CLI_MODE_COMMAND;
	echo_enabled = 1;
	host_dtr = 0;
	port_closed = 0;

	UTIL_SEQ_RegTask(1 << CFG_TASK_FS_CLI_UPDATE_ID, UTIL_SEQ_RFU, FS_CLI_ProcessTask);

	FS_CLI_Send("\r\nFlySight CLI ready. Type 'help' for commands.\r\n> ");
}

void FS_CLI_DeInit(void)
{
	/* A write cut short by unplugging USB is dropped: the file keeps its old content */
	if (cli_mode == CLI_MODE_FILE_WRITE || cli_mode == CLI_MODE_BINARY_WRITE)
	{
		write_ok = 0;
		FS_CLI_EndWrite();
	}

	rx_head = 0;
	rx_tail = 0;
	cmd_len = 0;
	port_closed = 0;
}

void FS_CLI_LineStateCallback(uint16_t line_state)
{
	uint8_t dtr = (uint8_t)(line_state & 0x01U);

	if (host_dtr && !dtr)
	{
		port_closed_head = rx_head;
		port_closed = 1;
		UTIL_SEQ_SetTask(1 << CFG_TASK_FS_CLI_UPDATE_ID, CFG_SCH_PRIO_1);
	}
	host_dtr = dtr;
}

uint32_t FS_CLI_RxSpace(void)
{
	uint16_t used = (uint16_t)((rx_head + CLI_RX_BUF_SIZE - rx_tail) % CLI_RX_BUF_SIZE);

	return (CLI_RX_BUF_SIZE - 1U) - used;
}

void FS_CLI_RxCallback(const uint8_t *data, uint32_t len)
{
	/* The endpoint is armed only when a whole packet fits (FS_CLI_RxSpace): nothing is dropped */
	for (uint32_t i = 0; i < len; i++)
	{
		uint16_t next = (rx_head + 1) % CLI_RX_BUF_SIZE;
		if (next != rx_tail)
		{
			rx_buf[rx_head] = data[i];
			rx_head = next;
		}
	}

	UTIL_SEQ_SetTask(1 << CFG_TASK_FS_CLI_UPDATE_ID, CFG_SCH_PRIO_1);
}

static void FS_CLI_SendBuf(const char *buf, uint16_t len)
{
	if (len > 0)
	{
		uint32_t retry = 0;
		while (CDC_Transmit_FS((uint8_t *)buf, len) == USBD_BUSY)
		{
			if (++retry > 100000U)
				return;
		}
		/* Wait for all USB packets to be sent before returning,
		 * so the caller can safely reuse the buffer. */
		retry = 0;
		while (CDC_TxBusy_FS())
		{
			if (++retry > 100000U)
				break;
		}
	}
}

static void FS_CLI_Send(const char *str)
{
	FS_CLI_SendBuf(str, (uint16_t)strlen(str));
}

/*---------------------------------------------------------------------------*/
/* File write handlers                                                       */
/*---------------------------------------------------------------------------*/

/* 'flysight write' and 'config write': text up to Ctrl-D */
static void FS_CLI_ProcessFileWrite(uint8_t ch)
{
	UINT bw;

	if (ch == CLI_EOF_CHAR)
	{
		FS_CLI_FinishWrite();
		FS_CLI_Send("> ");
		return;
	}

	if ((f_write(&write_file, &ch, 1, &bw) == FR_OK) && (bw == 1))
	{
		write_total += bw;
	}
	else
	{
		write_ok = 0;
	}
}

/* 'put' and 'fw upload': the announced number of bytes, taken as they are, as many as the ring
 * holds in one piece up to head */
static void FS_CLI_ProcessBinaryChunk(uint16_t head)
{
	uint32_t count;
	UINT bw;

	count = (head >= rx_tail) ? (uint32_t)(head - rx_tail) : (uint32_t)(CLI_RX_BUF_SIZE - rx_tail);
	if (count > write_expected - write_total)
	{
		count = write_expected - write_total;
	}

	if (write_ok)
	{
		if ((f_write(&write_file, &rx_buf[rx_tail], count, &bw) != FR_OK) || (bw != count))
		{
			/* The bytes still come: they are taken, and the last line says the file is not written */
			write_ok = 0;
		}
	}

	rx_tail = (uint16_t)((rx_tail + count) % CLI_RX_BUF_SIZE);
	write_total += count;

	if (write_total >= write_expected)
	{
		FS_CLI_FinishWrite();
		FS_CLI_Send("> ");
	}
}

/* A write begins in the temporary file. The checks f_open made on the file itself come first: it
 * is not a directory nor read-only, and its directory exists. */
static uint8_t FS_CLI_StartWrite(const char *path)
{
	FILINFO fno;
	FRESULT fr;

	fr = f_stat(path, &fno);
	if ((fr == FR_OK) ? ((fno.fattrib & (AM_DIR | AM_RDO)) != 0) : (fr != FR_NO_FILE))
	{
		return 0;
	}

	snprintf(write_path, sizeof(write_path), "%s", path);
	return f_open(&write_file, CLI_WRITE_TMP, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
}

/* The write ends: the temporary file takes the place of the file if it is whole and written, and is
 * removed otherwise, so a write that does not end leaves the file as it was */
static void FS_CLI_EndWrite(void)
{
	FRESULT fr;

	if (f_close(&write_file) != FR_OK)
	{
		write_ok = 0;
	}

	if (write_ok)
	{
		fr = f_unlink(write_path);
		if ((fr == FR_OK) || (fr == FR_NO_FILE))
		{
			/* Should the rename fail, the old file is gone and the new one is left in CLI_WRITE_TMP */
			write_ok = (f_rename(CLI_WRITE_TMP, write_path) == FR_OK);
		}
		else
		{
			write_ok = 0;
			(void)f_unlink(CLI_WRITE_TMP);
		}
	}
	else
	{
		(void)f_unlink(CLI_WRITE_TMP);
	}

	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
	cli_mode = CLI_MODE_COMMAND;
}

/* The write ends, and its last line says whether the file is written */
static void FS_CLI_FinishWrite(void)
{
	FS_CLI_EndWrite();

	if (write_ok)
	{
		snprintf(tx_buf, sizeof(tx_buf), "OK: Written %lu bytes\r\n", (unsigned long)write_total);
		FS_CLI_Send(tx_buf);
	}
	else
	{
		FS_CLI_Send("ERROR: Write failed\r\n");
	}
}

/* A write begins: the LF of a command line that ended with CR LF is not its first byte. The host
 * sends the bytes only after READY, so a byte already received is that LF. */
static void FS_CLI_BeginWrite(CLI_Mode_t mode)
{
	cli_mode = mode;

	if (skip_lf && (rx_head != rx_tail) && (rx_buf[rx_tail] == '\n'))
	{
		rx_tail = (rx_tail + 1) % CLI_RX_BUF_SIZE;
	}
	skip_lf = 0;
}

/*---------------------------------------------------------------------------*/
/* Command mode handler                                                      */
/*---------------------------------------------------------------------------*/

static void FS_CLI_ProcessCommand(uint8_t ch)
{
	if ((ch == '\n') && skip_lf)
	{
		/* The LF of a CR LF: the line is already ended */
		skip_lf = 0;
		return;
	}
	skip_lf = (ch == '\r');

	if (ch == '\r' || ch == '\n')
	{
		if (cmd_len > 0)
		{
			cmd_buf[cmd_len] = '\0';
			if (echo_enabled)
			{
				FS_CLI_Send("\r\n");
			}
			cmd_len = 0;
			FS_CLI_Execute(cmd_buf);
			if (cli_mode == CLI_MODE_COMMAND)
			{
				FS_CLI_Send("> ");
			}
		}
	}
	else if (ch == 0x7F || ch == '\b')
	{
		if (cmd_len > 0)
		{
			cmd_len--;
			if (echo_enabled)
			{
				FS_CLI_Send("\b \b");
			}
		}
	}
	else if (ch >= 0x20 && cmd_len < CLI_CMD_MAX_LEN - 1)
	{
		cmd_buf[cmd_len++] = (char)ch;
		if (echo_enabled)
		{
			char echo[2] = {(char)ch, '\0'};
			FS_CLI_Send(echo);
		}
	}
}

/* Everything the host sent before closing the port is read. A write it left open is dropped and the
 * file keeps its old content, and a command line it left unfinished is dropped: the next session
 * does not begin inside them. */
static void FS_CLI_EndSession(void)
{
	port_closed = 0;

	if (cli_mode == CLI_MODE_FILE_WRITE || cli_mode == CLI_MODE_BINARY_WRITE)
	{
		write_ok = 0;
		FS_CLI_EndWrite();
	}

	cmd_len = 0;
	skip_lf = 0;
}

static void FS_CLI_ProcessTask(void)
{
	for (;;)
	{
		/* rx_head is read before port_closed: when port_closed is still 0, every byte before head
		 * was sent before the port closed */
		uint16_t head = rx_head;

		if (port_closed)
		{
			if (rx_tail == port_closed_head)
			{
				FS_CLI_EndSession();
				continue;
			}

			/* The bytes after the close are the next session's */
			head = port_closed_head;
		}

		if (head == rx_tail)
		{
			break;
		}

		if (cli_mode == CLI_MODE_BINARY_WRITE)
		{
			FS_CLI_ProcessBinaryChunk(head);
			continue;
		}

		uint8_t ch = rx_buf[rx_tail];
		rx_tail = (rx_tail + 1) % CLI_RX_BUF_SIZE;

		if (cli_mode == CLI_MODE_FILE_WRITE)
		{
			FS_CLI_ProcessFileWrite(ch);
		}
		else
		{
			FS_CLI_ProcessCommand(ch);
		}
	}

	/* The ring has room again: the host may send the next packet */
	if (FS_CLI_RxSpace() >= CLI_RX_PACKET_ROOM)
	{
		CDC_ResumeReceive_FS();
	}
}

/*---------------------------------------------------------------------------*/
/* File access helpers                                                       */
/*---------------------------------------------------------------------------*/

/* Takes the filesystem for one command, or answers why it cannot */
static uint8_t FS_CLI_OpenFilesystem(void)
{
	if (USBD_Composite_IsMSCEnabled())
	{
		FS_CLI_Send("ERROR: File access requires Fast_USB_Mode: 1 in flysight.txt\r\n");
		return 0;
	}

	if (FS_ResourceManager_RequestResource(FS_RESOURCE_FATFS) != FS_RESOURCE_MANAGER_SUCCESS)
	{
		/* The BLE file transfer holds it */
		FS_CLI_Send("ERROR: Busy\r\n");
		return 0;
	}
	return 1;
}

/* Check if name matches YY-MM-DD or HH-MM-SS pattern */
static uint8_t FS_CLI_IsDateTimeFolder(const char *name)
{
	if (strlen(name) != 8) return 0;
	if (!isdigit((unsigned char)name[0])) return 0;
	if (!isdigit((unsigned char)name[1])) return 0;
	if (name[2] != '-') return 0;
	if (!isdigit((unsigned char)name[3])) return 0;
	if (!isdigit((unsigned char)name[4])) return 0;
	if (name[5] != '-') return 0;
	if (!isdigit((unsigned char)name[6])) return 0;
	if (!isdigit((unsigned char)name[7])) return 0;
	return 1;
}

static uint8_t FS_CLI_SendFileContents(const char *path)
{
	static FIL file;
	UINT br;

	if (f_open(&file, path, FA_READ) != FR_OK)
	{
		return 0;
	}

	while (f_read(&file, tx_buf, sizeof(tx_buf), &br) == FR_OK && br > 0)
	{
		FS_CLI_SendBuf(tx_buf, (uint16_t)br);
	}

	f_close(&file);
	return 1;
}

/* 'flysight read' and 'config read': "=== <path> ===", the text, "=== END ===", then "OK" */
static void FS_CLI_ReadFile(const char *path)
{
	uint8_t ok;

	if (!FS_CLI_OpenFilesystem()) return;

	snprintf(tx_buf, sizeof(tx_buf), "=== %s ===\r\n", path);
	FS_CLI_Send(tx_buf);

	ok = FS_CLI_SendFileContents(path);

	FS_CLI_Send("\r\n=== END ===\r\n");
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
	FS_CLI_Send(ok ? "OK\r\n" : "ERROR: Cannot open file\r\n");
}

/* 'flysight write' and 'config write': "READY", the text up to Ctrl-D, then "OK: Written <n> bytes" */
static void FS_CLI_WriteFile(const char *path)
{
	if (!FS_CLI_OpenFilesystem()) return;

	if (!FS_CLI_StartWrite(path))
	{
		FS_CLI_Send("ERROR: Cannot open file\r\n");
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		return;
	}

	write_total = 0;
	write_ok = 1;
	FS_CLI_Send("READY\r\n");
	FS_CLI_BeginWrite(CLI_MODE_FILE_WRITE);
}

static uint8_t FS_CLI_FindLatestTrack(char *out_path, uint16_t max_len)
{
	DIR dir;
	FILINFO fno;
	char best_date[9] = {0};
	char best_time[9] = {0};

	/* Scan root for date folders */
	if (f_opendir(&dir, "/") != FR_OK) return 0;

	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		if ((fno.fattrib & AM_DIR) && FS_CLI_IsDateTimeFolder(fno.fname))
		{
			if (strcmp(fno.fname, best_date) > 0)
			{
				strncpy(best_date, fno.fname, sizeof(best_date) - 1);
			}
		}
	}
	f_closedir(&dir);

	if (best_date[0] == '\0') return 0;

	/* Scan inside the latest date folder for time folders */
	snprintf(path_buf, sizeof(path_buf), "/%s", best_date);
	if (f_opendir(&dir, path_buf) != FR_OK) return 0;

	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		if ((fno.fattrib & AM_DIR) && FS_CLI_IsDateTimeFolder(fno.fname))
		{
			if (strcmp(fno.fname, best_time) > 0)
			{
				strncpy(best_time, fno.fname, sizeof(best_time) - 1);
			}
		}
	}
	f_closedir(&dir);

	if (best_time[0] == '\0') return 0;

	snprintf(out_path, max_len, "/%s/%s", best_date, best_time);
	return 1;
}

/*---------------------------------------------------------------------------*/
/* Command implementations                                                   */
/*---------------------------------------------------------------------------*/

static void FS_CLI_CmdTrackLatest(void)
{
	DIR dir;
	FILINFO fno;
	char track_path[CLI_PATH_MAX];
	char file_path[CLI_PATH_MAX + 14]; /* room for track_path + '/' + 8.3 name */

	if (!FS_CLI_OpenFilesystem()) return;

	if (!FS_CLI_FindLatestTrack(track_path, sizeof(track_path)))
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: No track found\r\n");
		return;
	}

	snprintf(tx_buf, sizeof(tx_buf), "Latest track: %s\r\n", track_path);
	FS_CLI_Send(tx_buf);

	/* Open the track directory and send all files */
	if (f_opendir(&dir, track_path) != FR_OK)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: Cannot open directory\r\n");
		return;
	}

	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		if (fno.fattrib & AM_DIR) continue;  /* Skip subdirectories */

		snprintf(file_path, sizeof(file_path), "%s/%s", track_path, fno.fname);

		/* Skip binary files */
		if (strcmp(fno.fname, "raw.ubx") == 0)
		{
			snprintf(tx_buf, sizeof(tx_buf), "=== %s === (binary, skipped)\r\n", file_path);
			FS_CLI_Send(tx_buf);
			continue;
		}

		snprintf(tx_buf, sizeof(tx_buf), "=== %s ===\r\n", file_path);
		FS_CLI_Send(tx_buf);

		FS_CLI_SendFileContents(file_path);
		FS_CLI_Send("\r\n");
	}

	f_closedir(&dir);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	FS_CLI_Send("=== END ===\r\nOK\r\n");
}

static void FS_CLI_CmdMSC(void)
{
	FS_State_SetFastUsbMode(0);
	FS_State_Save();
	FS_CLI_Send("OK: fast_usb mode disabled. Unplug and replug USB for mass storage.\r\n");
}

static FRESULT FS_CLI_DeleteNode(TCHAR *path, UINT sz_buff, FILINFO *fno)
{
	UINT i, j;
	FRESULT fr;
	DIR dir;

	fr = f_opendir(&dir, path);
	if (fr != FR_OK) return fr;

	for (i = 0; path[i]; i++) ;
	path[i++] = '/';

	for (;;)
	{
		fr = f_readdir(&dir, fno);
		if (fr != FR_OK || !fno->fname[0]) break;
		j = 0;
		do
		{
			if (i + j >= sz_buff) { fr = (FRESULT)100; break; }
			path[i + j] = fno->fname[j];
		} while (fno->fname[j++]);
		if (fno->fattrib & AM_DIR)
			fr = FS_CLI_DeleteNode(path, sz_buff, fno);
		else
			fr = f_unlink(path);
		if (fr != FR_OK) break;
	}

	path[--i] = 0;
	f_closedir(&dir);

	if (fr == FR_OK) fr = f_unlink(path);
	return fr;
}

static void FS_CLI_CmdTempList(void)
{
	DIR dir, subdir;
	FILINFO fno;

	if (!FS_CLI_OpenFilesystem()) return;

	if (f_opendir(&dir, "/temp") != FR_OK)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: No /temp folder found\r\n");
		return;
	}

	uint16_t count = 0;
	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		if (fno.fattrib & AM_DIR)
		{
			snprintf(tx_buf, sizeof(tx_buf), "%s/\r\n", fno.fname);
			FS_CLI_Send(tx_buf);

			snprintf(path_buf, sizeof(path_buf), "/temp/%s", fno.fname);
			if (f_opendir(&subdir, path_buf) == FR_OK)
			{
				FILINFO sfno;
				while (f_readdir(&subdir, &sfno) == FR_OK && sfno.fname[0] != '\0')
				{
					snprintf(tx_buf, sizeof(tx_buf), "  %s (%lu bytes)\r\n",
						sfno.fname, (unsigned long)sfno.fsize);
					FS_CLI_Send(tx_buf);
				}
				f_closedir(&subdir);
			}
		}
		else
		{
			snprintf(tx_buf, sizeof(tx_buf), "%s (%lu bytes)\r\n",
				fno.fname, (unsigned long)fno.fsize);
			FS_CLI_Send(tx_buf);
		}
		count++;
	}

	f_closedir(&dir);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if (count == 0)
	{
		FS_CLI_Send("(empty)\r\n");
	}
	FS_CLI_Send("OK\r\n");
}

static void FS_CLI_CmdTempDelete(void)
{
	DIR dir;
	FILINFO fno;
	TCHAR del_path[CLI_PATH_MAX];

	if (!FS_CLI_OpenFilesystem()) return;

	if (f_opendir(&dir, "/temp") != FR_OK)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: No /temp folder found\r\n");
		return;
	}

	uint16_t count = 0;
	FRESULT fr = FR_OK;

	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		snprintf(del_path, sizeof(del_path), "/temp/%s", fno.fname);

		if (fno.fattrib & AM_DIR)
			fr = FS_CLI_DeleteNode(del_path, sizeof(del_path), &fno);
		else
			fr = f_unlink(del_path);

		if (fr != FR_OK)
		{
			break;
		}
		count++;
	}

	f_closedir(&dir);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if (fr == FR_OK)
	{
		snprintf(tx_buf, sizeof(tx_buf), "OK: Deleted %u item(s) from /temp\r\n", count);
	}
	else
	{
		snprintf(tx_buf, sizeof(tx_buf), "ERROR: Failed to delete %s\r\n", del_path);
	}
	FS_CLI_Send(tx_buf);
}

/*---------------------------------------------------------------------------*/
/* Commands for a program                                                    */
/*---------------------------------------------------------------------------*/

/* 'ls <path>': one line per entry, "D <date>T<time> <name>" or "F <size> <date>T<time> <name>" */
static void FS_CLI_CmdList(const char *path)
{
	DIR dir;
	FILINFO fno;

	if (!FS_CLI_OpenFilesystem()) return;

	if (f_opendir(&dir, path) != FR_OK)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: Cannot open directory\r\n");
		return;
	}

	while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
	{
		unsigned year   = 1980U + ((fno.fdate >> 9) & 0x7FU);
		unsigned month  = (fno.fdate >> 5) & 0x0FU;
		unsigned day    = fno.fdate & 0x1FU;
		unsigned hour   = (fno.ftime >> 11) & 0x1FU;
		unsigned minute = (fno.ftime >> 5) & 0x3FU;
		unsigned second = (fno.ftime & 0x1FU) * 2U;

		if (fno.fattrib & AM_DIR)
		{
			snprintf(tx_buf, sizeof(tx_buf), "D %04u-%02u-%02uT%02u:%02u:%02u %s\r\n",
				year, month, day, hour, minute, second, fno.fname);
		}
		else
		{
			snprintf(tx_buf, sizeof(tx_buf), "F %lu %04u-%02u-%02uT%02u:%02u:%02u %s\r\n",
				(unsigned long)fno.fsize, year, month, day, hour, minute, second, fno.fname);
		}
		FS_CLI_Send(tx_buf);
	}

	f_closedir(&dir);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
	FS_CLI_Send("OK\r\n");
}

/* 'get <path>': "SIZE <n>", the n bytes of the file as they are, then "OK" */
static void FS_CLI_CmdGet(const char *path)
{
	static FIL file;
	UINT br;
	uint32_t size;
	uint32_t sent = 0;
	uint8_t failed = 0;

	if (!FS_CLI_OpenFilesystem()) return;

	if (f_open(&file, path, FA_READ) != FR_OK)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: Cannot open file\r\n");
		return;
	}

	size = (uint32_t)f_size(&file);
	snprintf(tx_buf, sizeof(tx_buf), "SIZE %lu\r\n", (unsigned long)size);
	FS_CLI_Send(tx_buf);

	while (sent < size)
	{
		uint32_t want = size - sent;
		if (want > sizeof(tx_buf)) want = sizeof(tx_buf);

		if (!failed && ((f_read(&file, tx_buf, want, &br) != FR_OK) || (br != want)))
		{
			failed = 1;
		}
		if (failed)
		{
			/* The size was announced: it is sent whole, and the last line says it is not the file */
			memset(tx_buf, 0, want);
		}
		FS_CLI_SendBuf(tx_buf, (uint16_t)want);
		sent += want;
	}

	f_close(&file);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
	FS_CLI_Send(failed ? "\r\nERROR: Read failed\r\n" : "\r\nOK\r\n");
}

/* 'put <n> <path>' and 'fw upload <n>': "READY", then the n bytes are taken as they are, then
 * "OK: Written <n> bytes" */
static void FS_CLI_CmdPut(uint32_t size, const char *path)
{
	if (!FS_CLI_OpenFilesystem()) return;

	if (!FS_CLI_StartWrite(path))
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);
		FS_CLI_Send("ERROR: Cannot open file\r\n");
		return;
	}

	write_total = 0;
	write_expected = size;
	write_ok = 1;
	FS_CLI_Send("READY\r\n");

	if (size == 0)
	{
		FS_CLI_FinishWrite();
		return;
	}

	FS_CLI_BeginWrite(CLI_MODE_BINARY_WRITE);
}

static void FS_CLI_CmdFwUpload(uint32_t size)
{
	FRESULT fr;

	if (!FS_CLI_OpenFilesystem()) return;
	fr = f_mkdir("/FW");
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if ((fr != FR_OK) && (fr != FR_EXIST))
	{
		FS_CLI_Send("ERROR: Cannot create /FW\r\n");
		return;
	}

	FS_CLI_CmdPut(size, "/FW/app.sfb");
}

/* 'rm <path>': a file, or an empty directory; nothing by that name afterwards is OK */
static void FS_CLI_CmdRemove(const char *path)
{
	FRESULT fr;

	if (!FS_CLI_OpenFilesystem()) return;

	fr = f_unlink(path);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if ((fr == FR_OK) || (fr == FR_NO_FILE))
	{
		FS_CLI_Send("OK\r\n");
	}
	else
	{
		snprintf(tx_buf, sizeof(tx_buf), "ERROR: Cannot remove (%u)\r\n", (unsigned)fr);
		FS_CLI_Send(tx_buf);
	}
}

/* 'rm -r <path>': a file, or a directory with all it holds; nothing by that name afterwards is OK */
static void FS_CLI_CmdRemoveTree(const char *path)
{
	TCHAR del_path[CLI_CMD_MAX_LEN];
	FILINFO fno;
	FRESULT fr;

	if (!FS_CLI_OpenFilesystem()) return;

	fr = f_stat(path, &fno);
	if (fr == FR_OK)
	{
		if (fno.fattrib & AM_DIR)
		{
			snprintf(del_path, sizeof(del_path), "%s", path);
			fr = FS_CLI_DeleteNode(del_path, sizeof(del_path), &fno);
		}
		else
		{
			fr = f_unlink(path);
		}
	}
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if ((fr == FR_OK) || (fr == FR_NO_FILE))
	{
		FS_CLI_Send("OK\r\n");
	}
	else
	{
		snprintf(tx_buf, sizeof(tx_buf), "ERROR: Cannot remove (%u)\r\n", (unsigned)fr);
		FS_CLI_Send(tx_buf);
	}
}

/* 'mv <from> <to>': renames or moves a file or a directory; <to> must not exist yet */
static void FS_CLI_CmdMove(const char *args)
{
	char from[CLI_CMD_MAX_LEN];
	const char *to = strchr(args, ' ');
	FRESULT fr;

	if ((to == NULL) || (to == args) || (to[1] == '\0') || ((size_t)(to - args) >= sizeof(from)))
	{
		FS_CLI_Send("ERROR: Usage: mv <from> <to>\r\n");
		return;
	}
	memcpy(from, args, (size_t)(to - args));
	from[to - args] = '\0';
	++to;

	if (!FS_CLI_OpenFilesystem()) return;

	fr = f_rename(from, to);
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if (fr == FR_OK)
	{
		FS_CLI_Send("OK\r\n");
	}
	else
	{
		snprintf(tx_buf, sizeof(tx_buf), "ERROR: Cannot move (%u)\r\n", (unsigned)fr);
		FS_CLI_Send(tx_buf);
	}
}

/* 'mkdir <path>': the directory there afterwards, made now or already, is OK */
static void FS_CLI_CmdMakeDir(const char *path)
{
	FRESULT fr;
	FILINFO fno;

	if (!FS_CLI_OpenFilesystem()) return;

	fr = f_mkdir(path);
	if ((fr == FR_EXIST) && (f_stat(path, &fno) == FR_OK) && (fno.fattrib & AM_DIR))
	{
		fr = FR_OK;
	}
	FS_ResourceManager_ReleaseResource(FS_RESOURCE_FATFS);

	if (fr == FR_OK)
	{
		FS_CLI_Send("OK\r\n");
	}
	else
	{
		snprintf(tx_buf, sizeof(tx_buf), "ERROR: Cannot create directory (%u)\r\n", (unsigned)fr);
		FS_CLI_Send(tx_buf);
	}
}

/* 'install' and 'reboot': answered, then USB mode is left and the FlySight resets */
static void FS_CLI_CmdTerminalAction(FS_TerminalAction_t action)
{
	switch (FS_Mode_RequestUsbTerminalAction(action))
	{
	case FS_MODE_REQUEST_ACCEPTED:
		FS_CLI_Send("OK\r\n");
		break;
	case FS_MODE_REQUEST_BUSY:
		FS_CLI_Send("ERROR: Busy\r\n");
		break;
	default:
		FS_CLI_Send("ERROR: Not permitted\r\n");
		break;
	}
}

/*---------------------------------------------------------------------------*/
/* Command dispatcher                                                        */
/*---------------------------------------------------------------------------*/

/* Every answer ends with a line that starts with "OK" or "ERROR" */
static void FS_CLI_Execute(const char *cmd)
{
	if (strcmp(cmd, "help") == 0)
	{
		FS_CLI_Send(
			"Available commands:\r\n"
			"  pair start      - Start BLE pairing mode\r\n"
			"  pair stop       - Stop BLE pairing mode\r\n"
			"  status          - Show device mode and BLE state\r\n"
			"  track latest    - Show all files from latest track\r\n"
			"  flysight read   - Show flysight.txt (device state)\r\n"
			"  flysight write  - Write flysight.txt (end with Ctrl-D)\r\n"
			"  config read     - Show config.txt (logging config)\r\n"
			"  config write    - Write config.txt (end with Ctrl-D)\r\n"
			"  temp list       - List contents of /temp folder\r\n"
			"  temp delete     - Delete all contents of /temp folder\r\n"
			"  fw upload <n>   - Upload firmware binary (n bytes to /FW/app.sfb)\r\n"
			"  msc             - Enable mass storage on next USB replug\r\n"
			"  echo on|off     - Echo typed characters (off for a program)\r\n"
			"  ls [<path>]     - List a directory\r\n"
			"  get <path>      - Send a file: SIZE <n>, then its n bytes\r\n"
			"  put <n> <path>  - Write a file of n bytes, sent after READY\r\n"
			"  rm <path>       - Remove a file or an empty directory\r\n"
			"  rm -r <path>    - Remove a file, or a directory and all it holds\r\n"
			"  mv <from> <to>  - Rename or move a file or a directory\r\n"
			"  mkdir <path>    - Create a directory\r\n"
			"  install         - Install the firmware uploaded to /FW, then restart\r\n"
			"  reboot          - Restart the FlySight\r\n"
			"  version         - Show firmware version\r\n"
			"  help            - Show this help\r\n"
			"OK\r\n"
		);
	}
	else if (strcmp(cmd, "pair start") == 0)
	{
		if (!FS_State_Get()->enable_ble)
		{
			FS_CLI_Send("ERROR: BLE is disabled in device settings\r\n");
			return;
		}
		APP_BLE_RequestPairing(NULL);
		FS_CLI_Send("OK: Starting BLE pairing\r\n");
	}
	else if (strcmp(cmd, "pair stop") == 0)
	{
		APP_BLE_CancelPairing();
		FS_CLI_Send("OK: Stopping BLE pairing\r\n");
	}
	else if (strcmp(cmd, "status") == 0)
	{
		static const char *mode_names[FS_MODE_STATE_COUNT] = {
			"SLEEP", "ACTIVE", "CONFIG", "USB", "PAIRING", "START", "APP", "APP_ARMED"
		};
		static const char *ble_state_names[] = {
			"IDLE", "FAST_ADV", "LP_ADV", "SCAN", "CONNECTING", "CONNECTED"
		};

		FS_Mode_State_t mode = FS_Mode_State();
		APP_BLE_ConnStatus_t ble_st = APP_BLE_Get_Server_Connection_Status();

		snprintf(tx_buf, sizeof(tx_buf),
			"Mode: %s\r\n"
			"BLE: %s (%s)\r\n"
			"OK\r\n",
			(mode < FS_MODE_STATE_COUNT) ? mode_names[mode] : "UNKNOWN",
			FS_State_Get()->enable_ble ? "enabled" : "disabled",
			((unsigned)ble_st < sizeof(ble_state_names) / sizeof(ble_state_names[0]))
				? ble_state_names[ble_st] : "UNKNOWN");
		FS_CLI_Send(tx_buf);
	}
	else if (strcmp(cmd, "track latest") == 0)
	{
		FS_CLI_CmdTrackLatest();
	}
	else if (strcmp(cmd, "flysight read") == 0)
	{
		FS_CLI_ReadFile("/flysight.txt");
	}
	else if (strcmp(cmd, "flysight write") == 0)
	{
		FS_CLI_WriteFile("/flysight.txt");
	}
	else if (strcmp(cmd, "config read") == 0)
	{
		FS_CLI_ReadFile("/config.txt");
	}
	else if (strcmp(cmd, "config write") == 0)
	{
		FS_CLI_WriteFile("/config.txt");
	}
	else if (strcmp(cmd, "temp list") == 0)
	{
		FS_CLI_CmdTempList();
	}
	else if (strcmp(cmd, "temp delete") == 0)
	{
		FS_CLI_CmdTempDelete();
	}
	else if (strcmp(cmd, "msc") == 0)
	{
		FS_CLI_CmdMSC();
	}
	else if (strncmp(cmd, "fw upload ", 10) == 0)
	{
		uint32_t size = strtoul(cmd + 10, NULL, 10);
		if (size > 0)
		{
			FS_CLI_CmdFwUpload(size);
		}
		else
		{
			FS_CLI_Send("ERROR: Usage: fw upload <size_in_bytes>\r\n");
		}
	}
	else if (strcmp(cmd, "echo off") == 0)
	{
		echo_enabled = 0;
		FS_CLI_Send("OK\r\n");
	}
	else if (strcmp(cmd, "echo on") == 0)
	{
		echo_enabled = 1;
		FS_CLI_Send("OK\r\n");
	}
	else if (strncmp(cmd, "ls ", 3) == 0)
	{
		FS_CLI_CmdList(cmd + 3);
	}
	else if (strcmp(cmd, "ls") == 0)
	{
		FS_CLI_CmdList("/");
	}
	else if (strncmp(cmd, "get ", 4) == 0)
	{
		FS_CLI_CmdGet(cmd + 4);
	}
	else if (strncmp(cmd, "put ", 4) == 0)
	{
		char *path = NULL;
		uint32_t size = strtoul(cmd + 4, &path, 10);
		if ((path != NULL) && (path != cmd + 4) && (*path == ' ') && (path[1] != '\0'))
		{
			FS_CLI_CmdPut(size, path + 1);
		}
		else
		{
			FS_CLI_Send("ERROR: Usage: put <size_in_bytes> <path>\r\n");
		}
	}
	else if (strncmp(cmd, "rm -r ", 6) == 0)
	{
		FS_CLI_CmdRemoveTree(cmd + 6);
	}
	else if (strncmp(cmd, "rm ", 3) == 0)
	{
		FS_CLI_CmdRemove(cmd + 3);
	}
	else if (strncmp(cmd, "mv ", 3) == 0)
	{
		FS_CLI_CmdMove(cmd + 3);
	}
	else if (strncmp(cmd, "mkdir ", 6) == 0)
	{
		FS_CLI_CmdMakeDir(cmd + 6);
	}
	else if (strcmp(cmd, "install") == 0)
	{
		FS_CLI_CmdTerminalAction(FS_TERMINAL_ACTION_INSTALL_UPLOADED_FIRMWARE);
	}
	else if (strcmp(cmd, "reboot") == 0)
	{
		FS_CLI_CmdTerminalAction(FS_TERMINAL_ACTION_RESET);
	}
	else if (strcmp(cmd, "version") == 0)
	{
		snprintf(tx_buf, sizeof(tx_buf), "FlySight FW: %s\r\nOK\r\n", GIT_TAG);
		FS_CLI_Send(tx_buf);
	}
	else
	{
		FS_CLI_Send("ERROR: Unknown command. Type 'help' for available commands.\r\n");
	}
}
