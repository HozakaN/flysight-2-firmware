# FlySight 2 BLE Interface Developer Documentation

## Overview

This document describes the Bluetooth Low Energy (BLE) interface for the FlySight 2 device. This interface allows applications to interact with the FlySight 2 for file access (reading, writing, deleting files and directories), accessing real-time sensor data, and managing device state.

The interface utilizes standard BLE GATT services where applicable, but primarily relies on custom services for its core functionality. Familiarity with BLE concepts (GATT, Services, Characteristics, UUIDs, Notifications, Writes, Bonding, Security Modes) is recommended.

**Note:** This interface is under active development. Details may change in future firmware versions. This documentation reflects the state based on developer discussions and firmware code (`v2024.11.11.release_candidate` or similar, check `flysight.txt` for exact version).

## Prerequisites

*   **Firmware:** A FlySight 2 unit running firmware version `v2024.11.11.release_candidate` or later is recommended to ensure compatibility with the features described here, especially the pairing mechanism and connection timeout. Firmware updates can be performed via the [online tool](https://flysight.ca/firmware/?include_beta=true). Note that different hardware batches (B1-B5, identifiable via `flysight.txt` or serial number) require specific firmware builds.
*   **BLE Client:** A BLE central device (e.g., smartphone, computer) with a compatible BLE stack and application, supporting secure connections (pairing/bonding) and configurable MTU.

## Core Concepts

### Pairing, Bonding, and Security

FlySight 2 employs BLE security features (bonding and whitelisting) to prevent unauthorized access.

1.  **Pairing Request Mode:**
    *   To initiate pairing with a *new* central device, the FlySight 2 must be put into "Pairing Request Mode".
    *   **Activation:** While the unit is off (Idle Mode, LED is off), perform **two short presses** of the power button.
    *   **Indication:** The **green LED** will pulse slowly (2-second period).
    *   **Advertising:** In this mode, the FlySight advertises as "limited discoverable" and includes specific manufacturer data indicating pairing mode is active (`0xDB0901`, see Advertising section).
    *   **Duration:** Pairing request mode lasts for 30 seconds, or until a BLE connection is established, or until the button is pressed again (which cancels it and returns to Idle).
    *   **Functionality:** While in this mode, *any* central device can connect and initiate pairing/bonding. The whitelist filter is temporarily disabled.

2.  **Whitelisting (Filter Accept List):**
    *   FlySight 2 uses the BLE "filter accept list" (based on the bonded device list). Outside of Pairing Request Mode, it only accepts connections from devices on this list (i.e., devices it has previously bonded with).
    *   **Adding Devices:** When a central device successfully completes the bonding process initiated during Pairing Request Mode, its address/identity is added to the FlySight's internal bonded device list, effectively whitelisting it for future connections.
    *   **Storage:** The bonded device list (including security keys like IRK/ERK) is stored persistently in the FlySight 2's non-volatile memory.
    *   **Capacity:** The BLE stack keeps the list in a fixed area of 2028 bytes, 144 bytes per device with the reduced GATT record the firmware asks for (`SHCI_C2_BLE_INIT_OPTIONS_REDUC_GATTDB_NVM`): 14 devices fit. When a 15th one bonds, the stack erases the 14 others and keeps that one. A device erased that way is not told: it has to forget the FlySight and pair with it again.
    *   **Reconnecting with an identity address:** Bonded devices are also loaded into the controller's resolving list in *device privacy* mode, so a central may reconnect either from a resolvable private address or from its identity address. macOS and Windows connect from their public identity address; in the default *network privacy* mode the controller silently ignores such a request and the central just times out.

3.  **Bonding Process:**
    *   **Initiation:** After connecting to a FlySight 2 in Pairing Request Mode, the central device *must* initiate bonding to establish a secure, encrypted link and be added to the whitelist.
    *   **Security:** FlySight 2 requests **Security Mode 1, Level 2** (Authenticated pairing with encryption, No MITM protection). It uses the **Just Works** association model (as it has NoInput/NoOutput capabilities).
    *   **Triggering Pairing:** Since the peripheral (FlySight) cannot force pairing, the central device must trigger it. A reliable method is to attempt to **read a secure characteristic** (e.g., `FT_Packet_In` UUID `00000002-8e22-4541-9d4c-21edae82ed19`) immediately after connecting. FlySight 2 requires encryption for accessing user data characteristics. This read attempt will fail with an "insufficient authentication/encryption" error from the FlySight's BLE stack, which typically prompts the central device's OS/BLE stack to initiate the pairing/bonding procedure (often showing a system dialog to the user like "Pair with FlySight?").
    *   **Linux (BlueZ):** Reading a secure characteristic is not enough there. BlueZ refuses the "Just Works" pairing, whether triggered by that read or requested with `Device1.Pair`, unless the application has registered a pairing agent (`org.bluez.AgentManager1.RegisterAgent`); without one the adapter is not even bondable. With an agent registered, call `Device1.Pair` after connecting. Measured with BlueZ 5.72: without an agent the FlySight reports a failed pairing (reason `0x0c`) and closes the link at the 30-second timeout.
    *   **Windows (WinRT):** Reading a secure characteristic is not enough there either. The read fails at once with "insufficient encryption" (ATT error `0x0F`) and Windows starts no pairing by itself. The application has to ask for it after connecting, with `DeviceInformationCustomPairing.PairAsync(DevicePairingKinds.ConfirmOnly)` and a `PairingRequested` handler that accepts; no window is shown. Measured on Windows 11 (build 26200): after the refused read the FlySight sees no pairing at all, and the explicit request pairs in 0.7 s.
    *   **Completion:** Once pairing is complete, the central device should store the bonding information (keys) provided by the BLE stack for future use. The FlySight stores the central's identity.

4.  **Reconnecting:**
    *   Once a central device is bonded and whitelisted, it can reconnect to the FlySight 2 even when the FlySight is *not* in Pairing Request Mode (e.g., when the LED is off or solid green), provided the FlySight is advertising (typically in slow advertising mode).
    *   The connection attempt will use the stored security keys to establish an encrypted link automatically. No user interaction (like button presses on the FlySight) is needed for reconnection.

5.  **Resetting BLE Security:**
    *   **Purpose:** To clear existing bonds if connection issues arise or if the user wants to remove access for previously paired devices.
    *   **FlySight Side:**
        *   Connect the FlySight 2 via USB.
        *   Edit the `FLYSIGHT.TXT` file and set `Reset_BLE = 1`. Save the file.
        *   Eject and unplug the FlySight. The BLE bond list and keys (IRK/ERK) are cleared when the device restarts after unplugging. The `Reset_BLE` value will be automatically set back to `0` in `FLYSIGHT.TXT`.
        *   Alternatively, deleting `flysight.txt` entirely will cause it to be recreated with defaults, including `Reset_BLE = 1`, triggering a reset on the next boot.
    *   **Central Device Side:** Crucially, you must also **"forget" or "unpair"** the FlySight device in the central device's system Bluetooth settings. This clears the stored keys on the central side. Simply clearing app cache or restarting Bluetooth may not be sufficient.
    *   **Hardware Reset (10s Hold):** This forces a processor reset but does *not* clear the BLE bonding information on its own. It's useful for recovering from a stuck state but should be used *in conjunction* with the `Reset_BLE` flag method for a full security reset.

6.  **Connection Timeout & Ping:**
    *   **Timeout:** FlySight 2 implements a **30-second** inactivity timeout (`TIMEOUT_MSEC`). If no BLE *write* activity occurs on the `FT_Packet_In` characteristic for this duration, the FlySight will terminate the connection (disconnect reason `0x13`, Remote User Terminated Connection).
    *   **Keep-Alive:** To maintain a connection during periods of inactivity (e.g., user browsing files in the app, waiting between commands), the central application **must** send a command to the `FT_Packet_In` characteristic at least once every 30 seconds.
    *   **Ping Command:** A dedicated "ping" command (`0xfe`) can be used for this. Writing `0xfe` to `FT_Packet_In` resets the timer and elicits an ACK (`0xf1 fe`) response on `FT_Packet_Out`. A recommended interval is every 15 seconds.
    *   **Implicit Reset:** *Any* successful write to `FT_Packet_In` (including file transfer commands) also resets the 30-second timeout timer.

### Device States and BLE Availability

The FlySight 2's operational mode affects BLE service availability, primarily due to resource contention (SD card access). BLE connection itself is generally possible in most states if the device is whitelisted and advertising. The current device mode can be read (and indicated) via the `DS_Mode` characteristic in the `Device_State` service.

*   **Idle Mode (LED Off):** Default low-power state. BLE is active (slow advertising). Full BLE functionality (File Transfer, Real-time Data subscription, State Control) is available. This is the **required** mode for file system operations via BLE.
*   **Active Mode (Green LED):** GNSS active, logging, audio feedback. Entered via a ~1s power button press from Idle.
    *   Real-time data (`SD_GNSS_Measurement`) notifications are available if subscribed.
    *   **File Transfer (File_Transfer service) is UNAVAILABLE** due to potential SD card conflicts with logging. Commands will likely return NAK (`0xf0`).
*   **Config Selection Mode (Orange LED):** Entered via short press then long press from Idle. BLE connection may be possible, but file transfer is unavailable.
*   **USB Mode (Red/Green LED):** Mass Storage Device mode. BLE connection may be possible, but **File Transfer (File_Transfer service) is UNAVAILABLE** due to USB using the file system.
    *   BLE does not initiate USB attach/detach. Device State reset, firmware-install, and mode-control commands are rejected while USB mode is active.
    *   In [fast_usb mode](#fast_usb-mode-usb-serial-cli), USB is a serial port instead of a disk: the file system stays with the FlySight, and **File Transfer is available** while plugged in.
*   **Firmware Update Mode (Orange LED when plugged in):** Bootloader mode. BLE is inactive.
*   **Pairing Request Mode (Pulsing Green LED):** Temporary mode (30s) entered via double-press from Idle. Allows connection from *any* device to initiate pairing. File transfer might be available after pairing is complete *within* this mode, but it's generally expected the app will proceed after pairing without extensive file ops immediately.
*   **Start Mode (Orange LED):** Special mode for synchronized start timing. Entered via a ~1s power button press from Idle if `Active_Mode` in `flysight.txt` is set to `1`.
    *   Real-time data (`SD_GNSS_Measurement`) notifications are available if subscribed.
    *   **File Transfer (File_Transfer service) is UNAVAILABLE.**
    *   Starter Pistol service (`SP_Control_Point`, `SP_Result`) is active.
*   **APP Mode (Pulsing Orange LED):** Entered only by a command of a connected application (`DS_Control_Point`, see [APP Mode](#app-mode)). The application gives its settings in this mode; nothing runs yet. File transfer is available, as in Idle mode.
*   **APP Mode, armed (as Active Mode):** Active mode run with the settings of the application. Real-time data is sent as in Active mode. **File Transfer is UNAVAILABLE.**

### Advertising Details

*   **Modes:** Fast advertising (100ms interval for 30s after reset/button press), then Slow advertising (2.5s interval). Uses Limited Discoverable in Pairing Request Mode, Undirected Connectable otherwise.
*   **Address:** Uses Random Private Resolvable Addresses (RPA). Central devices should support RPAs. Issues were observed when a central tried using Random Static Address after pairing.
*   **Manufacturer Specific Data (Adv. Packet Payload):**
    *   Format: `[Length: 0x04] [Type: 0xFF] [Manuf. ID LSB: 0xDB] [Manuf. ID MSB: 0x09] [Status Byte: 0x00 or 0x01]`
    *   Manufacturer ID: `0x09DB` (Bionic Avionics Inc.)
    *   **Status Byte:**
        *   `0x00`: Normal operation (not in pairing request mode).
        *   `0x01`: **In Pairing Request Mode.**
    *   Use this data to filter scans specifically for FlySight 2 devices and identify those ready for initial pairing.

## BLE Services and Characteristics

### Control Point Protocol (Common for SD, SP, DS Control Points)

Control Point characteristics in the Sensor_Data, Starter_Pistol, and Device_State services follow a common request/response pattern.

*   **Request (Central to FlySight):**
    *   Write to the respective Control Point characteristic.
    *   Format: `[Command Opcode (uint8)] [Optional Parameters...]`
*   **Response (FlySight to Central):**
    *   Sent via an **Indication** on the same Control Point characteristic when the client has enabled indications and a response is expected.
    *   Device State terminal/mode commands may also be written blind. If indications are disabled and the command is accepted, FlySight schedules the requested action without sending a response.
    *   Format: `[Response ID (0xF0)] [Request Opcode (echoed)] [Status (uint8)] [Optional Response Data...]`
    *   **Status Codes (`CP_STATUS_*`):**
        *   `0x01`: Success (`CP_STATUS_SUCCESS`)
        *   `0x02`: Command Not Supported (`CP_STATUS_CMD_NOT_SUPPORTED`)
        *   `0x03`: Invalid Parameter (`CP_STATUS_INVALID_PARAMETER`)
        *   `0x04`: Operation Failed (`CP_STATUS_OPERATION_FAILED`)
        *   `0x05`: Operation Not Permitted (`CP_STATUS_OPERATION_NOT_PERMITTED`)
        *   `0x06`: Busy (`CP_STATUS_BUSY`)
        *   Other values: Error Unknown or specific error.
    *   Max length of `Optional Response Data` is 17 bytes (`MAX_CP_OPTIONAL_RESPONSE_DATA_LEN`).

### 1. File_Transfer Service

Provides serial-like file system operations. Requires bonding. File operations only functional in Idle Mode.

*   **Service UUID:** `00000000-cc7a-482a-984a-7f2ed5b3e58f`
*   **Characteristics:**

    *   **`FT_Packet_Out` (Transmit from FlySight)**
        *   UUID: `00000001-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Notify**
        *   Permissions: Encrypted Read/Write required for CCCD (Client Characteristic Configuration Descriptor) to enable notifications.
        *   Usage: Sends data packets (`0x10`), file info packets (`0x11`), and ACK/NAK responses (`0xf1`/`0xf0`, `0x12`) *from* FlySight *to* the central device via notifications. Central must enable notifications on this characteristic after connecting and bonding.
        *   Max Length: 244 bytes (`SizeFt_Packet_Out`) - Note: Effective length depends on negotiated MTU.

    *   **`FT_Packet_In` (Receive by FlySight)**
        *   UUID: `00000002-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **WriteWithoutResponse, Read**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Receives commands and file data *from* the central device *to* the FlySight.
            *   Uses WriteWithoutResponse for speed. Reliability via application-layer ACKs and GBN ARQ.
            *   Reading this characteristic can be used to trigger the pairing process after initial connection in Pairing Request Mode.
            *   *Any* write to this characteristic resets the 30s connection inactivity timer.
        *   Max Length: 244 bytes (`SizeFt_Packet_In`) - Note: Effective length depends on negotiated MTU.

#### File Transfer Command Protocol

Packets sent over `FT_Packet_In` (WriteWithoutResponse) and received via notifications on `FT_Packet_Out`.

**Packet Format:** `[Command Byte (uint8)] [Payload...]`

**Commands from Central to FlySight (Write to `FT_Packet_In`):**

| Opcode | Command Name         | Payload Format                                                        | Notes                                                                              |
| :----- | :------------------- | :-------------------------------------------------------------------- | :--------------------------------------------------------------------------------- |
| `0x01` | Delete File/Dir    | `Path (null-terminated string)`                                       |                                                                                    |
| `0x02` | Read File            | `Offset_multiplier (uint32_t), Stride_minus_1_multiplier (uint32_t), Path (null-terminated string)` | Opens file for reading. `Offset = Offset_multiplier * FRAME_LENGTH`. `Stride = (Stride_minus_1_multiplier + 1) * FRAME_LENGTH`. Path follows stride. |
| `0x03` | Write File (Open)    | `Path (null-terminated string)`                                       | Opens/Creates (overwrites) file for writing. FlySight will be ready to receive file data chunks via `0x10` command. |
| `0x04` | Create Directory     | `Path (null-terminated string)`                                       |                                                                                    |
| `0x05` | List Directory       | `Path (null-terminated string)`                                       |                                                                                    |
| `0x10` | File Data (Write Chunk)| `PacketCounter (uint8), DataBytes (...)`                              | Chunk of file data sent by Central to FS during write. Max data length = MTU - 3. Requires `0x12` ACK from FS. |
| `0x12` | ACK File Data Packet | `PacketCounter (uint8)`                                               | Acknowledges receipt of packet `0x10` (during read from FS).                       |
| `0xfe` | Ping                 | (None)                                                                | Keeps connection alive. Resets 30s timeout.                                        |
| `0xff` | Cancel Transfer      | (None)                                                                | Cancels ongoing Read/Write/List operation.                                         |

*Deprecated Commands (since ~v2024.09.29):*
*   `0x00`: Create File. Use Write File (`0x03` with path) instead; it now creates/overwrites. Sending `0x00` may return NAK.

**Responses/Data from FlySight to Central (Notify on `FT_Packet_Out`):**

| Opcode | Response Name         | Payload Format                                                            | Notes                                                                                    |
| :----- | :-------------------- | :------------------------------------------------------------------------ | :--------------------------------------------------------------------------------------- |
| `0x10` | File Data (Read Chunk)| `PacketCounter (uint8), DataBytes (...)`                                  | Chunk of file data sent by FS *to* Central during read. Max data length = MTU - 3. Zero-length data signals EOF. Requires `0x12` ACK from Central. |
| `0x11` | File Info             | `PacketCounter (uint8), Size (uint32_t), Date (uint16), Time (uint16), Attributes (uint8), Name (13 bytes, null-padded)` | One packet per dir entry. `Name[0]==0` signals end of list. Date/Time format per FATFS standard. |
| `0x12` | ACK File Data Packet  | `PacketCounter (uint8)`                                                   | Acknowledges receipt of packet `0x10` (during write to FS).                               |
| `0xf0` | NAK                   | `OriginalCommand (uint8)`                                                 | Command failed (e.g., file busy, not found, invalid).                                      |
| `0xf1` | ACK                   | `OriginalCommand (uint8)`                                                 | Command initiation successful (e.g., file opened, ping received, dir opened, delete OK). |

*(Note: All multi-byte integers are Little Endian unless specified otherwise. `FRAME_LENGTH` is 242 from `crs.c`)*

#### Go-Back-N ARQ for Reliable File Transfer

*   **Purpose:** Ensure reliable transfer over unreliable `WriteWithoutResponse` and `Notify`.
*   **Applies To:**
    *   Reading from FlySight: Central sends `0x02` (Read File), FlySight sends `0x10` (File Data Read Chunk) packets.
    *   Writing to FlySight: Central sends initial `0x03` (Write File Open), then Central sends `0x10` (File Data Write Chunk) packets.
*   **Window Size:** 8 packets (`FS_CRS_WINDOW_LENGTH`). The sender can send up to 8 data packets before needing an ACK for the first one.
*   **Packet Counter:** A **1-byte** counter included in each `0x10` data packet (both directions). Increments modulo 256 (wraps 0xff -> 0x00).
*   **Acknowledgement (`0x12`):** The **receiver** of `0x10` data packets sends an `0x12` ACK (containing the received packet's counter) back to the **sender** for *each* `0x10` data packet successfully received *in the expected sequence*.
*   **Timeout & Retransmission:**
    *   The **sender** of `0x10` data packets uses a timeout (`TX_TIMEOUT_MSEC` = 200ms for reads from FS; `RX_TIMEOUT_MSEC` = 10000ms for FS waiting for data from central during a write).
    *   If the sender doesn't receive the expected `0x12` ACK within its timeout, it assumes the data packet or its ACK was lost.
    *   It **goes back** and retransmits all packets starting from the first unacknowledged one.
    *   The receiver discards any duplicate or out-of-order packets based on the packet counter.
*   **End of Transfer:**
    *   **Reading from FS:** FlySight signals EOF by sending a final `0x10` data packet with a payload containing only the packet counter (data length of 1).
    *   **Writing to FS:** Central signals EOF by sending a final `0x10` data packet with a payload containing only the packet counter (data length of 1, indicating zero actual data bytes).
    *   The receiver still ACKs this final zero-data-length packet.
*   **Cancel:** Sending `0xff` to `FT_Packet_In` aborts the current transfer state on FlySight.

**Revised Flow (Writing to FlySight):**
1.  Central sends `0x03 [Path]` to `FT_Packet_In` to open/create the file.
2.  FlySight, if successful, sends `0xf1 03` (ACK) on `FT_Packet_Out`. FlySight is now ready to receive file data chunks.
3.  Central sends a window of `0x10 [PacketCounter] [DataBytes]` packets to `FT_Packet_In`.
4.  FlySight receives `0x10` packets. For each valid sequential packet, it writes data and sends `0x12 [PacketCounter]` ACK on `FT_Packet_Out`.
5.  Repeat until entire file is sent, ending with a `0x10 [PacketCounter]` (zero data bytes) packet.

### 2. Sensor_Data Service

Provides live GNSS data when FlySight is in Active Mode or Start Mode. Requires bonding.

*   **Service UUID:** `00000001-cc7a-482a-984a-7f2ed5b3e58f`
*   **Characteristics:**

    *   **`SD_GNSS_Measurement` (Position/Velocity/etc.)**
        *   UUID: `00000000-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Read, Notify**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Streams selected GNSS data fields. Updates at the rate set in `config.txt` (or by the application, in APP mode) *only when FlySight is in Active Mode, Start Mode or armed APP Mode*. Central must enable notifications. Reading can trigger pairing. The specific fields included are controlled by a bitmask set via `SD_Control_Point`.
        *   Max Length: 44 bytes (`SizeSd_Gnss_Measurement`). Actual length depends on the fields enabled by the mask.
        *   **Data Format (Variable Length, Little Endian):**
            *   Byte 0: `current_mask` (uint8). A bitmask indicating which fields are *actually present* in this specific notification packet. This mask is a subset of or equal to the mask set by `SD_Control_Point`.
                *   `0x80` (`GNSS_BLE_BIT_TOW`): Time of Week included.
                *   `0x40` (`GNSS_BLE_BIT_WEEK`): Week Number included (Not yet implemented in firmware).
                *   `0x20` (`GNSS_BLE_BIT_POSITION`): Position (Lon, Lat, HAE) included.
                *   `0x10` (`GNSS_BLE_BIT_VELOCITY`): Velocity (VelN, VelE, VelD) included.
                *   `0x08` (`GNSS_BLE_BIT_ACCURACY`): Accuracy (HAcc, VAcc, SAcc) included.
                *   `0x04` (`GNSS_BLE_BIT_NUM_SV`): Number of Satellites included.
            *   **Following Bytes (order matters if present, based on `current_mask`):**
                *   If `GNSS_BLE_BIT_TOW` is set: `iTOW` (uint32_t). GNSS Time of Week (ms). (4 bytes)
                *   If `GNSS_BLE_BIT_WEEK` is set: (Data for week number - TBD)
                *   If `GNSS_BLE_BIT_POSITION` is set:
                    *   `Longitude` (int32_t). Degrees * 1e7. (4 bytes)
                    *   `Latitude` (int32_t). Degrees * 1e7. (4 bytes)
                    *   `hMSL` (int32_t). Height above Mean Sea Level (mm). (4 bytes)
                *   If `GNSS_BLE_BIT_VELOCITY` is set:
                    *   `velN` (int32_t). Velocity North (mm/s). (4 bytes)
                    *   `velE` (int32_t). Velocity East (mm/s). (4 bytes)
                    *   `velD` (int32_t). Velocity Down (mm/s). (4 bytes)
                *   If `GNSS_BLE_BIT_ACCURACY` is set:
                    *   `hAcc` (uint32_t). Horizontal Accuracy Estimate (mm). (4 bytes)
                    *   `vAcc` (uint32_t). Vertical Accuracy Estimate (mm). (4 bytes)
                    *   `sAcc` (uint32_t). Speed Accuracy Estimate (mm/s). (4 bytes)
                *   If `GNSS_BLE_BIT_NUM_SV` is set:
                    *   `numSV` (uint8_t). Number of satellites in solution. (1 byte)
        *   Default Mask: `0xB0` (iTOW, Position, Velocity).

    *   **`SD_Control_Point`**
        *   UUID: `00000006-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Write, Indicate**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Used to control which data fields are included in the `SD_GNSS_Measurement` characteristic notifications. Also used to retrieve the current mask. Central enables indications if responses are desired.
        *   Max Length: 20 bytes (`SizeSd_Control_Point`). Variable length.
        *   **Write Operations (Central to FlySight):**
            *   Byte 0: Opcode
                *   `0x01` (`SD_CMD_SET_GNSS_BLE_MASK`): Set the data mask for `SD_GNSS_Measurement`.
                    *   Payload: `[new_mask (uint8)]`. (Total length: 2 bytes)
                *   `0x02` (`SD_CMD_GET_GNSS_BLE_MASK`): Request the current data mask.
                    *   Payload: (None). (Total length: 1 byte)
        *   **Indication Responses (FlySight to Central, if indications enabled):**
            *   Format: `[0xF0 (CP_RESPONSE_ID)] [Request Opcode] [Status] [Optional Data]`
            *   For `SD_CMD_SET_GNSS_BLE_MASK (0x01)`:
                *   Success: `[0xF0] [0x01] [0x01 (CP_STATUS_SUCCESS)]`
                *   Invalid Param: `[0xF0] [0x01] [0x03 (CP_STATUS_INVALID_PARAMETER)]`
            *   For `SD_CMD_GET_GNSS_BLE_MASK (0x02)`:
                *   Success: `[0xF0] [0x02] [0x01 (CP_STATUS_SUCCESS)] [current_mask (uint8)]`
                *   Invalid Param: `[0xF0] [0x02] [0x03 (CP_STATUS_INVALID_PARAMETER)]`
            *   For unknown command:
                *   `[0xF0] [Received Opcode] [0x02 (CP_STATUS_CMD_NOT_SUPPORTED)]`

### 3. Starter_Pistol Service

Used for synchronized start timing in specific scenarios (e.g., BASE race). Only active in Start Mode. Requires bonding.

*   **Service UUID:** `00000002-cc7a-482a-984a-7f2ed5b3e58f`
*   **Characteristics:**

    *   **`SP_Control_Point`**
        *   UUID: `00000003-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Write, Indicate**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Sends control commands to the start pistol feature. Indications provide feedback.
        *   Max Length: 20 bytes (`SizeSp_Control_Point`). Variable length.
        *   **Write Operations (Central to FlySight):**
            *   Byte 0: Opcode
                *   `0x01` (`SP_CMD_START_COUNTDOWN`): Initiate the start sequence (countdown and tone).
                    *   Payload: (None). (Total length: 1 byte)
                *   `0x02` (`SP_CMD_CANCEL_COUNTDOWN`): Cancel an ongoing start sequence.
                    *   Payload: (None). (Total length: 1 byte)
        *   **Indication Responses (FlySight to Central, if indications enabled):**
            *   Format: `[0xF0 (CP_RESPONSE_ID)] [Request Opcode] [Status]` (No optional data for these commands)
            *   For `SP_CMD_START_COUNTDOWN (0x01)`:
                *   Success: `[0xF0] [0x01] [0x01 (CP_STATUS_SUCCESS)]`
                *   Busy: `[0xF0] [0x01] [0x06 (CP_STATUS_BUSY)]`
                *   Not Permitted: `[0xF0] [0x01] [0x05 (CP_STATUS_OPERATION_NOT_PERMITTED)]`
                *   Invalid Param (if payload was not empty): `[0xF0] [0x01] [0x03 (CP_STATUS_INVALID_PARAMETER)]`
            *   For `SP_CMD_CANCEL_COUNTDOWN (0x02)`:
                *   Success: `[0xF0] [0x02] [0x01 (CP_STATUS_SUCCESS)]`
                *   Not Permitted: `[0xF0] [0x02] [0x05 (CP_STATUS_OPERATION_NOT_PERMITTED)]`
                *   Invalid Param (if payload was not empty): `[0xF0] [0x02] [0x03 (CP_STATUS_INVALID_PARAMETER)]`
            *   For unknown command:
                *   `[0xF0] [Received Opcode] [0x02 (CP_STATUS_CMD_NOT_SUPPORTED)]`

    *   **`SP_Result`**
        *   UUID: `00000004-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Read, Indicate**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Provides results from the start pistol function (e.g., precise start time captured by GNSS EXTINT).
        *   Length: 9 bytes (`SizeSp_Result`). Data format (from `Custom_Start_Update`): `Year (u16), Month (u8), Day (u8), Hour (u8), Min (u8), Sec (u8), ms (u16)`. All Little Endian.

### 4. Device_State Service

Provides information about the device's current operational state and allows for state control. Requires bonding.

*   **Service UUID:** `00000003-cc7a-482a-984a-7f2ed5b3e58f`
*   **Characteristics:**

    *   **`DS_Mode`**
        *   UUID: `00000005-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Read, Indicate**
        *   Permissions: Encrypted Read required.
        *   Usage: Exposes the current operational mode of the FlySight 2. Central can read this or subscribe to indications to be informed of mode changes. With indications on, a read is also answered by an indication of the same value, which is not a change of mode.
        *   Length: 1 byte (`SizeDs_Mode`).
        *   **Mode Values (corresponds to `FS_Mode_State_t` enum):**
            | Value | Mode Name        | Description                                     |
            | :---- | :--------------- | :---------------------------------------------- |
            | `0x00`| SLEEP            | Idle, low power. File access available.         |
            | `0x01`| ACTIVE           | GNSS logging, audio feedback. No file access.   |
            | `0x02`| CONFIG           | Configuration selection mode. No file access.   |
            | `0x03`| USB              | USB Mass Storage mode. No file access.          |
            | `0x04`| PAIRING          | BLE pairing request mode.                       |
            | `0x05`| START            | Starter pistol mode. No file access.            |
            | `0x06`| APP              | APP mode, disarmed: the application gives its settings. File access available. |
            | `0x07`| APP_ARMED        | APP mode, armed: active mode with the settings of the application. No file access. |

    *   **`DS_Control_Point`**
        *   UUID: `00000007-8e22-4541-9d4c-21edae82ed19`
        *   Properties: **Write, Indicate**
        *   Permissions: Encrypted Read/Write required.
        *   Usage: Device information, reset/install requests, mode requests, and [APP Mode](#app-mode). Central enables indications if it wants an accepted/rejected response. Terminal and mode requests do not require indications; they may be written blind.
        *   Max Length: 20 bytes (`SizeDs_Control_Point`). Variable length.
        *   **Write Operations (Central to FlySight):**
            *   Byte 0: Opcode

                | Opcode | Command                | Payload                                   | Accepted in            | Response data |
                | :----- | :--------------------- | :---------------------------------------- | :--------------------- | :------------ |
                | `0x01` | `DS_CMD_GET_FW_VERSION`| (none)                                    | any mode               | firmware version, ASCII |
                | `0x02` | `DS_CMD_REBOOT_DEVICE` | (none)                                    | any mode but USB and APP | (none); the FlySight returns to sleep, then resets |
                | `0x03` | `DS_CMD_GET_DEVICE_ID` | (none)                                    | any mode               | device ID, 24 hexadecimal digits, ASCII |
                | `0x04` | `DS_CMD_INSTALL_UPLOADED_FIRMWARE` | (none)                        | any mode but USB and APP | (none); the FlySight returns to sleep, writes `STANDALONE_LOADER_DWL_REQ` to the bootloader mailbox, then resets |
                | `0x10` | `DS_CMD_REQUEST_SLEEP` | (none)                                    | any mode but USB and APP | (none) |
                | `0x11` | `DS_CMD_REQUEST_ACTIVE`| (none)                                    | SLEEP                  | (none) |
                | `0x12` | `DS_CMD_REQUEST_START` | (none)                                    | SLEEP                  | (none) |
                | `0x13` | `DS_CMD_REQUEST_CONFIG`| (none)                                    | SLEEP                  | (none) |
                | `0x14` | `DS_CMD_REQUEST_PAIRING`| (none)                                   | SLEEP                  | (none) |
                | `0x20` | `DS_CMD_REQUEST_APP_MODE_ON` | (none)                                    | SLEEP                  | (none) |
                | `0x21` | `DS_CMD_APP_SET_PARAM` | one line of `config.txt`, ASCII, 1 to 19 bytes, no terminator | APP, APP_ARMED | (none) |
                | `0x22` | `DS_CMD_APP_ARM`       | (none), or the id of who arms, printable ASCII, 1 to 19 bytes, no terminator | APP | (none) |
                | `0x23` | `DS_CMD_APP_DISARM`    | (none)                                    | APP_ARMED              | (none) |
                | `0x24` | `DS_CMD_REQUEST_APP_MODE_OFF` | (none)                                    | APP                    | (none) |
                | `0x25` | `DS_CMD_APP_GET_PARAM` | name of a setting, ASCII, 1 to 19 bytes, no terminator | APP, APP_ARMED | its lines, in one or more responses |
                | `0x26` | `DS_CMD_APP_GET_PARAMS`| (none)                                    | APP, APP_ARMED         | the lines of every setting, in several responses |
                | `0x27` | `DS_CMD_APP_GET_ARM_HISTORY` | (none)                              | any mode               | the last arms, newest first, in one or more responses |

            *   USB mode is not requestable over BLE. USB entry/exit remains controlled by VBUS and the USB host.
            *   APP mode is left explicitly: in APP and APP_ARMED, `0x02`, `0x04` and `0x10` to `0x14` are answered `CP_STATUS_OPERATION_NOT_PERMITTED`. An application sends `DS_CMD_REQUEST_APP_MODE_OFF` first (after `DS_CMD_APP_DISARM` when armed).
        *   **Indication Responses (FlySight to Central, if indications enabled):**
            *   Format: `[0xF0 (CP_RESPONSE_ID)] [Request Opcode] [Status] [Optional Data]`
            *   Query commands return optional data on success.
            *   `0x01` (`CP_STATUS_SUCCESS`): done, or for reset/install/mode requests and the APP mode commands that change the mode, accepted. A reset or install is started after response progress or a short fallback timeout.
            *   `0x02` (`CP_STATUS_CMD_NOT_SUPPORTED`): unknown opcode.
            *   `0x03` (`CP_STATUS_INVALID_PARAMETER`): a payload where none is expected, or a setting that is refused (see [APP Mode](#app-mode)).
            *   `0x05` (`CP_STATUS_OPERATION_NOT_PERMITTED`): the request is not allowed from the current mode or by policy, including all reset/install/mode requests while USB mode or APP mode is active.
            *   `0x06` (`CP_STATUS_BUSY`): another reset/install/mode request or APP mode command is still being carried out, the responses of a reading of settings or of the history of the arms are still going out, or a file transfer is using the microSD card. Try again.

#### APP Mode

APP mode lets a connected application run the FlySight with its own configuration, without `config.txt`. In APP mode no configuration file is read: the configuration starts from the initial one of the firmware (the values the firmware has before it reads any file), and only the settings the application gives change it. Nothing is written to the microSD card: when APP mode ends, the FlySight is back to its files, and a link lost at any moment leaves no file to put back.

**Lifecycle:**

```
SLEEP --REQUEST_APP_MODE_ON--> APP --APP_ARM--> APP_ARMED
                        ^                   |
                        +----APP_DISARM-----+
APP --REQUEST_APP_MODE_OFF--> SLEEP

APP_SET_PARAM, APP_GET_PARAM, APP_GET_PARAMS: in APP and APP_ARMED
APP_GET_ARM_HISTORY: in any mode
```

1.  `DS_CMD_REQUEST_APP_MODE_ON` (from SLEEP). The FlySight enters APP mode with the initial configuration of the firmware: `DS_Mode` becomes `0x06` and the LED pulses orange.
2.  `DS_CMD_APP_SET_PARAM`, once per setting. The settings are applied at the next `APP_ARM`.
3.  `DS_CMD_APP_ARM`, with the id of the application if it gives one (see [Who armed](#who-armed)). The FlySight applies the settings given until then and starts Active mode with them (new session, logging, audio, real-time data): `DS_Mode` becomes `0x07`.
4.  Armed, settings can still be given: they wait for the next `APP_ARM` and do not change the running session.
5.  `DS_CMD_APP_DISARM`. Active mode stops, the session is closed, and `DS_Mode` is `0x06` again. The next `APP_ARM` starts a new session with every setting given so far.
6.  `DS_CMD_REQUEST_APP_MODE_OFF` (disarmed only). APP mode ends, the configuration of the files is back, and `DS_Mode` becomes `0x00`.

**The response and `DS_Mode`.** `CP_STATUS_SUCCESS` to `REQUEST_APP_MODE_ON`, `APP_ARM`, `APP_DISARM` or `REQUEST_APP_MODE_OFF` means the command is accepted; the FlySight then changes mode and indicates the new `DS_Mode`. An application should wait for that indication before its next command (a command sent before it is answered `CP_STATUS_BUSY`, and settings are refused). If the change could not be made (the USB cable was plugged in meanwhile, for example), `DS_Mode` is indicated again with the mode the FlySight stayed in. `APP_ARM` is answered `CP_STATUS_BUSY` while a file transfer uses the microSD card, since the session needs it.

**Settings.** The payload of `DS_CMD_APP_SET_PARAM` is one line of `config.txt`, with its names, its units and its ranges: `Rate: 100` or `Rate 100` (the second form leaves room for longer values: `Alarm_File 12345678` fits in 19 bytes). A comment after `;` is ignored. A setting is refused with `CP_STATUS_INVALID_PARAMETER`, and nothing changes, when its name is unknown (names are case sensitive), its value is out of the range `config.txt` accepts, or a number is not written as one (`Rate: 100x`).

*   Lists (`Alarm_Elev`, `Win_Top`, `Sp_Mode`, `AL_Line`) are empty in the initial configuration. The first item the application gives of a list, since `REQUEST_APP_MODE_ON` or since the last `APP_ARM`, replaces that list; the next items are added to it. To change a list, give it whole again. An attribute (`Alarm_Type`, `Alarm_File`, `Win_Bottom`, `Sp_Units`, `Sp_Dec`, `AL_Units`, `AL_Dec`) applies to the last item the application gave, and is refused before the application has given an item of that list.
*   `Device_ID` does not fit in 19 bytes: navigation stays off in APP mode.
*   Settings stay until APP mode ends: an application that wants to start from the initial configuration again sends `REQUEST_APP_MODE_OFF` and `REQUEST_APP_MODE_ON`.

**Reading the settings.** `DS_CMD_APP_GET_PARAM` reads one setting, named in its payload (`Rate`), and `DS_CMD_APP_GET_PARAMS` all of them, as the application builds them: the settings given since `REQUEST_APP_MODE_ON`, on top of the initial configuration, whether they are applied yet or not. They come as lines of text, one per setting, `Name value\n` in the units of `config.txt` (`Rate 200\n`), in the order of `config.txt`, a list item after item (`Alarm_Elev`, `Alarm_Type`, `Alarm_File`, then the next alarm). A text that is empty (`Init_File`, `AL_ID`) and an empty list have no line. Given back with `DS_CMD_APP_SET_PARAM` after `REQUEST_APP_MODE_ON`, the lines make the same configuration.

*   The text is cut into as many responses as it takes, all with the opcode of the request and `CP_STATUS_SUCCESS`: every response but the last carries 17 bytes of text, and the last carries fewer, none if need be. An application puts the text of the responses together until one carries fewer than 17 bytes.
*   `DS_CMD_APP_GET_PARAMS` gives about 50 lines (about 700 bytes, some 40 responses). Until its last response, a setting or another reading is answered `CP_STATUS_BUSY`.
*   A name that is not a setting is answered `CP_STATUS_INVALID_PARAMETER`. `Window` is not one: it is read as `Win_Above` and `Win_Below`.

**A lost link.** Disarmed, APP mode ends with the link, as if `REQUEST_APP_MODE_OFF` had been sent. Armed, the FlySight goes on with the settings of the application (a jump is never cut short by a lost link) until a reconnected application sends `APP_DISARM`, or the button is held as in Active mode. The [connection timeout](#pairing-bonding-and-security) applies in APP mode too: an application that stays connected writes the ping (`0xfe`) to `FT_Packet_In` at least every 30 seconds, otherwise the FlySight closes the link.

**The button.** Disarmed, a press ends APP mode. Armed, holding it ends APP mode, as it ends Active mode.

**The log.** When APP mode is armed and logging is enabled, the event file of the session lists the number of the arm (`APP arm: 3`, as in the [history](#who-armed)), who armed it (`APP armed by: phone-1`; no line for an arm without an id), and the configuration it runs with, one `APP setting: Rate 100` line per setting, as `DS_CMD_APP_GET_PARAMS` gives them.

##### Who armed

Armed, the FlySight goes on through a lost link, and several applications can drive it: one that (re)connects and finds `DS_Mode` = `APP_ARMED` needs to know whether the jump running is its own. So `DS_CMD_APP_ARM` takes an id of who arms, and the FlySight keeps a history of the last arms, which any application can read.

**The id.** The payload of `DS_CMD_APP_ARM` is the id, chosen by the application: printable ASCII (`0x20` to `0x7E`), 1 to 19 bytes, no terminator (`22 70 68 6F 6E 65 2D 31` arms as `phone-1`). The FlySight does not interpret it; an application that wants to recognise its own jump puts in it what it needs (its name, a number of its own for the jump). Without a payload, the arm has an empty id, and `DS_CMD_APP_ARM` behaves as before the ids existed. An id that is longer than 19 bytes, or holds a byte outside `0x20` to `0x7E`, is answered `CP_STATUS_INVALID_PARAMETER`, and nothing is armed.

**The history.** The FlySight keeps the last 8 arms, in RAM. Each arm has:

*   a **number**: the arms counted since the FlySight started, 1 for the first one (a `uint16`, which wraps to 0 after 65535). A number that is smaller than the one an application saw before means the FlySight has restarted since, and the history it saw is gone.
*   a **state**, how it stands or how it ended:

    | Value | State      | Meaning |
    | :---- | :--------- | :------ |
    | `0x01`| `ARMED`    | The arm that runs now. Only the newest arm can be `ARMED`, and it is exactly when `DS_Mode` is `APP_ARMED`. |
    | `0x02`| `DISARMED` | Ended by `DS_CMD_APP_DISARM`, from whichever application sent it. |
    | `0x03`| `BUTTON`   | Ended by the button, held as in Active mode: APP mode ended with it, and `DS_Mode` went to `SLEEP`. |

    An application should treat any other value as an arm that has ended in a way it does not know.
*   the **id** given with `DS_CMD_APP_ARM`, empty if there was none.

What changes the history, and what does not:

| Event | The history |
| :---- | :---------- |
| `DS_CMD_APP_ARM` accepted | A new arm, `ARMED`, is added in front once the mode has changed (`DS_Mode` = `APP_ARMED`). When 8 arms are kept, the oldest is forgotten. |
| `DS_CMD_APP_DISARM` | The arm that runs becomes `DISARMED`. |
| The button held while armed | The arm that runs becomes `BUTTON`. |
| A lost link | Nothing: the arm goes on, and stays `ARMED`. |
| `DS_CMD_REQUEST_APP_MODE_OFF`, a lost link or a press while disarmed | Nothing: APP mode ends, the history stays, and can be read in `SLEEP`. |
| A reset, the 10-second hold of the button, a firmware install, a power off or an empty battery | The history is cleared: it is in RAM only, and the next arm is number 1 again. An arm that was running when it happened is not recorded as ended; it is no longer there. |

The history is not written to the microSD card nor to flash: arming opens no file for it and wears nothing. The event file of each session says who armed it (see *The log* above), and outlives a reset.

**Reading the history.** `DS_CMD_APP_GET_ARM_HISTORY` (`0x27`, no payload) is accepted in any mode, so that an application that has just (re)connected can read it whatever it finds: `APP_ARMED`, `APP`, or `SLEEP` after the button ended its jump.

*   The data is the arms, newest first, one after the other, each `[number, uint16 LE] [state, uint8] [id length, uint8, 0 to 19] [id, ASCII]`: 4 to 23 bytes, 184 bytes at most for 8 arms. An empty history is no data at all.
*   It is cut into responses as a reading of settings is: all with the opcode `0x27` and `CP_STATUS_SUCCESS`, every response but the last carrying 17 bytes, and the last fewer, none if need be (one empty response for an empty history). An arm can straddle two responses: an application puts the data of the responses together until one carries fewer than 17 bytes, then reads the arms.
*   The history is taken as it is when the request is received: a change while the responses go out shows in the next reading.
*   `CP_STATUS_BUSY`: while the responses of another reading (of settings or of the history) are going out, while an `APP_ARM` or `APP_DISARM` accepted has not changed the mode yet, or while there is no room to send the first response. A setting given or read during a reading of the history is answered `CP_STATUS_BUSY` too. A payload is answered `CP_STATUS_INVALID_PARAMETER`.
*   Indications must be enabled on `DS_Control_Point`: without them the request is accepted and nothing is sent.

**After a reconnection**, an application reads `DS_Mode` and the history, and finds its own id (or not):

*   newest arm `ARMED` with its id: its own jump runs; it goes on with it (`APP_SET_PARAM` waits for the next arm, `APP_DISARM` ends it).
*   newest arm `ARMED` with another id: the jump of another application runs; leave it alone.
*   its arm `DISARMED` or `BUTTON`: its jump has ended, and how.
*   its arm missing, with numbers lower than the one it was given (`APP arm: n` in the log, or the number it read right after arming): the FlySight has restarted, and its jump ended there.

**Compatibility.** A firmware without arm ids answers `DS_CMD_APP_ARM` with a payload `CP_STATUS_INVALID_PARAMETER` and arms nothing, and answers `DS_CMD_APP_GET_ARM_HISTORY` `CP_STATUS_CMD_NOT_SUPPORTED`: an application that gets either sends `DS_CMD_APP_ARM` again without a payload, and knows it cannot tell who armed. An application that does not know the ids sends `DS_CMD_APP_ARM` without a payload, as before; its arms are in the history with an empty id.

**Example** (the responses are `[0xF0] [opcode] [0x01]`, with their data when there is some):

| Write to `DS_Control_Point` | Then |
| :-------------------------- | :--- |
| `20`                        | `DS_Mode` = `06` |
| `21 52 61 74 65 20 31 30 30` (`Rate 100`) | |
| `21 45 6E 61 62 6C 65 5F 41 75 64 69 6F 20 30` (`Enable_Audio 0`) | |
| `25 52 61 74 65` (`Rate`)   | response data `52 61 74 65 20 31 30 30 0A` (`Rate 100\n`) |
| `22 70 68 6F 6E 65 2D 31` (`phone-1`) | `DS_Mode` = `07` |
| `27`                        | response data `01 00 01 07 70 68 6F 6E 65 2D 31` (arm 1, `ARMED`, `phone-1`) |
| `23`                        | `DS_Mode` = `06` |
| `24`                        | `DS_Mode` = `00` |
| `27`                        | response data `01 00 02 07 70 68 6F 6E 65 2D 31` (arm 1, `DISARMED`, `phone-1`) |

### 5. Standard BLE Services

FlySight 2 also implements standard BLE services:

*   **Device Information Service (DIS - 0x180A):** Provides Manufacturer Name ("Bionic Avionics Inc."), Model Number ("FlySight 2"), Firmware Revision (`GIT_TAG`), etc.
*   **Battery Service (BAS - UUID `0x180F`):**
    *   FlySight 2 exposes its own battery level through this standard service.
    *   **Battery Level Characteristic (UUID `0x2A19`):**
        *   **Properties:** Read, Notify.
        *   **Permissions:** Encrypted Read.
        *   **Format:** `uint8` representing the battery level as a percentage (0-100%).
        *   **Usage:** Client applications can read this characteristic to get the current battery level of the FlySight 2. Notifications can be enabled on this characteristic to receive updates once per second.

## fast_usb mode (USB serial CLI)

With `Fast_USB_Mode: 1` in `/flysight.txt`, the FlySight plugged in over USB shows a **serial port** (USB CDC ACM) instead of a disk. With `0`, the default, it is a disk as before. The setting is read when USB mode starts: change it, then unplug and plug the cable again.

**What changes in USB mode:**

*   The microSD card stays with the FlySight. A program on the computer manages the files through the serial port (commands below), and **BLE File Transfer works while plugged in**.
*   The two share the card one command at a time. A CLI command that finds a BLE transfer under way answers `ERROR: Busy`, and a BLE transfer that comes during a CLI command is NAKed: try again.
*   The requests of `DS_Control_Point` (mode, reset, firmware install) stay refused in USB mode. The CLI has its own: `reboot` and `install`.
*   Nothing else runs in USB mode, as before: no GNSS, no logging, no real-time data.
*   `msc` sets `Fast_USB_Mode: 0` back, for the next time USB is plugged in.

**The port.** USB VID `0x16D0`, PID `0x0569` (as the disk). The serial settings (baud rate, parity) are ignored.

**The protocol.** One command per line, ended by CR, LF or CR LF. Every answer ends with a line that starts with `OK` or `ERROR`, then the prompt `> `. The FlySight echoes what is typed, for a terminal; a program sends `echo off` first. The FlySight takes a USB packet only when it has room for it, so a program writes as fast as it likes: nothing is lost.

| Command | Answer |
| :------ | :----- |
| `echo off`, `echo on` | `OK` |
| `ls [<path>]` | one line per entry, `D <yyyy-mm-dd>T<hh:mm:ss> <name>` or `F <size> <yyyy-mm-dd>T<hh:mm:ss> <name>`, then `OK` (`ls` alone lists `/`) |
| `get <path>` | `SIZE <n>`, the `n` bytes of the file as they are, then CR LF and `OK`. If the card fails while reading, the `n` bytes are still sent, and the last line is `ERROR: Read failed` |
| `put <n> <path>` | `READY`; the program then sends the `n` bytes, and the answer is `OK: Written <n> bytes` or `ERROR: Write failed`. The file is created or replaced. The program sends its bytes only after `READY` |
| `rm <path>` | `OK`, also when nothing had that name. A file, or an empty directory |
| `rm -r <path>` | `OK`, also when nothing had that name. A file, or a directory and all it holds |
| `mv <from> <to>` | `OK`; `<to>` must not exist |
| `mkdir <path>` | `OK`, also when the directory was there |
| `install` | `OK`, then the FlySight leaves USB mode and restarts into its bootloader, which installs `/FW/APP.SFB` (an `.sfb` of `Deploy/deploy_firmware.py`, put there first with `put`) |
| `reboot` | `OK`, then the FlySight leaves USB mode and restarts |
| `version` | `FlySight FW: <version>`, then `OK` |
| `status` | `Mode: <mode>` and `BLE: <enabled or disabled> (<state>)`, then `OK` |
| `flysight read`, `config read` | `=== <path> ===`, the text of `/flysight.txt` or `/config.txt`, `=== END ===`, then `OK` |
| `flysight write`, `config write` | `READY`; the text follows, ended by Ctrl-D (`0x04`); then `OK: Written <n> bytes` |
| `track latest`, `temp list`, `temp delete` | the files of the latest track, the content of `/temp`, or its removal, as text, then `OK` |
| `fw upload <n>` | as `put <n> /FW/app.sfb` |
| `pair start`, `pair stop` | `OK`: BLE pairing mode starts or stops |
| `msc` | `OK`: mass storage at the next plug |
| `help` | the commands, then `OK` |

A path is up to about 120 characters, and its names are 8.3: the FatFs of the firmware has no long names (`_USE_LFN 0`), so a longer name is refused, and a long name written by a computer shows in its short form (`SYSTEM~1`). Errors give a reason after `ERROR:`, such as `Busy`, `Cannot open file` or `Unknown command`; with FatFs, the number of the `FRESULT` in brackets.

**Writes.** `put`, `fw upload`, `flysight write` and `config write` write to `/CLI_WR.TMP` first, which takes the place of the file only once the write has ended well. A write that does not end (USB unplugged, or the port closed before the end) leaves the file as it was.

**Closing the port** ends the session. The FlySight reads the bytes that reached it before the close, then drops a write left open and a command line left unfinished: the next program starts clean, and its commands do not end up in a file. The FlySight knows the port is closed when the computer drops DTR, as it does when a program closes the port. A program waits for the answer of a write before closing the port: macOS drops the bytes it has not sent yet when the port closes, even after a flush.

`Scripts/cli/check_usb_cli.py` runs every command on a FlySight plugged in, and checks what each one answers; `Scripts/cli/flysight_serial.py` holds the client it uses.

## Replay of a track folder

A FlySight on a bench indoors has no fix and never jumps. To test what reads it (the real-time data, the log, the audio, an application, the analysis of a jump) with a real flight, the FlySight can replay a track folder it wrote: it then behaves, for everything downstream of its sensors, as if it were flying that track again. No BLE command and no setting is involved: the folder on the microSD card is the switch.

**The folder.** A folder named `REPLAY` at the root of the card, holding one track folder as the FlySight writes it: `TRACK.CSV` and `SENSOR.CSV`, each starting with `$FLYS`. `EVENT.CSV` and `RAW.UBX` may be there and are not read. The track folder is taken directly in `REPLAY/`, else in a folder of `REPLAY/` (`REPLAY/<time>/`), else one level deeper (`REPLAY/<date>/<time>/`, the folders as the FlySight names them), the first complete one in the order of the directory. A folder can be put there with the file transfer of the [File_Transfer service](#1-file_transfer-service) (create `/REPLAY`, then write the two files), or over USB. Without a complete folder, nothing changes.

**What is replayed.** Every session that runs the sensors (Active mode started with the button, and armed APP mode) checks the folder when it starts. With one, from the start of the session:

*   The GNSS solutions are those of `TRACK.CSV` (3D fixes: position, velocities, accuracies, satellites; the ground speed, 3D speed and heading the receiver would give are computed from the velocities), and the time pulses are the `$TIME` lines of `SENSOR.CSV`. The barometer, humidity sensor, magnetometer and IMU give the values of their lines in `SENSOR.CSV`. The battery is not replayed: `$VBAT` lines are skipped, and the FlySight measures and reports its own battery.
*   Only what the configuration of the session enables is replayed, as only those sensors would run (`Enable_Gnss` also gives the time pulses). The rate of the GNSS and of each sensor is the one of the files, whatever `Rate` and the ODR settings say.
*   The values are produced at the pace of the timestamps of the files: the `time` column of `SENSOR.CSV`, and the UTC time of `TRACK.CSV`, tied to it by the `$TIME` lines. A `$TIME` line carries the time of week of a time pulse in UTC, not GPS time: the receiver gives its UBX-TIM-TP on the UTC grid (`timeBase` UTC in `RAW.UBX`), and the firmware writes it as it is. The tie is the first `$TIME` line that agrees (within 50 ms) with the one before it, because the first `$TIME` line of a session is sometimes stamped on the wrong pulse (about 0.95 s off, in about a third of the real files); with a single `$TIME` line, that one; with none, the first fix is played with the first value. Each fix is then played at the sensor time of the time pulse of its second.
*   The replay starts once the first values of the files are read and tied: from the first fix when the track starts before the sensors (a folder cut by hand), from the first sensor value otherwise. The first value is produced then, and the others at their pace, never several at once to catch up. Finding the tie means reading `SENSOR.CSV` ahead up to its second `$TIME` line, which can delay the start: the read ahead goes at about half the speed of the card.
*   Everything downstream is unchanged: the real-time data of `SD_GNSS_Measurement` (every mask), the log, the audio, the LED (it blinks with the replayed fix), ActiveLook, and the RTC, which is set from the first replayed time pulse after the first fix, as from a real one.
*   The real GNSS receiver and sensors stay powered and running as in any session; what they measure is dropped, so that nothing measured mixes with the replay. `RAW.UBX` of the session stays empty.

**The time.** The dates are those of the session, not of the files: every date the replay gives (the UTC date and time of a fix, its time of week, the time pulses) is moved so that the first value is dated now, and the spacing of the files is kept exactly. The move is a whole number of seconds exactly: the replay starts on the first instant, less than 1 s after it is ready, that has the fraction of a second the files have at their start, and the first value is dated that instant. The time pulses then stay on whole seconds, as a receiver gives them, and the RTC set from them keeps the time it had (it is set to whole seconds only, so a move of a fraction of a second would shift it at every session). The files carry UTC only (the dates of `TRACK.CSV`, the time pulses of `SENSOR.CSV`); the time of week of a fix sent over BLE (`iTOW`) is GPS time, 18 s ahead of UTC (the leap seconds since 2017), as the receiver gives it, and that is the only place the 18 s are used. "Now" is read, when the replay starts, from:

1.  the RTC, when it is valid: it was set from the GNSS receiver at its last 3D fix, to the second (the milliseconds are dropped when it is set), and keeps time since on the 32.768 kHz crystal, sleep included;
2.  else the real receiver, as soon as it gives a solution with a date and a time it has fully resolved (`valid` flags `validDate`, `validTime` and `fullyResolved` of UBX-NAV-PVT), which it can do without a fix from its own clock;
3.  else nothing: the replay waits, and produces no value at all (the real values are dropped all the same) until one of the two has a time.

The log folder of the session is named, as always, from the RTC when the session ends: the date and time the replay started, in the time zone of `TZ_Offset`. A folder of that name already on the card is handled as for any session (the seconds are counted up until the name is free).

**The end of the files.** The replay starts again from the beginning, for as long as the session runs, and never stops producing values. Time goes on forward: a new pass starts on the first whole second at least 1 ms after the last value of the previous pass, its values spaced as in the files and dated after those of the previous pass. Files with no value at all produce nothing (and say so in the event file).

**The event file.** A session on a replay says so in its event file, with the folder it replays: `Replay of /REPLAY/25-04-14/07-55-24: no value of this session is measured`, then where its time comes from (`Replay: dated from the RTC`, `Replay: dated from the GNSS receiver`, or `Replay: waiting for the current time`), and when it ends the passes started, the values produced and the lines dropped (`Replay: 3 passes, 41220 values, 0 lines dropped`). A line the FlySight does not write (malformed, cut short, longer than 159 characters) is dropped and counted; a kind of line it does not know is skipped.

**Resources.** The files are opened read-only and read 64 bytes at a time, line by line (one line of at most 159 characters is kept), by a task run every 10 ms that reads for 5 ms at most per run; values that come late because the card was busy keep the time of the files. The replay takes about 2.7 kB of RAM (three open files: `SENSOR.CSV` twice, one of them read ahead for its `$TIME` lines, and `TRACK.CSV`).

## Implementation Notes & Best Practices

*   **Error Handling:** Expect NAKs (`0xf0`) for commands sent when the FlySight is in an incompatible state (e.g., file transfer during Active mode or USB connection). Handle timeouts appropriately, especially for the GBN ARQ.
*   **State Awareness:** Be mindful of the FlySight's operational mode (Idle, Active, USB, APP), which can be obtained via the `DS_Mode` characteristic. File transfer is generally only reliable in Idle mode and in disarmed APP mode. Real-time data (`SD_GNSS_Measurement`) is only sent in Active, Start or armed APP mode.
*   **Changing settings:** To run the FlySight with a configuration of the application (a higher rate, for example), use [APP Mode](#app-mode) rather than rewriting `config.txt`: the user's `config.txt` is neither read nor changed, and nothing has to be put back afterwards, even when the link is lost.
*   **MTU Negotiation:** Request a larger MTU (e.g., 247 bytes) after connection for efficient file transfer. Handle potential failures where the MTU remains small (e.g., 23 bytes with BLE 4.0/4.1 devices), potentially by fragmenting File Transfer data packets if necessary (though the current File Transfer implementation seems to assume MTU is large enough for its framing).
*   **Pairing Flow:** Implement the connect-then-read-secure-characteristic flow to reliably trigger pairing, especially if developing a cross-platform application.
*   **Connection Management:** Use the ping command (`0xfe` on `FT_Packet_In`) to keep connections alive during inactivity. Handle disconnects gracefully. Be aware of the Android system pairing behavior possibly leaving connections open.
*   **Code Examples:** Refer extensively to the provided Python, iOS, and Android examples for practical implementation details, especially for the GBN ARQ logic.

## Appendix

### Known UUIDs

| Feature                 | Characteristic Name       | UUID                                         | Service            | Properties             | Max Length (Bytes) |
| :---------------------- | :------------------------ | :------------------------------------------- | :----------------- | :--------------------- | :----------------- |
| File Transfer Service   |                           | `00000000-cc7a-482a-984a-7f2ed5b3e58f`       | File_Transfer      |                        | N/A                |
| File Transfer TX        | `FT_Packet_Out`           | `00000001-8e22-4541-9d4c-21edae82ed19`       | File_Transfer      | Notify                 | 244 (Var)          |
| File Transfer RX        | `FT_Packet_In`            | `00000002-8e22-4541-9d4c-21edae82ed19`       | File_Transfer      | WriteWithoutResponse, Read | 244 (Var)          |
| Sensor Data Service     |                           | `00000001-cc7a-482a-984a-7f2ed5b3e58f`       | Sensor_Data        |                        | N/A                |
| GNSS Measurement        | `SD_GNSS_Measurement`     | `00000000-8e22-4541-9d4c-21edae82ed19`       | Sensor_Data        | Read, Notify           | 44 (Var)           |
| Sensor Data Control     | `SD_Control_Point`        | `00000006-8e22-4541-9d4c-21edae82ed19`       | Sensor_Data        | Write, Indicate        | 20 (Var)           |
| Starter Pistol Service  |                           | `00000002-cc7a-482a-984a-7f2ed5b3e58f`       | Starter_Pistol     |                        | N/A                |
| Starter Pistol Control  | `SP_Control_Point`        | `00000003-8e22-4541-9d4c-21edae82ed19`       | Starter_Pistol     | Write, Indicate        | 20 (Var)           |
| Starter Pistol Result   | `SP_Result`               | `00000004-8e22-4541-9d4c-21edae82ed19`       | Starter_Pistol     | Read, Indicate         | 9 (Const)          |
| Device State Service    |                           | `00000003-cc7a-482a-984a-7f2ed5b3e58f`       | Device_State       |                        | N/A                |
| Device Mode             | `DS_Mode`                 | `00000005-8e22-4541-9d4c-21edae82ed19`       | Device_State       | Read, Indicate         | 1 (Const)          |
| Device State Control    | `DS_Control_Point`        | `00000007-8e22-4541-9d4c-21edae82ed19`       | Device_State       | Write, Indicate        | 20 (Var)           |
| Battery Service         |                           | `0x180F`                                     | Battery            |                        | N/A                |
| Battery Level           | `Battery_Level`           | `0x2A19`                                     | Battery            | Read, Notify           | 1 (Const)          |

*(Note: "Var" indicates variable length up to the specified maximum. "Const" indicates fixed length.)*

### File Transfer Command Opcodes

| Opcode | Command Name           | Direction      | Payload Description                            | Response (on `FT_Packet_Out`)                      |
| :----- | :--------------------- | :------------- | :--------------------------------------------- | :------------------------------------------------- |
| `0x01` | Delete File/Dir      | Central -> FS  | `[Path]`                                       | `0xf1 01` (ACK) / `0xf0 01` (NAK)                  |
| `0x02` | Read File              | Central -> FS  | `[Offset_mult (u32)] [Stride-1_mult (u32)] [Path]` | `0xf1 02` (ACK) / `0xf0 02` (NAK), then `0x10` data packets |
| `0x03` | Write File (Open)      | Central -> FS  | `[Path]`                                       | `0xf1 03` (ACK) / `0xf0 03` (NAK)                  |
| `0x04` | Create Directory       | Central -> FS  | `[Path]`                                       | `0xf1 04` (ACK) / `0xf0 04` (NAK)                  |
| `0x05` | List Directory         | Central -> FS  | `[Path]`                                       | `0xf1 05` (ACK) / `0xf0 05` (NAK), then `0x11` info packets |
| `0x10` | File Data (Chunk)      | Bidirectional  | `[Counter (u8)] [Data...]`                     | Receiver sends `0x12 [Counter]` ACK                |
| `0x11` | File Info              | FS -> Central  | `[Counter (u8)] [Size] [Date] [Time] [Attr] [Name]` | N/A                                                |
| `0x12` | ACK File Data Packet   | Receiver -> Sender | `[Counter (u8)]`                           | N/A                                                |
| `0xf0` | NAK                    | FS -> Central  | `[Original Command (u8)]`                    | N/A                                                |
| `0xf1` | ACK                    | FS -> Central  | `[Original Command (u8)]`                    | N/A                                                |
| `0xfe` | Ping                   | Central -> FS  | (None)                                         | `0xf1 fe` (ACK)                                    |
| `0xff` | Cancel Transfer        | Central -> FS  | (None)                                         | (None expected, state just resets)                 |

*(Note: Path is a null-terminated string. `0x10` is used by Central to send data chunks to FS (via `FT_Packet_In`) during a write operation (after `0x03` has opened the file), and by FS to send data chunks to Central (via `FT_Packet_Out`) during a read operation. `FRAME_LENGTH` is 242.)*
