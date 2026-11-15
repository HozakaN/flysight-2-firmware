"""
Tests for app_mode.py that need no hardware.

Usage:
    python -m unittest test_app_mode
"""

import re
import unittest
from pathlib import Path

from app_mode import (ARM_ENTRY_HEADER_LEN, ARM_ID_MAX_LEN, ARM_STATES, DS_CONTROL_POINT_UUID,
                      DS_MODE_UUID, FT_PACKET_IN_UUID, MODES, OPCODES, PING, PING_INTERVAL,
                      RESPONSE_DATA_MAX, decode_history, decode_response, encode_arm, encode_name,
                      encode_setting, parse_arguments, parse_steps, reading_ends)

REPO = Path(__file__).resolve().parents[2]


class EncodingTests(unittest.TestCase):

    def test_a_setting_is_its_opcode_and_its_text(self):
        self.assertEqual(bytes.fromhex("21") + b"Rate 100", encode_setting("Rate 100"))

    def test_a_setting_fills_a_write_of_20_bytes_at_most(self):
        self.assertEqual(20, len(encode_setting("Alarm_File 12345678")))
        with self.assertRaises(ValueError):
            encode_setting("Alarm_File 123456789")
        with self.assertRaises(ValueError):
            encode_setting("")
        with self.assertRaises(ValueError):
            encode_setting("Rate\x00100")
        with self.assertRaises(ValueError):
            encode_setting("Taux é")

    def test_a_name_to_read(self):
        self.assertEqual(bytes.fromhex("25") + b"Rate", encode_name("Rate"))
        with self.assertRaises(ValueError):
            encode_name("Rate 100")
        with self.assertRaises(ValueError):
            encode_name("")

    def test_an_arm_with_or_without_an_id(self):
        self.assertEqual(bytes.fromhex("22"), encode_arm())
        self.assertEqual(bytes.fromhex("22"), encode_arm(""))
        self.assertEqual(bytes.fromhex("22") + b"phone-1", encode_arm("phone-1"))
        self.assertEqual(20, len(encode_arm("1234567890123456789")))
        with self.assertRaises(ValueError):
            encode_arm("12345678901234567890")
        with self.assertRaises(ValueError):
            encode_arm("phone\n")
        with self.assertRaises(ValueError):
            encode_arm("téléphone")

    def test_the_history(self):
        # The same bytes as Tests/test_app_arm.c encodes: both sides agree on the wire
        data = bytes.fromhex("03000105") + b"quest" + bytes.fromhex("02000300") + bytes.fromhex("01000205") + b"phone"
        self.assertEqual([(3, 0x01, "quest"), (2, 0x03, ""), (1, 0x02, "phone")], decode_history(data))
        self.assertEqual([], decode_history(b""))
        self.assertEqual([(0x1234, 0x01, "")], decode_history(bytes.fromhex("34120100")))
        with self.assertRaises(ValueError):
            decode_history(bytes.fromhex("030001"))
        with self.assertRaises(ValueError):
            decode_history(bytes.fromhex("03000105") + b"ques")

    def test_a_reading_ends_with_a_response_that_is_not_full(self):
        self.assertFalse(reading_ends(b"x" * RESPONSE_DATA_MAX))
        self.assertTrue(reading_ends(b"Rate 200\n"))
        self.assertTrue(reading_ends(b""))

    def test_a_response(self):
        self.assertEqual((0x20, 0x01, b""), decode_response(bytes.fromhex("f02001")))
        self.assertEqual((0x01, 0x01, b"v1"), decode_response(bytes.fromhex("f00101") + b"v1"))
        with self.assertRaises(ValueError):
            decode_response(bytes.fromhex("1001"))
        with self.assertRaises(ValueError):
            decode_response(bytes.fromhex("011001"))

    def test_the_steps_of_a_command_line(self):
        self.assertEqual(
            [("on", None), ("set", "Rate 100"), ("set", "Enable_Audio 0"), ("get", "Rate"), ("get", "Volume"),
             ("params", None), ("arm", None), ("raw", b"\x01"), ("mode", None), ("history", None)],
            parse_steps(["on", "set", "Rate 100", "Enable_Audio 0", "get", "Rate", "Volume", "params", "arm",
                         "raw", "01", "mode", "history"]))
        with self.assertRaises(ValueError):
            parse_steps(["get", "arm"])
        with self.assertRaises(ValueError):
            parse_steps(["set", "arm"])
        with self.assertRaises(ValueError):
            parse_steps(["start"])

    def test_the_settings_of_run_after_an_option(self):
        args = parse_arguments(["run", "--arm-for", "10", "Rate 100", "Enable_Audio 0"])
        self.assertEqual(10.0, args.arm_for)
        self.assertEqual(["run", "Rate 100", "Enable_Audio 0"], args.words)

    def test_the_id_of_who_arms(self):
        args = parse_arguments(["on", "arm", "--id", "phone-1", "history"])
        self.assertEqual("phone-1", args.id)
        self.assertEqual(["on", "arm", "history"], args.words)


