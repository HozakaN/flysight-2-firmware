#!/usr/bin/env python3
"""
Drive the APP mode of a FlySight 2 over BLE, as an application does (Docs/ble.md, "APP Mode").

The FlySight has to be bonded with this computer already (pair it once from the system, or with
the app). Every command is written to DS_Control_Point; the tool prints the response, and for the
commands that change the mode, waits for the new DS_Mode.

Usage:
    python app_mode.py mode                          # read DS_Mode
    python app_mode.py on                            # SLEEP -> APP
    python app_mode.py set "Rate 100" "Enable_Audio 0"
    python app_mode.py get Rate Alarm_Elev           # the lines of these settings
    python app_mode.py params                        # the lines of every setting
    python app_mode.py arm                           # APP -> APP_ARMED
    python app_mode.py arm --id phone-1              # the same, saying who arms
    python app_mode.py history                       # the last arms: who, and how each stands
    python app_mode.py disarm                        # APP_ARMED -> APP
    python app_mode.py off                           # APP -> SLEEP
    python app_mode.py run --arm-for 10 "Rate 100"   # the whole cycle, in one link
    python app_mode.py run --id phone-1 "Rate 100"   # the same, saying who arms
    python app_mode.py raw 01                        # any DS_Control_Point command, in hex

A command sent alone opens a link and closes it after: closing the link of a disarmed APP mode
ends it. Use `run`, or several commands in one call (`on set "Rate 100" arm`) to keep one link.
Settings are applied at `arm`; one given while armed waits for the next `arm`. `--id` gives the id of
who arms to every `arm` of the call; a firmware without arm ids refuses it (INVALID_PARAMETER).

Requires bleak (pip install bleak). Exit codes: 0 ok, 1 refused or unexpected, 2 error.
"""

import argparse
import asyncio
import sys

FT_PACKET_IN_UUID = "00000002-8e22-4541-9d4c-21edae82ed19"
DS_MODE_UUID = "00000005-8e22-4541-9d4c-21edae82ed19"
DS_CONTROL_POINT_UUID = "00000007-8e22-4541-9d4c-21edae82ed19"
MANUFACTURER_ID = 0x09DB  # Bionic Avionics Inc.

CP_RESPONSE_ID = 0xF0
SETTING_MAX_LEN = 19
# The id of who arms: printable ASCII, up to 19 bytes, no terminator
ARM_ID_MAX_LEN = 19
# The data a response carries: a reading of settings is cut into full responses, and ends with
# one that is not full (empty if need be)
RESPONSE_DATA_MAX = 17

# The FlySight closes a link with no write to FT_Packet_In for 30 s: ping it while waiting
PING = bytes([0xFE])
PING_INTERVAL = 15.0

OPCODES = {
    "on": 0x20,
    "set": 0x21,
    "arm": 0x22,
    "disarm": 0x23,
    "off": 0x24,
    "get": 0x25,
    "params": 0x26,
    "history": 0x27,
}

# How an arm of the history stands or ended; only the newest can be ARMED, and then it runs now
ARM_STATES = {
    0x01: "ARMED",
    0x02: "DISARMED",
    0x03: "BUTTON",
}
# An arm of the history: [number, uint16 LE] [state] [id length] [id]
ARM_ENTRY_HEADER_LEN = 4

# The DS_Mode each command leads to
NEXT_MODE = {"on": 0x06, "arm": 0x07, "disarm": 0x06, "off": 0x00}

MODES = {
    0x00: "SLEEP",
    0x01: "ACTIVE",
    0x02: "CONFIG",
    0x03: "USB",
    0x04: "PAIRING",
    0x05: "START",
    0x06: "APP",
    0x07: "APP_ARMED",
}

STATUSES = {
    0x01: "SUCCESS",
    0x02: "CMD_NOT_SUPPORTED",
    0x03: "INVALID_PARAMETER",
    0x04: "OPERATION_FAILED",
    0x05: "OPERATION_NOT_PERMITTED",
    0x06: "BUSY",
    0x07: "ERROR_UNKNOWN",
}

RESPONSE_TIMEOUT = 5.0
MODE_TIMEOUT = 10.0
ECHO_TIMEOUT = 0.5


def encode_setting(line):
    """The payload of DS_CMD_APP_SET_PARAM: the line, in ASCII, 19 bytes at most."""
    data = line.encode("ascii")
    if not 1 <= len(data) <= SETTING_MAX_LEN or b"\0" in data:
        raise ValueError(f"a setting is 1 to {SETTING_MAX_LEN} ASCII characters: {line!r}")
    return bytes([OPCODES["set"]]) + data


