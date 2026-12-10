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

#include "main.h"
#include "app_common.h"
#include "cli.h"
#include "resource_manager.h"
#include "state.h"
#include "usb_control.h"
#include "usb_device.h"
#include "usbd_composite.h"
#include "usbd_core.h"
#include "usbd_storage_if.h"

extern USBD_HandleTypeDef hUsbDeviceFS;
extern UART_HandleTypeDef huart1;

static uint8_t msc_enabled = 0;

void FS_USBMode_Init(void)
{
	msc_enabled = 0;

	if (!FS_State_Get()->fast_usb_mode)
	{
		/* Mass storage: the host owns the microSD */
		FS_ResourceManager_RequestResource(FS_RESOURCE_MICROSD);
		USBD_Composite_SetMSCEnabled(1);
		msc_enabled = 1;
	}
	else
	{
		/* fast_usb mode, CDC only: the microSD stays free for the CLI and BLE file access */
		USBD_Composite_SetMSCEnabled(0);
	}

	/* Initialize controller */
	FS_USBControl_Init();

	/* Algorithm to use USB on CPU1 comes from AN5289 Figure 9 */

	/* Configure peripheral clocks */
	PeriphClock_Config();

	/* Enable USB interface */
	MX_USB_Device_Init();

	if (!msc_enabled)
	{
		FS_CLI_Init();
	}
}

void FS_USBMode_DeInit(void)
{
	if (!msc_enabled)
	{
		FS_CLI_DeInit();
	}

	/*
	 * Leave the bus first. A host command arriving during the flush below
	 * would use the microSD from the USB interrupt while the flush is using
	 * it from this task, and the SPI/DMA transfer could then never complete.
	 */
	(void)USBD_LL_Stop(&hUsbDeviceFS);

	/* Flush any deferred USB mass-storage writes before shutting down. */
	if (msc_enabled && (USBD_SyncStorage() < 0))
	{
		Error_Handler();
	}

	/* Disable controller */
	FS_USBControl_DeInit();

	/* Algorithm to use USB on CPU1 comes from AN5289 Figure 9 */

	/* Disable USB interface */
	if (USBD_DeInit(&hUsbDeviceFS) != USBD_OK)
	{
		Error_Handler();
	}

	if (msc_enabled && (USBD_DeInitStorage() < 0))
	{
		Error_Handler();
	}

	/* Disable USB power */
	HAL_PWREx_DisableVddUSB();

	/* Get Sem0 */
	LL_HSEM_1StepLock(HSEM, CFG_HW_RNG_SEMID);

	/* Disable HSI48 */
	LL_RCC_HSI48_Disable();

	/* Release Sem0 */
	LL_HSEM_ReleaseLock(HSEM, CFG_HW_RNG_SEMID, 0);

	/* Release HSI48 semaphore */
	LL_HSEM_ReleaseLock(HSEM, CFG_HW_CLK48_CONFIG_SEMID, 0);

	/* Release microSD if MSC was active */
	if (msc_enabled)
	{
		FS_ResourceManager_ReleaseResource(FS_RESOURCE_MICROSD);
		msc_enabled = 0;
	}

	/* Update persistent state */
	FS_State_Update();
}