class FirmwareTests(unittest.TestCase):
    """What the tool assumes, read in the firmware, so that a change there is caught here."""

    def test_the_opcodes(self):
        source = (REPO / "FlySight" / "device_state.c").read_text()
        firmware = {name: int(value, 16) for name, value in
                    re.findall(r"#define DS_CMD_(?:REQUEST_)?APP_(\w+)\s+(0x[0-9A-Fa-f]+)", source)}
        self.assertEqual({"MODE_ON": OPCODES["on"], "SET_PARAM": OPCODES["set"], "ARM": OPCODES["arm"],
                          "DISARM": OPCODES["disarm"], "MODE_OFF": OPCODES["off"], "GET_PARAM": OPCODES["get"],
                          "GET_PARAMS": OPCODES["params"], "GET_ARM_HISTORY": OPCODES["history"]}, firmware)

    def test_the_history_of_the_arms(self):
        source = (REPO / "FlySight" / "app_arm_history.h").read_text()

        def define(name):
            return int(re.search(r"#define %s\s+(\d+)" % name, source).group(1))

        self.assertEqual(ARM_ID_MAX_LEN, define("FS_APP_ARM_ID_MAX_LEN"))
        self.assertEqual(ARM_ENTRY_HEADER_LEN, define("FS_APP_ARM_ENTRY_HEADER_LEN"))
        states = re.search(r"typedef enum\s*\{([^}]*)\}\s*FS_AppArm_State_t;", source).group(1)
        firmware = {int(value, 16): name for name, value in
                    re.findall(r"FS_APP_ARM_STATE_(\w+)\s*=\s*(0x[0-9A-Fa-f]+)", states)}
        self.assertEqual(ARM_STATES, firmware)

    def test_the_data_of_a_response(self):
        source = (REPO / "STM32_WPAN" / "App" / "control_point_protocol.h").read_text()
        firmware = int(re.search(r"#define MAX_CP_OPTIONAL_RESPONSE_DATA_LEN\s+(\d+)", source).group(1))
        self.assertEqual(RESPONSE_DATA_MAX, firmware)

    def test_the_modes(self):
        source = (REPO / "FlySight" / "mode.h").read_text()
        states = re.search(r"typedef enum\s*\{([^}]*)\}\s*FS_Mode_State_t;", source).group(1)
        names = re.findall(r"FS_MODE_STATE_(\w+)", states)
        names.remove("COUNT")
        self.assertEqual(MODES, dict(enumerate(names)))

    def test_the_uuids(self):
        source = (REPO / "STM32_WPAN" / "App" / "custom_stm.c").read_text()

        def uuid(name):
            data = re.search(r"#define COPY_%s_UUID\(uuid_struct\)\s+COPY_UUID_128\(uuid_struct,([^)]*)\)" % name, source)
            digits = "".join("%02x" % int(b, 16) for b in data.group(1).split(","))
            return "-".join((digits[:8], digits[8:12], digits[12:16], digits[16:20], digits[20:]))

        self.assertEqual(DS_CONTROL_POINT_UUID, uuid("DS_CONTROL_POINT"))
        self.assertEqual(DS_MODE_UUID, uuid("DS_MODE"))
        self.assertEqual(FT_PACKET_IN_UUID, uuid("FT_PACKET_IN"))

    def test_the_ping_comes_before_the_link_timeout(self):
        app = (REPO / "STM32_WPAN" / "App" / "custom_app.c").read_text()
        timeout = int(re.search(r"#define TIMEOUT_MSEC\s+(\d+)", app).group(1)) / 1000
        self.assertLess(PING_INTERVAL, timeout)
        crs = (REPO / "FlySight" / "crs.c").read_text()
        self.assertEqual(PING[0], int(re.search(r"FS_CRS_COMMAND_PING\s*=\s*(0x[0-9a-fA-F]+)", crs).group(1), 16))


if __name__ == "__main__":
    unittest.main()