def encode_arm(arm_id=None):
    """DS_CMD_APP_ARM, with the id of who arms when there is one."""
    if not arm_id:
        return bytes([OPCODES["arm"]])
    data = arm_id.encode("ascii")
    if len(data) > ARM_ID_MAX_LEN or any(not 0x20 <= b <= 0x7E for b in data):
        raise ValueError(f"an arm id is 1 to {ARM_ID_MAX_LEN} printable ASCII characters: {arm_id!r}")
    return bytes([OPCODES["arm"]]) + data


def decode_history(data):
    """The arms of a reading of the history, newest first: (number, state, id) each."""
    arms = []
    i = 0
    while i < len(data):
        if i + ARM_ENTRY_HEADER_LEN > len(data):
            raise ValueError(f"an arm cut short: {data[i:].hex()}")
        number = data[i] | data[i + 1] << 8
        state, length = data[i + 2], data[i + 3]
        i += ARM_ENTRY_HEADER_LEN
        if i + length > len(data):
            raise ValueError(f"an arm id cut short: {data[i - ARM_ENTRY_HEADER_LEN:].hex()}")
        arms.append((number, state, bytes(data[i:i + length]).decode("ascii", "replace")))
        i += length
    return arms


def arm_state_name(value):
    return ARM_STATES.get(value, f"0x{value:02x}")


def decode_response(data):
    """(opcode, status, optional data) of a DS_Control_Point indication."""
    if len(data) < 3 or data[0] != CP_RESPONSE_ID:
        raise ValueError(f"not a control point response: {data.hex()}")
    return data[1], data[2], bytes(data[3:])


def encode_name(name):
    """The payload of DS_CMD_APP_GET_PARAM: the name of a setting, in ASCII, 19 bytes at most."""
    data = name.encode("ascii")
    if not 1 <= len(data) <= SETTING_MAX_LEN or b"\0" in data or b" " in data:
        raise ValueError(f"a setting name is 1 to {SETTING_MAX_LEN} ASCII characters: {name!r}")
    return bytes([OPCODES["get"]]) + data


def reading_ends(data):
    """Whether the data of a response is the last of a reading of settings."""
    return len(data) < RESPONSE_DATA_MAX


def mode_name(value):
    return MODES.get(value, f"0x{value:02x}")


def status_name(value):
    return STATUSES.get(value, f"0x{value:02x}")


COMMANDS = ("on", "set", "get", "params", "history", "arm", "disarm", "off", "mode", "raw")


def parse_steps(words):
    """The commands of the command line: `set` takes the words up to the next command."""
    steps = []
    i = 0
    while i < len(words):
        word = words[i]
        if word in ("on", "arm", "disarm", "off", "mode", "params", "history"):
            steps.append((word, None))
            i += 1
        elif word in ("set", "get"):
            i += 1
            args = []
            while i < len(words) and words[i] not in COMMANDS:
                args.append(words[i])
                i += 1
            if not args:
                raise ValueError(f"{word} needs at least one {'setting' if word == 'set' else 'name'}")
            steps.extend((word, a) for a in args)
        elif word == "raw":
            if i + 1 >= len(words):
                raise ValueError("raw needs a command in hex")
            steps.append(("raw", bytes.fromhex(words[i + 1])))
            i += 2
        else:
            raise ValueError(f"unknown command {word!r}")
    return steps


class FlySight:
    def __init__(self, client):
        self.client = client
        self.responses = asyncio.Queue()
        self.modes = asyncio.Queue()

    async def start(self):
        await self.client.start_notify(DS_CONTROL_POINT_UUID, lambda _, d: self.responses.put_nowait(bytes(d)))
        await self.client.start_notify(DS_MODE_UUID, lambda _, d: self.modes.put_nowait(bytes(d)[0]))

    async def read_mode(self):
        mode = (await self.client.read_gatt_char(DS_MODE_UUID))[0]
        # The FlySight answers a read of DS_Mode with an indication of it too: not a change of mode
        try:
            await asyncio.wait_for(self.modes.get(), ECHO_TIMEOUT)
        except asyncio.TimeoutError:
            pass
        return mode

    async def command(self, payload):
        await self.client.write_gatt_char(DS_CONTROL_POINT_UUID, payload, response=True)
        return await self.response(payload[0])

    async def response(self, opcode):
        while True:
            got, status, data = decode_response(await asyncio.wait_for(self.responses.get(), RESPONSE_TIMEOUT))
            if got == opcode:
                return status, data

    async def reading(self, payload):
        """The data of a reading (settings, history): that of its responses, up to one that is not full."""
        status, data = await self.command(payload)
        whole = data
        while status == 0x01 and not reading_ends(data):
            status, data = await self.response(payload[0])
            whole += data
        return status, whole

    def forget_modes(self):
        while not self.modes.empty():
            self.modes.get_nowait()

    async def next_mode(self):
        return await asyncio.wait_for(self.modes.get(), MODE_TIMEOUT)

    async def wait(self, seconds):
        """Wait on the link, pinging FT_Packet_In so that the FlySight keeps it."""
        loop = asyncio.get_running_loop()
        end = loop.time() + seconds
        while (left := end - loop.time()) > 0:
            await self.client.write_gatt_char(FT_PACKET_IN_UUID, PING, response=False)
            await asyncio.sleep(min(PING_INTERVAL, left))


