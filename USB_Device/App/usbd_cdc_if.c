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

#include "usbd_cdc_if.h"
#include "usbd_composite.h"

/* Forward declarations of the CDC callback functions */
extern USBD_HandleTypeDef hUsbDeviceFS;

/* CDC Rx buffer */
static uint8_t UserRxBufferFS[CDC_DATA_FS_MAX_PACKET_SIZE];

/* CDC Tx buffer */
static uint8_t UserTxBufferFS[CDC_DATA_FS_MAX_PACKET_SIZE];

/* Weak callback for CLI to override */
__attribute__((weak)) void FS_CLI_RxCallback(const uint8_t *data, uint32_t len)
{
  (void)data;
  (void)len;
}

/* Weak room for CLI to override: without a CLI, every packet is taken */
__attribute__((weak)) uint32_t FS_CLI_RxSpace(void)
{
  return CDC_DATA_FS_MAX_PACKET_SIZE;
}

/* Weak line state callback for CLI to override */
__attribute__((weak)) void FS_CLI_LineStateCallback(uint16_t line_state)
{
  (void)line_state;
}

/* The OUT endpoint was left unarmed because the CLI had no room for a packet */
static volatile uint8_t rx_paused = 0;

static int8_t CDC_Init_FS(void);
static int8_t CDC_DeInit_FS(void);
static int8_t CDC_Control_FS(uint8_t cmd, uint8_t *pbuf, uint16_t length);
static int8_t CDC_Receive_FS(uint8_t *Buf, uint32_t *Len);
static int8_t CDC_TransmitCplt_FS(uint8_t *Buf, uint32_t *Len, uint8_t epnum);

USBD_CDC_ItfTypeDef USBD_CDC_fops =
{
  CDC_Init_FS,
  CDC_DeInit_FS,
  CDC_Control_FS,
  CDC_Receive_FS,
  CDC_TransmitCplt_FS
};

static USBD_CDC_LineCodingTypeDef LineCoding =
{
  115200,  /* baud rate */
  0x00,    /* stop bits: 1 */
  0x00,    /* parity: none */
  0x08     /* data bits: 8 */
};

static int8_t CDC_Init_FS(void)
{
  rx_paused = 0;

  /* Set classId for CDC operations */
  hUsbDeviceFS.classId = COMPOSITE_CDC_CLASS_ID;

  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, UserTxBufferFS, 0);
  USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
  return USBD_OK;
}

static int8_t CDC_DeInit_FS(void)
{
  return USBD_OK;
}

static int8_t CDC_Control_FS(uint8_t cmd, uint8_t *pbuf, uint16_t length)
{
  (void)length;

  switch (cmd)
  {
    case CDC_SEND_ENCAPSULATED_COMMAND:
      break;
    case CDC_GET_ENCAPSULATED_RESPONSE:
      break;
    case CDC_SET_COMM_FEATURE:
      break;
    case CDC_GET_COMM_FEATURE:
      break;
    case CDC_CLEAR_COMM_FEATURE:
      break;

    case CDC_SET_LINE_CODING:
      LineCoding.bitrate    = (uint32_t)(pbuf[0] | (pbuf[1] << 8) |
                                         (pbuf[2] << 16) | (pbuf[3] << 24));
      LineCoding.format     = pbuf[4];
      LineCoding.paritytype = pbuf[5];
      LineCoding.datatype   = pbuf[6];
      break;

    case CDC_GET_LINE_CODING:
      pbuf[0] = (uint8_t)(LineCoding.bitrate);
      pbuf[1] = (uint8_t)(LineCoding.bitrate >> 8);
      pbuf[2] = (uint8_t)(LineCoding.bitrate >> 16);
      pbuf[3] = (uint8_t)(LineCoding.bitrate >> 24);
      pbuf[4] = LineCoding.format;
      pbuf[5] = LineCoding.paritytype;
      pbuf[6] = LineCoding.datatype;
      break;

    case CDC_SET_CONTROL_LINE_STATE:
      /* No data stage: pbuf is the setup request, and its wValue holds DTR (bit 0) and RTS (bit 1) */
      FS_CLI_LineStateCallback(((USBD_SetupReqTypedef *)pbuf)->wValue);
      break;
    case CDC_SEND_BREAK:
      break;

    default:
      break;
  }

  return USBD_OK;
}

static int8_t CDC_Receive_FS(uint8_t *Buf, uint32_t *Len)
{
  /* Forward received data to the CLI module */
  FS_CLI_RxCallback(Buf, *Len);

  /* Re-arm the OUT endpoint only when the next packet fits: otherwise the host waits (NAK) until
   * the CLI has made room and calls CDC_ResumeReceive_FS */
  if (FS_CLI_RxSpace() >= CDC_DATA_FS_MAX_PACKET_SIZE)
  {
    hUsbDeviceFS.classId = COMPOSITE_CDC_CLASS_ID;
    USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
    USBD_CDC_ReceivePacket(&hUsbDeviceFS);
  }
  else
  {
    rx_paused = 1;
  }

  return USBD_OK;
}

void CDC_ResumeReceive_FS(void)
{
  uint32_t primask_bit = __get_PRIMASK();

  __disable_irq();
  if (rx_paused && (FS_CLI_RxSpace() >= CDC_DATA_FS_MAX_PACKET_SIZE))
  {
    rx_paused = 0;
    hUsbDeviceFS.classId = COMPOSITE_CDC_CLASS_ID;
    USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
    USBD_CDC_ReceivePacket(&hUsbDeviceFS);
  }
  __set_PRIMASK(primask_bit);
}

static int8_t CDC_TransmitCplt_FS(uint8_t *Buf, uint32_t *Len, uint8_t epnum)
{
  (void)Buf;
  (void)Len;
  (void)epnum;
  return USBD_OK;
}

uint8_t CDC_Transmit_FS(uint8_t *Buf, uint16_t Len)
{
  USBD_CDC_HandleTypeDef *hcdc;
  uint8_t result;

  hUsbDeviceFS.classId = COMPOSITE_CDC_CLASS_ID;
  hcdc = (USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassDataCmsit[hUsbDeviceFS.classId];

  if (hcdc == NULL)
  {
    return USBD_FAIL;
  }

  if (hcdc->TxState != 0U)
  {
    return USBD_BUSY;
  }

  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, Buf, Len);
  result = USBD_CDC_TransmitPacket(&hUsbDeviceFS);

  return result;
}

uint8_t CDC_TxBusy_FS(void)
{
  USBD_CDC_HandleTypeDef *hcdc;

  hUsbDeviceFS.classId = COMPOSITE_CDC_CLASS_ID;
  hcdc = (USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassDataCmsit[hUsbDeviceFS.classId];

  if (hcdc == NULL)
  {
    return 0U;
  }

  return (hcdc->TxState != 0U) ? 1U : 0U;
}
