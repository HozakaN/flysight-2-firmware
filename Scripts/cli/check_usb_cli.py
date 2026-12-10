#!/usr/bin/env python3
"""
Exercise every command of the USB CLI of fast_usb mode on a FlySight plugged in, and check
what each answers (Docs/ble.md, "fast_usb mode").

The FlySight must be in fast_usb mode (`Fast_USB_Mode: 1` in /flysight.txt, then a replug):
it then shows a serial port instead of a disk. The files the check makes live in /CLITEST and are
removed at the end; /config.txt is written back as it was read.

Usage:
    python check_usb_cli.py                              # file and device commands
    python check_usb_cli.py --reboot                     # and a restart
    python check_usb_cli.py --sfb DEBUG_x.sfb --expect-version x
                                                         # and a firmware install: /FW/APP.SFB is
                                                         # put back as it was afterwards
    python check_usb_cli.py --msc                        # last: back to mass storage at the next replug

Exit codes: 0 every check passed, 1 a check failed, 2 error.
"""

import argparse
import os
import sys
import time

from flysight_serial import FlySightFiles, add_port_argument, find_flysight_port

DIR = "/CLITEST"
failures = 0


def check(label, good, detail=""):
    global failures
    failures += not good
    print(f"{'PASS' if good else 'FAIL'} {label:42s} {detail}".rstrip(), flush=True)
    return good


def expect(fs, label, cmd, ok=True, contains=None):
    good, lines = fs.run(cmd)
    text = "\n".join(lines)
    check(label, good == ok and (contains is None or contains in text), lines[-1])
    return lines


def reconnect(timeout):
    """The FlySight's CLI again after a restart: the port is polled until it answers."""
    time.sleep(2.0)  # the reset takes the port down first
    deadline = time.time() + timeout
    while time.time() < deadline:
        port = find_flysight_port()
        if port is not None:
            try:
                return FlySightFiles(port, timeout=5)
            except (OSError, TimeoutError):
                pass
        time.sleep(1.0)
    return None


def check_files(fs):
    expect(fs, "version", "version", contains="FlySight FW:")
    expect(fs, "status", "status", contains="Mode: USB")
    expect(fs, "help", "help", contains="put <n> <path>")
    expect(fs, "an unknown command", "frobnicate", ok=False)
    expect(fs, "put without a path", "put 12", ok=False)

    names = [e[3].upper() for e in fs.ls("/")]
    check("ls /", "FLYSIGHT.TXT" in names and "CONFIG.TXT" in names, ", ".join(names[:8]))

    fs.run(f"rm -r {DIR}")
    expect(fs, "mkdir", f"mkdir {DIR}")
    expect(fs, "mkdir of a directory there", f"mkdir {DIR}")

    text = b"Rate: 100\r\nModel: 6\n"
    fs.put(f"{DIR}/A.TXT", text)
    check("put then get, text", fs.get(f"{DIR}/A.TXT") == text)

    # Every byte value, CR, LF and Ctrl-D among them, in a file larger than the receive ring
    data = bytes(range(256)) * 64 + os.urandom(200_000)
    start = time.time()
    fs.put(f"{DIR}/B.BIN", data)
    up = time.time() - start
    start = time.time()
    back = fs.get(f"{DIR}/B.BIN")
    down = time.time() - start
    check("put then get, 216 kB binary", back == data,
          f"up {len(data) / up / 1024:.0f} kB/s, down {len(data) / down / 1024:.0f} kB/s")

    # A command line ended by CR LF, then a file that starts with LF: the LF of the line is not the
    # first byte of the file
    fs.ser.write(f"put 3 {DIR}/LF.BIN\r\n".encode())
    head = fs.ser.readline()
    if check("put after CR LF: READY", head.strip() == b"READY", head.decode(errors="replace").strip()):
        fs.ser.write(b"\nab")
        fs.answer()
        check("put after CR LF: the file starts with its LF", fs.get(f"{DIR}/LF.BIN") == b"\nab")

    fs.put(f"{DIR}/EMPTY.BIN", b"")
    check("put then get, empty", fs.get(f"{DIR}/EMPTY.BIN") == b"")

    entries = {e[3].upper(): e for e in fs.ls(DIR)}
    sizes = {name: e[1] for name, e in entries.items()}
    check("ls gives the sizes", sizes.get("B.BIN") == len(data) and sizes.get("A.TXT") == len(text), str(sizes))
    check("ls gives a date and a time", all(len(e[2]) == 19 and e[2][10] == "T" for e in entries.values()))

    expect(fs, "mv", f"mv {DIR}/A.TXT {DIR}/C.TXT")
    check("get after mv", fs.get(f"{DIR}/C.TXT") == text)
    expect(fs, "get of a name gone", f"get {DIR}/A.TXT", ok=False)
    expect(fs, "rm", f"rm {DIR}/C.TXT")
    expect(fs, "rm of a name gone", f"rm {DIR}/C.TXT")
    expect(fs, "rm of a directory that holds files", f"rm {DIR}", ok=False)
    expect(fs, "rm -r", f"rm -r {DIR}")
    expect(fs, "ls of the directory removed", f"ls {DIR}", ok=False)

    expect(fs, "flysight read", "flysight read", contains="Fast_USB_Mode: 1")
    expect(fs, "config read", "config read", contains="=== END ===")
    expect(fs, "temp list", "temp list")
    good, lines = fs.run("track latest", timeout=60)
    check("track latest", good or lines[-1] == "ERROR: No track found", lines[-1])

    # config write: the text up to Ctrl-D, written back as it was read
    config = fs.get("/CONFIG.TXT")
    fs.ser.write(b"config write\r\n")
    head = fs.ser.readline()
    if check("config write: READY", head.strip() == b"READY", head.decode(errors="replace").strip()):
        fs.ser.write(config + b"\x04")
        lines = fs.answer()
        check("config write: written whole", lines[-1] == f"OK: Written {len(config)} bytes", lines[-1])
        check("config write: the same file", fs.get("/CONFIG.TXT") == config)


