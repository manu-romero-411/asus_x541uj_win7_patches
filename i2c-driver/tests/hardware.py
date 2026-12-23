"""The laptop side of the test bench: LPSS block, DesignWare master and pad.

The behaviour comes from the logs taken on the real machine and from the
captures in ../captures. What matters for the driver is modelled; analogue
details are not.
"""

# pylint: disable=too-many-instance-attributes

import struct
from collections import deque

BYTE_US = 84                    # nine clocks at 107 kHz
PAD_ADDRESS = 0x15
REPORT_PERIOD_US = 10_000       # the pad reports at 100 Hz

RESETS = 0x204
IC_TAR, IC_DATA_CMD, IC_CLR_TX_ABRT = 0x04, 0x10, 0x54
IC_ENABLE, IC_STATUS, IC_TX_ABRT_SOURCE = 0x6C, 0x70, 0x80
IC_ENABLE_STATUS, IC_COMP_TYPE = 0x9C, 0xFC

# As read from the real pad, see ../captures/hid-descriptor.txt
HID_DESCRIPTOR = bytes.fromhex(
    "1e000001640102000300100004000000"
    "05000600f3044530110000000000")


class Pad:
    """ELAN1200: HID over I2C v1.00, one report per contact."""

    def __init__(self, clock):
        self.clock = clock
        self.awake = True
        self.mode = 0                   # 0 mouse, 3 touchpad
        self.ignored_commands = 0       # SET_POWER(on) to swallow: slow to wake
        self.absent_until = 0           # does not even acknowledge its address
        self.pointer = None
        self.latched = b""              # the answer to the last GET_REPORT
        self.queue = deque()
        self.scan = deque()             # what is left to read of the last scan
        self.commands = []

    def touch(self, points, contact=0, start_ms=0, lift=True, **options):
        """Queue one finger: a report every 10 ms, at the given (x, y) points.

        lift=False leaves out the last report, the one with the tip up, which is
        what the real pad does now and then. Options: button (one value, or a
        list with one per point), contacts (the count in the report) and size.
        """
        button = options.get("button", 0)
        buttons = button if isinstance(button, list) else [button] * len(points)
        frames = [(*point, 3, pressed) for point, pressed in zip(points, buttons)]
        if lift:
            frames.append((*points[-1], 1, 0))
        due = self.clock() + start_ms * 1000
        for x, y, flags, pressed in frames:
            self.queue.append((due, struct.pack(
                "<HBBHHHBBBBH", 16, 4, contact << 4 | flags, x, y, due // 100 & 0xFFFF,
                options.get("contacts", 1), pressed, *options.get("size", (28, 53)), 0)))
            due += REPORT_PERIOD_US
        self.queue = deque(sorted(self.queue, key=lambda item: item[0]))

    def next_report(self):
        """The newest scan, one report per finger. The pad keeps no others: the
        logs polled at 21 ms show scan times 20 ms apart, not a queue.
        """
        if not self.scan:
            while self.queue and self.queue[0][0] <= self.clock():
                due, report = self.queue.popleft()
                if self.scan and due - self.scan[-1][0] > REPORT_PERIOD_US // 2:
                    self.scan.clear()
                self.scan.append((due, report))
        return self.scan.popleft()[1] if self.scan else b""

    def write(self, data):
        """A complete write, from its START to a STOP or a repeated START."""
        self.pointer = None
        if data[:2] == b"\x05\x00" and len(data) >= 4:
            self.command(data)
        elif len(data) == 2:
            self.pointer = struct.unpack("<H", data)[0]

    def command(self, data):
        """SET_POWER, SET_REPORT and GET_REPORT, the ones the driver uses."""
        self.commands.append(data[2:])
        if data[3] == 0x08:
            if data[2] == 0 and self.ignored_commands:
                self.ignored_commands -= 1
                return
            self.awake = data[2] == 0
            if not self.awake:
                self.mode = 0
        elif self.awake and data[2:4] == b"\x33\x02":
            self.latched = bytes([5, 0, 3, self.mode, 0])
        elif self.awake and data[3] == 0x03 and data[4:8] == b"\x06\x00\x05\x00":
            if data[2] == 0x33 and data[8] == 3:
                self.mode = data[9]

    def read(self):
        """The bytes of one read, padded for ever."""
        if self.pointer == 1:
            answer = HID_DESCRIPTOR
        elif self.pointer == 6:
            answer = self.latched
        else:
            answer = self.next_report() if self.awake else b""
            if answer and self.mode != 3:
                answer = bytes([6, 0, 1, 0, 1, 1])
        self.pointer = None
        yield from answer
        while True:
            yield 0


