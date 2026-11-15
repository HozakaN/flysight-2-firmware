/***************************************************************************
**                                                                        **
**  FlySight 2 firmware                                                   **
**  Copyright 2025 Bionic Avionics Inc.                                   **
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

#include <string.h>     // For memcpy, strlen, snprintf
#include <stdio.h>      // For snprintf
#include <stdbool.h>

#include "main.h"       // For NVIC_SystemReset and APP_DBG_MSG
#include "app_arm_history.h"
#include "app_mode.h"
#include "device_state.h"
#include "control_point_protocol.h"
#include "custom_stm.h"
#include "ble_tx_queue.h"
#include "mode.h"
#include "version.h"    // For GIT_TAG
#include "state.h"      // For FS_State_Get()->device_id
#include "dbg_trace.h"

// Device State (DS) Control Point command opcodes
#define DS_CMD_GET_FW_VERSION  0x01 // Payload: (none)
                                    // Response Data: [version_string (variable length)]
#define DS_CMD_REBOOT_DEVICE   0x02 // Payload: (none)
#define DS_CMD_GET_DEVICE_ID   0x03 // Payload: (none)
                                    // Response Data: [device_id_hex_string (24 bytes)]
#define DS_CMD_INSTALL_UPLOADED_FIRMWARE 0x04 // Payload: (none)

#define DS_CMD_REQUEST_SLEEP   0x10 // Payload: (none)
#define DS_CMD_REQUEST_ACTIVE  0x11 // Payload: (none)
#define DS_CMD_REQUEST_START   0x12 // Payload: (none)
#define DS_CMD_REQUEST_CONFIG  0x13 // Payload: (none)
#define DS_CMD_REQUEST_PAIRING 0x14 // Payload: (none)

#define DS_RESPONSE_FALLBACK_MSEC 200
#define DS_RESPONSE_FALLBACK_TICKS (DS_RESPONSE_FALLBACK_MSEC*1000/CFG_TS_TICK_VAL)
#define DS_RESPONSE_DEFER_TICKS 1U

typedef enum
{
    DS_PENDING_REQUEST_NONE,
    DS_PENDING_REQUEST_MODE,
    DS_PENDING_REQUEST_TERMINAL
} DS_PendingRequestKind_t;

typedef struct
{
    DS_PendingRequestKind_t kind;
    FS_Mode_State_t target_state;
    FS_TerminalAction_t terminal_action;
    bool waiting_for_tx;
    bool waiting_for_completion;
} DS_PendingRequest_t;

// APP mode (Docs/ble.md): ON, then SET_PARAM as many times as needed, ARM, DISARM, OFF.
// The answer says whether the command is accepted; DS_Mode says when the mode has changed.
// Settings are applied at ARM: one given while armed waits for the next ARM.
#define DS_CMD_REQUEST_APP_MODE_ON  0x20 // Payload: (none). From SLEEP only
#define DS_CMD_APP_SET_PARAM   0x21 // Payload: [line of config.txt, ASCII, 1 to 19 bytes]. In APP mode
#define DS_CMD_APP_ARM         0x22 // Payload: (none), or [id of who arms, printable ASCII, 1 to 19 bytes].
                                    // In APP mode, disarmed
#define DS_CMD_APP_DISARM      0x23 // Payload: (none). In APP mode, armed
#define DS_CMD_REQUEST_APP_MODE_OFF 0x24 // Payload: (none). In APP mode, disarmed
#define DS_CMD_APP_GET_PARAM   0x25 // Payload: [name of a setting, ASCII, 1 to 19 bytes]. In APP mode
                                    // Response Data: its lines ("Rate 200\n"), in one or more responses
#define DS_CMD_APP_GET_PARAMS  0x26 // Payload: (none). In APP mode
                                    // Response Data: the lines of every setting, in one or more responses
#define DS_CMD_APP_GET_ARM_HISTORY 0x27 // Payload: (none). In any mode
                                    // Response Data: the last arms, newest first (app_arm_history.h),
                                    // in one or more responses

// A write carries 20 bytes at most: the opcode, and 19 for a setting
#define SETTING_MAX_LEN        19

extern uint8_t SizeDs_Control_Point; // From custom_stm.c

static uint8_t response_timer_id;
static DS_PendingRequest_t pending_request = {
    DS_PENDING_REQUEST_NONE,
    FS_MODE_STATE_COUNT,
    FS_TERMINAL_ACTION_NONE,
    false,
    false
};

static uint8_t mode_result_to_cp_status(FS_Mode_RequestResult_t result);
static bool pending_request_busy(void);
static bool arm_pending_request(const DS_PendingRequest_t *request,
                                bool wait_for_indication);
static DS_PendingRequest_t take_pending_request(void);
static void run_pending_request(void);
static void response_fallback_timer(void);
static void response_tx_accepted(void);
static FS_Mode_RequestResult_t validate_terminal_request(void);
static FS_Mode_RequestResult_t validate_mode_request(FS_Mode_State_t target_state);
static bool mode_request_from_opcode(uint8_t opcode, FS_Mode_State_t *target_state);
static void send_response(uint8_t received_cmd_opcode, uint8_t status,
                          const uint8_t *response_data,
                          uint8_t response_data_len,
                          BLE_TX_Queue_callback_t callback);
// A reading (of settings, or of the history of the arms) goes out cut into as many responses as
// it takes: every response but the last is full, and the last is shorter, empty if need be.
#define READING_DATA_MAX ((FS_APP_ARM_HISTORY_MAX_BYTES > FS_CONFIG_LINE_MAX_LEN + 2) ? \
                          FS_APP_ARM_HISTORY_MAX_BYTES : (FS_CONFIG_LINE_MAX_LEN + 2))

static struct {
    bool     active;
    uint8_t  opcode;
    char     name[SETTING_MAX_LEN + 1];         // The setting read, empty for all of them
    uint16_t index;                             // The next line of FS_Config_GetParam()
    uint8_t  data[READING_DATA_MAX];            // What goes out: a line with its '\n', or the
                                                // whole history, taken when it is asked for
    uint16_t len;
    uint16_t offset;                            // What of it is out
} reading;

void DeviceState_Init(void) {
    HW_TS_Create(CFG_TIM_PROC_ID_ISR, &response_timer_id,
                 hw_ts_SingleShot, response_fallback_timer);
}

static uint8_t app_request_status(FS_Mode_Event_t event, uint8_t params_len) {
    if (params_len != 0) {
        return CP_STATUS_INVALID_PARAMETER;
    }

    switch (FS_Mode_RequestApp(event)) {
        case FS_MODE_REQUEST_ACCEPTED:
            return CP_STATUS_SUCCESS;
        case FS_MODE_REQUEST_BUSY:
            return CP_STATUS_BUSY;
        default:
            return CP_STATUS_OPERATION_NOT_PERMITTED;
    }
}

// DS_CMD_APP_ARM: an arm with the id of who arms in [params], none if it is empty
static uint8_t app_arm_status(const uint8_t *params, uint8_t params_len) {
    uint8_t status;

    // A firmware without ids answers CP_STATUS_INVALID_PARAMETER to an id: an application falls
    // back to an arm without one
    if (!FS_AppArmHistory_IsValidId(params, params_len)) {
        return CP_STATUS_INVALID_PARAMETER;
    }

    status = app_request_status(FS_MODE_EVENT_APP_ARM, 0);

    // Accepted: the mode task arms after this write is handled, both being tasks of the sequencer
    if (status == CP_STATUS_SUCCESS) {
        FS_AppMode_SetArmId((const char *) params, params_len);
    }
    return status;
}

static uint8_t app_set_param_status(const uint8_t *params, uint8_t params_len) {
    char line[SETTING_MAX_LEN + 1];

    if (!FS_Mode_AppSettingsOpen()) {
        return CP_STATUS_OPERATION_NOT_PERMITTED;
    }
    if (reading.active) {
        return CP_STATUS_BUSY;
    }

    // Text without a terminator: a line of config.txt
    if (params_len == 0 || params_len > SETTING_MAX_LEN || memchr(params, '\0', params_len) != NULL) {
        return CP_STATUS_INVALID_PARAMETER;
    }
    memcpy(line, params, params_len);
    line[params_len] = '\0';

    return (FS_AppMode_SetParam(line) == FS_CONFIG_OK) ? CP_STATUS_SUCCESS : CP_STATUS_INVALID_PARAMETER;
}

// Gets a reading of settings ready: GET_PARAM reads the setting named in [params], GET_PARAMS all of them
static uint8_t app_get_status(uint8_t opcode, const uint8_t *params, uint8_t params_len) {
    if (!FS_Mode_AppSettingsOpen()) {
        return CP_STATUS_OPERATION_NOT_PERMITTED;
    }
    // One reading at a time, and room to send its first response
    if (reading.active || BLE_TX_Queue_GetNextTxPacket() == NULL) {
        return CP_STATUS_BUSY;
    }

    if (opcode == DS_CMD_APP_GET_PARAM) {
        if (params_len == 0 || params_len > SETTING_MAX_LEN || memchr(params, '\0', params_len) != NULL) {
            return CP_STATUS_INVALID_PARAMETER;
        }
        memcpy(reading.name, params, params_len);
        reading.name[params_len] = '\0';
        if (!FS_Config_IsParam(reading.name)) {
            return CP_STATUS_INVALID_PARAMETER;
        }
    } else {
        if (params_len != 0) {
            return CP_STATUS_INVALID_PARAMETER;
        }
        reading.name[0] = '\0';
    }

    reading.opcode = opcode;
    reading.index = 0;
    reading.len = 0;
    reading.offset = 0;
    return CP_STATUS_SUCCESS;
}

// Gets a reading of the history of the arms ready: in any mode, the history being in RAM
static uint8_t app_get_arm_history_status(uint8_t params_len) {
    if (params_len != 0) {
        return CP_STATUS_INVALID_PARAMETER;
    }
    // One reading at a time, and room to send its first response; and not while an arm or a
    // disarm accepted waits for the mode task, which is about to change the history
    if (reading.active || BLE_TX_Queue_GetNextTxPacket() == NULL
            || (FS_Mode_InApp() && !FS_Mode_AppSettingsOpen())) {
        return CP_STATUS_BUSY;
    }

    // The history as it is now: what changes while it goes out waits for the next reading
    reading.opcode = DS_CMD_APP_GET_ARM_HISTORY;
    reading.len = FS_AppArmHistory_Encode(reading.data, sizeof(reading.data));
    reading.offset = 0;
    return CP_STATUS_SUCCESS;
}

// Puts the next line of a reading of settings in reading.data, false after the last one
static bool reading_next_line(void) {
    char line[FS_CONFIG_LINE_MAX_LEN + 1];

    // The history is taken whole at the start
    if (reading.opcode == DS_CMD_APP_GET_ARM_HISTORY) {
        return false;
    }

    while (FS_Config_GetParam(reading.index++, line, sizeof(line))) {
        if (reading.name[0] == '\0' || FS_Config_ParamIs(line, reading.name)) {
            snprintf((char *) reading.data, sizeof(reading.data), "%s\n", line);
            reading.len = (uint16_t) strlen((char *) reading.data);
            reading.offset = 0;
            return true;
        }
    }
    return false;
}

// Sends the next response of the reading, and once it is sent, the one after (BLE_TX_Queue callback)
static void reading_send(void) {
    uint8_t packet[3 + MAX_CP_OPTIONAL_RESPONSE_DATA_LEN];
    uint8_t len = 0;

    while (len < MAX_CP_OPTIONAL_RESPONSE_DATA_LEN) {
        if (reading.offset >= reading.len && !reading_next_line()) {
            break;
        }
        packet[3 + len++] = reading.data[reading.offset++];
    }

    // A response that is not full is the last one
    reading.active = (len == MAX_CP_OPTIONAL_RESPONSE_DATA_LEN);

    packet[0] = CP_RESPONSE_ID;
    packet[1] = reading.opcode;
    packet[2] = CP_STATUS_SUCCESS;
    BLE_TX_Queue_SendTxPacket(CUSTOM_STM_DS_CONTROL_POINT, packet, 3 + len,
                              &SizeDs_Control_Point, reading.active ? reading_send : 0);
}

// Helper to convert a uint32_t array (like device ID) to a hex string
static void uint32_array_to_hex_string(const uint32_t *data, uint32_t count, char *out_str, size_t out_str_len) {
    size_t offset = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int written = snprintf(out_str + offset, out_str_len - offset, "%08lx", data[i]);
        if (written < 0 || (size_t)written >= (out_str_len - offset)) {
            // Buffer too small or error
            if (offset < out_str_len) out_str[offset] = '\0'; // Ensure null termination if possible
            return;
        }
        offset += written;
    }
}


void DeviceState_Handle_DS_ControlPointWrite(const uint8_t *payload, uint8_t length,
                                             uint16_t conn_handle, uint8_t notification_enabled_flag) {
    (void)conn_handle;

    uint8_t received_cmd_opcode = 0xFF;
    uint8_t status = CP_STATUS_ERROR_UNKNOWN;
    uint8_t response_data_buf[MAX_CP_OPTIONAL_RESPONSE_DATA_LEN];
    uint8_t response_data_len = 0;
    DS_PendingRequest_t request = {
        DS_PENDING_REQUEST_NONE,
        FS_MODE_STATE_COUNT,
        FS_TERMINAL_ACTION_NONE,
        false,
        false
    };

    if (length < 1) {
        status = CP_STATUS_INVALID_PARAMETER;
    } else {
        received_cmd_opcode = payload[0];
        const uint8_t *params = &payload[1];
        uint8_t params_len = length - 1;

        switch (received_cmd_opcode) {
            case DS_CMD_GET_FW_VERSION:
                if (params_len != 0) {
                    status = CP_STATUS_INVALID_PARAMETER;
                } else {
                    strncpy((char*)response_data_buf, GIT_TAG, MAX_CP_OPTIONAL_RESPONSE_DATA_LEN - 1);
                    response_data_buf[MAX_CP_OPTIONAL_RESPONSE_DATA_LEN - 1] = '\0'; // Ensure null termination
                    response_data_len = strlen((char*)response_data_buf);
                    status = CP_STATUS_SUCCESS;
                }
                break;

            case DS_CMD_REBOOT_DEVICE:
                if (params_len != 0) {
                    status = CP_STATUS_INVALID_PARAMETER;
                } else {
                    status = mode_result_to_cp_status(validate_terminal_request());
                    if (status == CP_STATUS_SUCCESS) {
                        request.kind = DS_PENDING_REQUEST_TERMINAL;
                        request.terminal_action = FS_TERMINAL_ACTION_RESET;
                    }
                }
                break;

            case DS_CMD_GET_DEVICE_ID:
                if (params_len != 0) {
                    status = CP_STATUS_INVALID_PARAMETER;
                } else {
                    char hex_id_str[25]; // 3 * 8 hex chars + null
                    uint32_array_to_hex_string(FS_State_Get()->device_id, 3, hex_id_str, sizeof(hex_id_str));

                    response_data_len = strlen(hex_id_str);
                    if (response_data_len <= MAX_CP_OPTIONAL_RESPONSE_DATA_LEN) {
                         memcpy(response_data_buf, hex_id_str, response_data_len);
                         status = CP_STATUS_SUCCESS;
                    } else {
                        status = CP_STATUS_ERROR_UNKNOWN; // Buffer too small for ID string
                        response_data_len = 0;
                    }
                }
                break;

            case DS_CMD_INSTALL_UPLOADED_FIRMWARE:
                if (params_len != 0) {
                    status = CP_STATUS_INVALID_PARAMETER;
                } else {
                    status = mode_result_to_cp_status(validate_terminal_request());
                    if (status == CP_STATUS_SUCCESS) {
                        request.kind = DS_PENDING_REQUEST_TERMINAL;
                        request.terminal_action = FS_TERMINAL_ACTION_INSTALL_UPLOADED_FIRMWARE;
                    }
                }
                break;

            case DS_CMD_REQUEST_SLEEP:
            case DS_CMD_REQUEST_ACTIVE:
            case DS_CMD_REQUEST_START:
            case DS_CMD_REQUEST_CONFIG:
            case DS_CMD_REQUEST_PAIRING:
                if (params_len != 0) {
                    status = CP_STATUS_INVALID_PARAMETER;
                } else if (!mode_request_from_opcode(received_cmd_opcode, &request.target_state)) {
                    status = CP_STATUS_CMD_NOT_SUPPORTED;
                } else {
                    status = mode_result_to_cp_status(validate_mode_request(request.target_state));
                    if (status == CP_STATUS_SUCCESS) {
                        request.kind = DS_PENDING_REQUEST_MODE;
                    }
                }
                break;

            case DS_CMD_REQUEST_APP_MODE_ON:
                status = app_request_status(FS_MODE_EVENT_APP_ENTER, params_len);
                break;

            case DS_CMD_APP_SET_PARAM:
                status = app_set_param_status(params, params_len);
                break;

            case DS_CMD_APP_ARM:
                status = app_arm_status(params, params_len);
                break;

            case DS_CMD_APP_DISARM:
                status = app_request_status(FS_MODE_EVENT_APP_DISARM, params_len);
                break;

            case DS_CMD_REQUEST_APP_MODE_OFF:
                status = app_request_status(FS_MODE_EVENT_APP_EXIT, params_len);
                break;

            case DS_CMD_APP_GET_PARAM:
            case DS_CMD_APP_GET_PARAMS:
                status = app_get_status(received_cmd_opcode, params, params_len);
                break;

            case DS_CMD_APP_GET_ARM_HISTORY:
                status = app_get_arm_history_status(params_len);
                break;

            default:
                status = CP_STATUS_CMD_NOT_SUPPORTED;
                break;
        }
    }

    // The settings and the history read go out in as many responses as they take
    if ((received_cmd_opcode == DS_CMD_APP_GET_PARAM || received_cmd_opcode == DS_CMD_APP_GET_PARAMS
            || received_cmd_opcode == DS_CMD_APP_GET_ARM_HISTORY)
            && status == CP_STATUS_SUCCESS) {
        if (notification_enabled_flag) {
            reading.active = true;
            reading_send();
        }
        return;
    }

    if ((status == CP_STATUS_SUCCESS) &&
        (request.kind != DS_PENDING_REQUEST_NONE) &&
        !arm_pending_request(&request, notification_enabled_flag != 0)) {
        status = CP_STATUS_BUSY;
        request.kind = DS_PENDING_REQUEST_NONE;
    }

    if (notification_enabled_flag) {
        send_response(received_cmd_opcode,
                      status,
                      response_data_buf,
                      response_data_len,
                      request.kind == DS_PENDING_REQUEST_NONE ?
                          0 : response_tx_accepted);
    }

    if ((request.kind != DS_PENDING_REQUEST_NONE) && !notification_enabled_flag) {
        HW_TS_Start(response_timer_id, DS_RESPONSE_DEFER_TICKS);
    }
}

void DeviceState_Handle_DS_ControlPointNotificationComplete(uint16_t attr_handle)
{
    bool should_run = false;
    uint32_t primask_bit;

    if (!Custom_STM_IsDsControlPointNotificationComplete(attr_handle)) {
        return;
    }

    primask_bit = __get_PRIMASK();
    __disable_irq();
    if ((pending_request.kind != DS_PENDING_REQUEST_NONE) &&
        pending_request.waiting_for_completion) {
        should_run = true;
    }
    __set_PRIMASK(primask_bit);

    if (should_run) {
        HW_TS_Stop(response_timer_id);
        run_pending_request();
    }
}

static uint8_t mode_result_to_cp_status(FS_Mode_RequestResult_t result)
{
    switch (result) {
        case FS_MODE_REQUEST_ACCEPTED:
            return CP_STATUS_SUCCESS;
        case FS_MODE_REQUEST_INVALID:
            return CP_STATUS_INVALID_PARAMETER;
        case FS_MODE_REQUEST_BUSY:
            return CP_STATUS_BUSY;
        case FS_MODE_REQUEST_NOT_ALLOWED:
            return CP_STATUS_OPERATION_NOT_PERMITTED;
        default:
            return CP_STATUS_ERROR_UNKNOWN;
    }
}

static bool pending_request_busy(void)
{
    bool busy;
    uint32_t primask_bit = __get_PRIMASK();

    __disable_irq();
    busy = (pending_request.kind != DS_PENDING_REQUEST_NONE);
    __set_PRIMASK(primask_bit);

    return busy;
}

static bool arm_pending_request(const DS_PendingRequest_t *request,
                                bool wait_for_indication)
{
    bool accepted = false;
    uint32_t primask_bit = __get_PRIMASK();

    __disable_irq();
    if (pending_request.kind == DS_PENDING_REQUEST_NONE) {
        pending_request = *request;
        pending_request.waiting_for_tx = wait_for_indication;
        pending_request.waiting_for_completion = false;
        accepted = true;
    }
    __set_PRIMASK(primask_bit);

    if (accepted && wait_for_indication) {
        HW_TS_Start(response_timer_id, DS_RESPONSE_FALLBACK_TICKS);
    }

    return accepted;
}

static DS_PendingRequest_t take_pending_request(void)
{
    DS_PendingRequest_t request;
    uint32_t primask_bit = __get_PRIMASK();

    __disable_irq();
    request = pending_request;
    pending_request.kind = DS_PENDING_REQUEST_NONE;
    pending_request.target_state = FS_MODE_STATE_COUNT;
    pending_request.terminal_action = FS_TERMINAL_ACTION_NONE;
    pending_request.waiting_for_tx = false;
    pending_request.waiting_for_completion = false;
    __set_PRIMASK(primask_bit);

    return request;
}

static void run_pending_request(void)
{
    DS_PendingRequest_t request = take_pending_request();
    FS_Mode_RequestResult_t result = FS_MODE_REQUEST_INVALID;

    if (request.kind == DS_PENDING_REQUEST_MODE) {
        result = FS_Mode_RequestState(request.target_state);
    } else if (request.kind == DS_PENDING_REQUEST_TERMINAL) {
        result = FS_Mode_RequestTerminalAction(request.terminal_action);
    }

    if ((request.kind != DS_PENDING_REQUEST_NONE) &&
        (result != FS_MODE_REQUEST_ACCEPTED)) {
        APP_DBG_MSG("DeviceState: deferred request dropped (kind=%u result=%u)\n",
                    (unsigned int)request.kind,
                    (unsigned int)result);
    }
}

static void response_fallback_timer(void)
{
    run_pending_request();
}

static void response_tx_accepted(void)
{
    uint32_t primask_bit = __get_PRIMASK();

    __disable_irq();
    if ((pending_request.kind != DS_PENDING_REQUEST_NONE) &&
        pending_request.waiting_for_tx) {
        pending_request.waiting_for_tx = false;
        pending_request.waiting_for_completion = true;
    }
    __set_PRIMASK(primask_bit);
}

static FS_Mode_RequestResult_t validate_terminal_request(void)
{
    if (pending_request_busy()) {
        return FS_MODE_REQUEST_BUSY;
    }

    // APP mode is left with DS_CMD_REQUEST_APP_MODE_OFF first
    if ((FS_Mode_State() == FS_MODE_STATE_USB) || FS_Mode_InApp()) {
        return FS_MODE_REQUEST_NOT_ALLOWED;
    }

    return FS_MODE_REQUEST_ACCEPTED;
}

static FS_Mode_RequestResult_t validate_mode_request(FS_Mode_State_t target_state)
{
    FS_Mode_State_t current_state = FS_Mode_State();

    if (pending_request_busy()) {
        return FS_MODE_REQUEST_BUSY;
    }

    if ((target_state >= FS_MODE_STATE_COUNT) ||
        (target_state == FS_MODE_STATE_USB)) {
        return FS_MODE_REQUEST_INVALID;
    }

    // APP mode is left with DS_CMD_REQUEST_APP_MODE_OFF first
    if ((current_state == FS_MODE_STATE_USB) || FS_Mode_InApp()) {
        return FS_MODE_REQUEST_NOT_ALLOWED;
    }

    if ((current_state == FS_MODE_STATE_SLEEP) ||
        (target_state == FS_MODE_STATE_SLEEP)) {
        return FS_MODE_REQUEST_ACCEPTED;
    }

    return FS_MODE_REQUEST_NOT_ALLOWED;
}

static bool mode_request_from_opcode(uint8_t opcode, FS_Mode_State_t *target_state)
{
    switch (opcode) {
        case DS_CMD_REQUEST_SLEEP:
            *target_state = FS_MODE_STATE_SLEEP;
            return true;
        case DS_CMD_REQUEST_ACTIVE:
            *target_state = FS_MODE_STATE_ACTIVE;
            return true;
        case DS_CMD_REQUEST_START:
            *target_state = FS_MODE_STATE_START;
            return true;
        case DS_CMD_REQUEST_CONFIG:
            *target_state = FS_MODE_STATE_CONFIG;
            return true;
        case DS_CMD_REQUEST_PAIRING:
            *target_state = FS_MODE_STATE_PAIRING;
            return true;
        default:
            return false;
    }
}

static void send_response(uint8_t received_cmd_opcode, uint8_t status,
                          const uint8_t *response_data,
                          uint8_t response_data_len,
                          BLE_TX_Queue_callback_t callback)
{
    uint8_t final_response_packet[3 + MAX_CP_OPTIONAL_RESPONSE_DATA_LEN];
    uint8_t total_response_len = 3;

    final_response_packet[0] = CP_RESPONSE_ID;
    final_response_packet[1] = received_cmd_opcode;
    final_response_packet[2] = status;

    if ((status == CP_STATUS_SUCCESS) && (response_data_len > 0)) {
        if (response_data_len <= MAX_CP_OPTIONAL_RESPONSE_DATA_LEN) {
            memcpy(&final_response_packet[3], response_data, response_data_len);
            total_response_len += response_data_len;
        } else {
            final_response_packet[2] = CP_STATUS_ERROR_UNKNOWN;
            APP_DBG_MSG("DeviceState: Response data too long for cmd %02X\n",
                        received_cmd_opcode);
        }
    }

    SizeDs_Control_Point = total_response_len;
    BLE_TX_Queue_SendTxPacket(CUSTOM_STM_DS_CONTROL_POINT,
                              final_response_packet,
                              total_response_len,
                              &SizeDs_Control_Point,
                              callback);
}
