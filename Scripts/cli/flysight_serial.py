"""
Shared serial communication helper for FlySight CLI.

Provides the FlySightCLI class for connecting to a FlySight device
over USB CDC serial and sending/receiving CLI commands.
"""

import glob
import sys
import time

import serial
from serial.tools import list_ports

# USB ids of the FlySight 2 (USB_Device/App/usbd_desc.c)
FLYSIGHT_VID = 0x16D0
FLYSIGHT_PID = 0x0569

# Every answer of the CLI ends with a line that starts with one of these, then the prompt
ANSWER_ENDS = ("OK", "ERROR")


def find_flysight_port():
    """Auto-detect the FlySight serial port: by its USB ids, then by name."""
    listed = list_ports.comports()
    for port in listed:
        if port.vid == FLYSIGHT_VID and port.pid == FLYSIGHT_PID:
            return port.device

    # The USB ids are known and none is the FlySight's: it is not there (just after USB is plugged
    # in, it is not listed yet). Taken by name, the port would be another one, an ST-Link's.
    if any(port.vid is not None for port in listed):
        return None

    # Other serial ports (an ST-Link's, for one) come before the FlySight's: by name only when
    # the USB ids are not known
    if sys.platform == "darwin":
        ports = glob.glob("/dev/tty.usbmodem*")
    elif sys.platform.startswith("linux"):
        ports = glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*")
    elif sys.platform == "win32":
        ports = [f"COM{i}" for i in range(1, 20)]
    else:
        ports = []

    for port in ports:
        try:
            s = serial.Serial(port, 115200, timeout=0.5)
            s.close()
            return port
        except (serial.SerialException, OSError):
            continue

    return None