class Controller:
    """00:15.1, from the BAR inwards."""

    def __init__(self, clock, who):
        self.clock = clock
        self.who = who                  # who is touching the registers right now
        self.pad = Pad(clock)
        self.powered = False
        self.owner = None
        self.reads_while_off = 0
        self.registers = {}
        self.idle_at = self.abort_source = 0
        self.received = deque()         # (when, byte)
        self.sending = bytearray()
        self.reading = None
        self.in_transaction = False

    def power_off(self):
        """D3: the block forgets everything and reads zero."""
        self.powered = False
        self.registers.clear()
        self.reset_core()

    def power_on(self):
        """D0: power is back, the core is still held in reset."""
        self.powered = True

    def reset_core(self):
        """Back to an idle master with empty FIFOs."""
        self.idle_at = self.abort_source = 0
        self.received.clear()
        self.sending.clear()
        self.reading = None
        self.in_transaction = False

    def next_event(self):
        """When the byte on the wire arrives, or zero if there is none."""
        return self.received[0][0] if self.received else self.idle_at

    @property
    def alive(self):
        """Powered and out of reset."""
        return self.powered and self.registers.get(RESETS) == 7

    def check_single_user(self):
        """Two contexts in the middle of the same transaction is the v66 bug."""
        me = self.who()
        if self.in_transaction and self.owner not in (None, me):
            raise AssertionError(f"{me} touched the bus in a transaction of {self.owner}")
        self.owner = me

    def mmio_read(self, offset):
        """A 32-bit register read."""
        if not self.powered:
            self.reads_while_off += 1
            return 0
        if offset == RESETS:
            return self.registers.get(RESETS, 0)
        if not self.alive:
            return 0
        self.check_single_user()
        if offset == IC_DATA_CMD:
            return self.received.popleft()[1]
        if offset == IC_CLR_TX_ABRT:
            self.abort_source = 0
        busy = self.in_transaction or self.clock() < self.idle_at
        ready = self.received and self.received[0][0] <= self.clock()
        return {
            IC_COMP_TYPE: 0x44570140,
            IC_STATUS: 0x02 | (0x08 if ready else 0) | (0x20 if busy else 0),
            IC_TX_ABRT_SOURCE: self.abort_source,
            IC_ENABLE_STATUS: self.registers.get(IC_ENABLE, 0) & 1,
        }.get(offset, self.registers.get(offset, 0))

    def mmio_write(self, offset, value):
        """A 32-bit register write."""
        if not self.powered or (offset != RESETS and not self.alive):
            return
        if offset == RESETS:
            self.reset_core()
        else:
            self.check_single_user()
        if offset == IC_ENABLE and value != 1:
            self.reset_core()
        if offset == IC_DATA_CMD:
            self.bus(value)
        else:
            self.registers[offset] = value

    def bus(self, command):
        """One entry of the transmit FIFO."""
        read, stop, restart = command & 0x100, command & 0x200, command & 0x400
        self.idle_at = max(self.idle_at, self.clock()) + BYTE_US

        if (self.registers.get(IC_TAR) != PAD_ADDRESS
                or self.clock() < self.pad.absent_until):
            self.abort_source = 1       # nobody acknowledged the address
            self.in_transaction = False
            return
        self.in_transaction = True

        # A RESTART goes out before the byte that carries it.
        if self.sending and (restart or read):
            self.pad.write(bytes(self.sending))
            self.sending.clear()
        if read:
            if self.reading is None or restart:
                self.reading = self.pad.read()
            self.received.append((self.idle_at, next(self.reading)))
        else:
            self.sending.append(command & 0xFF)
        if stop:
            if self.sending:
                self.pad.write(bytes(self.sending))
                self.sending.clear()
            self.reading = None
            self.in_transaction = False