def check_restart(fs, cmd, expect_version=None):
    """A command after which the FlySight restarts: its answer, then the port gone and back."""
    expect(fs, cmd, cmd)
    fs.close()
    start = time.time()
    fs = reconnect(180)
    if not check(f"{cmd}: the CLI answers again", fs is not None, f"after {time.time() - start:.0f} s"):
        return None
    good, lines = fs.run("version")
    if expect_version:
        check(f"{cmd}: version", good and expect_version in lines[0], lines[0])
    else:
        check(f"{cmd}: version", good, lines[0])
    return fs


def check_install(fs, sfb_path, expect_version):
    sfb = open(sfb_path, "rb").read()
    names = [e[3].upper() for e in fs.ls("/FW")] if fs.run("ls /FW")[0] else []
    saved = fs.get("/FW/APP.SFB", timeout=120) if "APP.SFB" in names else None
    print(f"     /FW/APP.SFB kept aside: {len(saved) if saved is not None else 'none'} bytes", flush=True)

    fs.run("mkdir /FW")
    start = time.time()
    last = fs.put("/FW/APP.SFB", sfb, timeout=180)
    check("put of the .sfb", last == f"OK: Written {len(sfb)} bytes",
          f"{last}, {len(sfb) / (time.time() - start) / 1024:.0f} kB/s")
    check("the .sfb read back", fs.get("/FW/APP.SFB", timeout=120) == sfb)

    fs = check_restart(fs, "install", expect_version)
    if fs:
        if saved is not None:
            fs.put("/FW/APP.SFB", saved, timeout=180)
            check("/FW/APP.SFB put back", fs.get("/FW/APP.SFB", timeout=120) == saved)
        else:
            expect(fs, "/FW/APP.SFB removed", "rm /FW/APP.SFB")
    return fs


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_argument(parser)
    parser.add_argument("--reboot", action="store_true", help="also restart the FlySight")
    parser.add_argument("--sfb", help="also upload this .sfb to /FW/APP.SFB and install it")
    parser.add_argument("--expect-version", help="with --sfb: the version the firmware installed gives")
    parser.add_argument("--msc", action="store_true", help="last: leave fast_usb mode (at the next replug)")
    args = parser.parse_args()

    try:
        fs = FlySightFiles(args.port)
        check_files(fs)
        if args.reboot and fs:
            fs = check_restart(fs, "reboot")
        if args.sfb and fs:
            fs = check_install(fs, args.sfb, args.expect_version)
        if args.msc and fs:
            expect(fs, "msc", "msc")
            expect(fs, "msc: flysight.txt says 0", "flysight read", contains="Fast_USB_Mode: 0")
        if fs:
            fs.close()
    except (OSError, RuntimeError, TimeoutError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2

    print(f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