class FlySightCLI:
    """Interface to the FlySight CLI over USB CDC serial."""

    PROMPT = "> "
    EOF = b"\x04"

    def __init__(self, port=None, baudrate=115200, timeout=2):
        if port is None:
            port = find_flysight_port()
            if port is None:
                raise RuntimeError("No FlySight serial port found. Use --port to specify.")
        self.ser = serial.Serial(port, baudrate, timeout=timeout)
        # Drain any pending data
        time.sleep(0.1)
        self.ser.reset_input_buffer()
        # The answers below start with the echo of the command: a program before may have turned it off
        self.ser.write(b"echo on\r\n")
        self._read_until_prompt(timeout=2)

    def close(self):
        self.ser.close()

    def _read_until_prompt(self, timeout=10):
        """Read serial data until we see the '> ' prompt."""
        buf = b""
        deadline = time.time() + timeout
        while time.time() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if chunk:
                buf += chunk
                if buf.endswith(b"> "):
                    return buf[:-2]  # Strip the prompt
            else:
                time.sleep(0.01)
        return buf

    def send_command(self, cmd):
        """Send a command and return the full response text."""
        self.ser.reset_input_buffer()
        self.ser.write((cmd + "\r\n").encode())

        # Read back echo of the command + response
        raw = self._read_until_prompt()
        text = raw.decode("utf-8", errors="replace")

        # Strip echo: first line is the echoed command
        lines = text.split("\r\n", 1)
        if len(lines) > 1:
            return lines[1]
        return text

    def read_file_command(self, cmd):
        """
        Send a read command and return the file content.

        Expects firmware response in format:
            === /path ===
            <content>
            === END ===
        """
        response = self.send_command(cmd)

        # Find content between === markers
        lines = response.split("\n")
        content_lines = []
        capturing = False

        for line in lines:
            stripped = line.rstrip("\r")
            if stripped.startswith("=== ") and stripped.endswith(" ===") and "END" not in stripped:
                capturing = True
                continue
            if stripped == "=== END ===":
                capturing = False
                continue
            if capturing:
                content_lines.append(stripped)

        return "\n".join(content_lines)

    def read_track_latest(self):
        """
        Send 'track latest' and parse the multi-file response.

        Returns:
            tuple: (track_path, files_dict)
                track_path: str like "/25-02-28/14-30-00"
                files_dict: dict of {filename: content}
        """
        response = self.send_command("track latest")
        lines = response.split("\n")

        track_path = None
        files = {}
        current_file = None
        current_lines = []

        for line in lines:
            stripped = line.rstrip("\r")

            # Parse "Latest track: /25-02-28/14-30-00"
            if stripped.startswith("Latest track: "):
                track_path = stripped[len("Latest track: "):]
                continue

            # Parse "=== /path/file.csv ==="
            if stripped.startswith("=== ") and stripped.endswith(" ==="):
                # Save previous file
                if current_file is not None:
                    files[current_file] = "\n".join(current_lines)

                if "END" in stripped:
                    current_file = None
                    current_lines = []
                    continue

                # Check for "(binary, skipped)"
                if "(binary, skipped)" in stripped:
                    continue

                # Extract path
                path = stripped[4:-4].strip()
                # Get just the filename
                current_file = path.rsplit("/", 1)[-1] if "/" in path else path
                current_lines = []
                continue

            if current_file is not None:
                current_lines.append(stripped)

        # Save last file
        if current_file is not None:
            files[current_file] = "\n".join(current_lines)

        return track_path, files

    def write_file_command(self, cmd, content):
        """
        Send a write command and transfer file content.

        Protocol:
            1. Send command
            2. Wait for "READY"
            3. Send file content
            4. Send EOF (Ctrl-D)
            5. Wait for "OK: Written N bytes"

        Returns the firmware response string.
        """
        self.ser.reset_input_buffer()
        self.ser.write((cmd + "\r\n").encode())

        # Wait for READY
        deadline = time.time() + 5
        buf = b""
        while time.time() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if chunk:
                buf += chunk
                if b"READY" in buf:
                    break
            else:
                time.sleep(0.01)

        if b"READY" not in buf:
            text = buf.decode("utf-8", errors="replace")
            raise RuntimeError(f"Did not receive READY response: {text}")

        # The firmware takes a USB packet only when it has room for it: no pacing is needed
        data = content.encode("utf-8") if isinstance(content, str) else content
        self.ser.write(data)

        # Send EOF
        self.ser.write(self.EOF)

        # Read response
        raw = self._read_until_prompt()
        return raw.decode("utf-8", errors="replace")

    def write_binary_command(self, cmd, data, progress_cb=None):
        """
        Send a binary write command and transfer raw data.

        Uses a size-prefixed protocol (no EOF marker) so that
        arbitrary binary data (including 0x04 bytes) is safe.

        Protocol:
            1. Send command (includes size)
            2. Wait for "READY"
            3. Send binary data in chunks
            4. Firmware auto-closes file when expected bytes received
            5. Wait for "OK: Written N bytes"

        Args:
            cmd: Command string (e.g., "fw upload 12345")
            data: Raw bytes to send
            progress_cb: Optional callback(sent, total) for progress

        Returns the firmware response string.
        """
        self.ser.reset_input_buffer()
        self.ser.write((cmd + "\r\n").encode())

        # Wait for READY
        deadline = time.time() + 5
        buf = b""
        while time.time() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if chunk:
                buf += chunk
                if b"READY" in buf:
                    break
            else:
                time.sleep(0.01)

        if b"READY" not in buf:
            text = buf.decode("utf-8", errors="replace")
            raise RuntimeError(f"Did not receive READY response: {text}")

        # Send binary data in chunks (no EOF marker). The firmware takes a USB packet only when it
        # has room for it: no pacing is needed
        chunk_size = 4096
        total = len(data)
        for i in range(0, total, chunk_size):
            self.ser.write(data[i:i + chunk_size])
            if progress_cb:
                progress_cb(min(i + chunk_size, total), total)

        # Wait for response (longer timeout for large files)
        raw = self._read_until_prompt(timeout=30)
        return raw.decode("utf-8", errors="replace")