async def run_steps(fs, steps, arm_id=None):
    ok = True
    for name, arg in steps:
        if name == "mode":
            print(f"DS_Mode {mode_name(await fs.read_mode())}")
            continue

        if name == "history":
            status, data = await fs.reading(bytes([OPCODES["history"]]))
            print(f"history: {status_name(status)}")
            if status != 0x01:
                ok = False
                break
            for number, state, who in decode_history(data):
                print(f"  {number:5d} {arm_state_name(state):8s} {who!r}")
            continue

        if name in ("get", "params"):
            if name == "get":
                payload, label = encode_name(arg), f"get {arg}"
            else:
                payload, label = bytes([OPCODES["params"]]), "params"
            status, data = await fs.reading(payload)
            print(f"{label}: {status_name(status)}")
            for line in data.decode("ascii", "replace").splitlines():
                print(f"  {line}")
            if status != 0x01:
                ok = False
                break
            continue

        if name == "set":
            payload, label = encode_setting(arg), f"set {arg!r}"
        elif name == "raw":
            payload, label = arg, f"raw {arg.hex()}"
        elif name == "arm" and arm_id:
            payload, label = encode_arm(arm_id), f"arm {arm_id!r}"
        else:
            payload, label = bytes([OPCODES[name]]), name

        fs.forget_modes()
        status, data = await fs.command(payload)
        text = data.decode("ascii", "replace") if data else ""
        print(f"{label}: {status_name(status)} {text}".rstrip())

        if status != 0x01:
            ok = False
            if name != "raw":
                break
            continue

        if name in NEXT_MODE:
            # Accepted: the mode task makes the change, and DS_Mode says what it became
            mode = await fs.next_mode()
            print(f"  DS_Mode {mode_name(mode)}")
            if mode != NEXT_MODE[name]:
                ok = False
                break
    return ok


async def find_device(args):
    from bleak import BleakScanner

    if args.address:
        return await BleakScanner.find_device_by_address(args.address, timeout=args.scan)
    return await BleakScanner.find_device_by_filter(
        lambda d, adv: MANUFACTURER_ID in adv.manufacturer_data and (not args.name or (d.name or "").startswith(args.name)),
        timeout=args.scan,
    )


async def session(args, steps, armed_for=None, tail=()):
    """One link: the steps, then if they all passed, [armed_for] seconds and the tail."""
    from bleak import BleakClient

    device = await find_device(args)
    if device is None:
        print("no FlySight found", file=sys.stderr)
        return 2
    print(f"{device.name} {device.address}")

    async with BleakClient(device) as client:
        fs = FlySight(client)
        await fs.start()
        if not await run_steps(fs, steps, args.id):
            return 1
        if armed_for is not None:
            print(f"armed for {armed_for:g} s")
            await fs.wait(armed_for)
        return 0 if await run_steps(fs, tail, args.id) else 1


def parse_arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--address", help="address (identifier on macOS) of the FlySight; default: the first one found")
    parser.add_argument("--name", help="only a FlySight whose name starts with this")
    parser.add_argument("--scan", type=float, default=10.0, help="seconds to look for it (default 10)")
    parser.add_argument("--arm-for", type=float, help="with run: seconds to stay armed (default 5)")
    parser.add_argument("--id", help="the id of who arms, given to every arm (printable ASCII, up to 19)")
    parser.add_argument("words", nargs="+", help="commands: mode, on, set SETTING..., get NAME..., params, history, arm, "
                                                 "disarm, off, raw HEX, run SETTING...")
    # Intermixed: the settings of `run --arm-for 10 "Rate 100"` come after an option
    return parser.parse_intermixed_args(argv)


def main():
    args = parse_arguments()

    try:
        if args.id is not None:
            encode_arm(args.id)
        if args.words[0] == "run":
            steps = [("on", None)] + [("set", w) for w in args.words[1:]] + [("arm", None)]
            armed_for = 5.0 if args.arm_for is None else args.arm_for
            tail = [("disarm", None), ("off", None)]
        else:
            steps = parse_steps(args.words)
            armed_for, tail = None, []
        for name, arg in steps:
            if name == "set":
                encode_setting(arg)
            elif name == "get":
                encode_name(arg)
    except ValueError as e:
        print(e, file=sys.stderr)
        return 2

    try:
        return asyncio.run(session(args, steps, armed_for, tail))
    except ModuleNotFoundError:
        print("bleak is missing: pip install bleak", file=sys.stderr)
        return 2
    except asyncio.TimeoutError:
        print("no answer from the FlySight", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