class FlySightFiles:
    """
    The commands a program uses (Docs/ble.md, "fast_usb mode"), with echo off: each answer ends
    with a line starting OK or ERROR, then the prompt "> ".
    """

    def __init__(self, port=None, timeout=10):
        if port is None:
            port = find_flysight_port()
            if port is None:
                raise RuntimeError("No FlySight serial port found. Use --port to specify.")
        self.ser = serial.Serial(port, 115200, timeout=timeout)
        self.timeout = timeout
        self.ser.reset_input_buffer()
        # Echo may be on (a terminal used the port before): the first answer is read past it
        self.ser.write(b"echo off\n")
        try:
            self.answer()
        except Exception:
            self.ser.close()  # a failed opening does not keep the port
            raise

    def close(self):
        self.ser.close()

    def _read_exactly(self, n, timeout):
        data = b""
        deadline = time.time() + timeout
        while len(data) < n:
            if time.time() > deadline:
                raise TimeoutError(f"{len(data)} of {n} bytes received")
            data += self.ser.read(n - len(data))
        return data

    def _prompt(self):
        """The prompt after an answer whose only line, an ERROR one, was already read."""
        prompt = self._read_exactly(2, self.timeout)
        if prompt != b"> ":
            raise RuntimeError(f"expected the prompt, got {prompt!r}")

    def answer(self, timeout=None):
        """The lines of an answer, up to its OK or ERROR line and the prompt."""
        buf = b""
        deadline = time.time() + (timeout or self.timeout)
        while time.time() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if not chunk:
                continue
            buf += chunk
            if buf.endswith(b"\r\n> "):
                lines = buf[:-2].decode("utf-8", errors="replace").split("\r\n")[:-1]
                if lines and lines[-1].startswith(ANSWER_ENDS):
                    return lines
        raise TimeoutError(f"no complete answer: {buf[-200:]!r}")

    def run(self, cmd, timeout=None):
        """Sends a command line; returns (ok, lines), the last line being the OK or ERROR one."""
        self.ser.write(cmd.encode() + b"\n")
        lines = self.answer(timeout)
        return lines[-1].startswith("OK"), lines

    def ls(self, path="/"):
        ok, lines = self.run(f"ls {path}")
        if not ok:
            raise RuntimeError(lines[-1])
        entries = []
        for line in lines[:-1]:
            if line.startswith("D "):
                _, stamp, name = line.split(" ", 2)
                entries.append(("D", None, stamp, name))
            elif line.startswith("F "):
                _, size, stamp, name = line.split(" ", 3)
                entries.append(("F", int(size), stamp, name))
        return entries

    def get(self, path, timeout=60):
        self.ser.write(f"get {path}\n".encode())
        head = b""
        while not head.endswith(b"\r\n"):
            c = self.ser.read(1)
            if not c:
                raise TimeoutError(f"no answer to get: {head!r}")
            head += c
        line = head.decode(errors="replace").strip()
        if not line.startswith("SIZE "):
            self._prompt()
            raise RuntimeError(line)
        data = self._read_exactly(int(line[5:]), timeout)
        tail = self.answer(timeout)
        if not tail[-1].startswith("OK"):
            raise RuntimeError(tail[-1])
        return data

    def put(self, path, data, timeout=120, progress_cb=None):
        self.ser.write(f"put {len(data)} {path}\n".encode())
        head = b""
        while not head.endswith(b"\r\n"):
            c = self.ser.read(1)
            if not c:
                raise TimeoutError(f"no answer to put: {head!r}")
            head += c
        line = head.decode(errors="replace").strip()
        if line != "READY":
            self._prompt()
            raise RuntimeError(line)
        for i in range(0, len(data), 4096):
            self.ser.write(data[i:i + 4096])
            if progress_cb:
                progress_cb(min(i + 4096, len(data)), len(data))
        lines = self.answer(timeout)
        if not lines[-1].startswith("OK"):
            raise RuntimeError(lines[-1])
        return lines[-1]


def add_port_argument(parser):
    """Add the --port argument to an argparse parser."""
    parser.add_argument(
        "--port", "-p",
        default=None,
        help="Serial port (e.g., /dev/tty.usbmodemXXXX). Auto-detected if omitted.",
    )
