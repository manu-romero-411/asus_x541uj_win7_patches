"""elan1200.sys, the real binary, on the bench of winkernel.py.

    pip install ziglang unicorn pefile
    python -m unittest discover -s i2c-driver/tests -v

ELAN_SYS=path/to/elan1200.sys tests that file instead of building one.
"""

import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from winkernel import (CLOCK_TICK_US, D0, D3, IOCTL_MOUSE_ATTRIBUTES,
                       IOCTL_MOUSE_CONNECT, MJ_CREATE, MJ_INTERNAL_CONTROL, MJ_PNP,
                       MJ_POWER, MN_REMOVE, MN_SET_POWER, MN_START, SUCCESS,
                       SYSTEM_SLEEPING3, SYSTEM_WORKING, Call, Kernel)

LEFT_DOWN, LEFT_UP, RIGHT_DOWN, RIGHT_UP = 0x01, 0x02, 0x04, 0x08
WHEEL, HWHEEL = 0x400, 0x800
MIDDLE = (1600, 1100)
CLASS_DEVICE = 0x11111000
GAIN = 0.5      # pixels per pad unit, the default Sensitivity


def build():
    """The driver under test, with its log compiled in."""
    if "ELAN_SYS" in os.environ:
        return os.environ["ELAN_SYS"]
    folder = tempfile.mkdtemp(prefix="elan1200-")
    script = Path(__file__).parent.parent / "driver" / "build.sh"
    subprocess.run([script, folder], check=True, stdout=subprocess.DEVNULL)
    return f"{folder}/elan1200.sys"


class Laptop(Kernel):
    """The kernel plus what PnP and mouclass.sys do around this driver."""

    def start(self):
        """From power on to a running device."""
        self.call("boot", self.boot())
        return self

    def boot(self):
        """DriverEntry, AddDevice, mouclass connects, IRP_MN_START_DEVICE."""
        assert (yield Call(self.entry, (self.driver, 0))) == SUCCESS
        add_device = self.get(self.get(self.driver + 0x30) + 8)
        assert (yield Call(add_device, (self.driver, self.pdo))) == SUCCESS

        connect = self.alloc()
        self.put(connect, CLASS_DEVICE)
        self.put(connect + 8, self.class_service)
        assert (yield from self.send(self.new_irp(MJ_INTERNAL_CONTROL, parameters=(
            (0x10, 16), (0x18, IOCTL_MOUSE_CONNECT), (0x20, connect))))) == SUCCESS

        resources = self.alloc()
        self.cpu.mem_write(resources, struct.pack(
            "<IIIHHI BBHIIII BBHQI", 1, 5, 0, 1, 1, 2,
            2, 3, 0, 0x11, 0x11, 1, 0, 3, 1, 0, 0xEF336000, 0x1000))
        assert (yield from self.send(self.new_irp(
            MJ_PNP, MN_START, ((0x10, resources),)))) == SUCCESS
        assert (yield from self.send(self.new_irp(MJ_CREATE))) == SUCCESS

    def device_power(self, state):
        """What PoRequestPowerIrp ends up sending."""
        return self.send(self.new_irp(MJ_POWER, MN_SET_POWER, ((0x10, 1), (0x18, state))))

    def system_power(self, state):
        """The power manager announces a system state."""
        return self.send(self.new_irp(MJ_POWER, MN_SET_POWER, ((0x10, 0), (0x18, state))))

    def suspend(self):
        """mouclass first asks for D3 and then lets the S3 request through."""
        assert (yield from self.device_power(D3)) == SUCCESS
        assert (yield from self.system_power(SYSTEM_SLEEPING3)) == SUCCESS

    def resume_from_sleep(self):
        """S0 comes back up, and on its completion mouclass asks for D0."""
        assert (yield from self.system_power(SYSTEM_WORKING)) == SUCCESS
        assert (yield from self.device_power(D0)) == SUCCESS

    def sleep(self):
        """A whole S3 cycle. The interrupt time stands still while asleep."""
        self.call("suspend", self.suspend())
        assert not self.hardware.powered
        self.run(limit_ms=50)               # the other devices go down
        self.log.append((self.now_us, "-- S3 --"))
        self.run(limit_ms=50)               # and come back before this one
        self.call("resume", self.resume_from_sleep())

    def running(self):
        """Is the driver polling a pad that is in touchpad mode?"""
        return bool(self.timers) and self.hardware.pad.mode == 3

    def settle(self, limit_ms=10_000):
        """Wait for the touchpad to be up."""
        assert self.run(self.running, limit_ms), "\n".join(line for _, line in self.log)
        return self

    def play(self, milliseconds):
        """Let time pass and return the mouse packets that came out."""
        first = len(self.mouse)
        self.run(limit_ms=milliseconds)
        return self.mouse[first:]

    def printed(self, text):
        """Did the driver say this?"""
        return any(text in line for _, line in self.log)


def buttons(packets):
    """Only the button changes, in order."""
    return [packet[3] for packet in packets if packet[3] and packet[3] not in (WHEEL, HWHEEL)]


def travel(packets):
    """How far the pointer went."""
    return sum(packet[1] for packet in packets), sum(packet[2] for packet in packets)


def line(start, end, steps):
    """A finger that moves in a straight line."""
    return [tuple(a + (b - a) * i // (steps - 1) for a, b in zip(start, end))
            for i in range(steps)]


class DriverTest(unittest.TestCase):
    """Common fixture: a machine that has just booted."""

    @classmethod
    def setUpClass(cls):
        cls.image = build()

    def setUp(self):
        self.pc = Laptop(self.image).start().settle()
        self.pad = self.pc.hardware.pad


class StartTest(DriverTest):
    """The device stack: start, connect, stop."""

    def test_cold_boot(self):
        """The pad is up within a second and nobody had to start anything."""
        self.assertTrue(self.pc.printed("touchpad running after 1 attempt"))
        self.assertTrue(self.pc.printed("pad 04f3:3045 -> 0x00000000"))
        self.assertLess(self.pc.now_us, 2_000_000)

    def test_slow_pad(self):
        """A pad that misses its first wake-up call gets another."""
        pc = Laptop(self.image)
        pc.hardware.pad.awake = False
        pc.hardware.pad.ignored_commands = 2
        pc.start().settle()
        self.assertTrue(pc.printed("touchpad running after 3 attempt"))

    def test_mouse_attributes(self):
        """win32k learns that there is a wheel."""
        buffer = self.pc.alloc()
        irp = self.pc.new_irp(MJ_INTERNAL_CONTROL, parameters=(
            (0x08, 12), (0x18, IOCTL_MOUSE_ATTRIBUTES)), buffer=buffer)
        self.assertEqual(self.pc.call("query", self.pc.send(irp)), SUCCESS)
        self.assertEqual(self.pc.get(buffer, "H"), 0x8100)

    def test_second_connect_is_refused(self):
        """One class driver at a time."""
        irp = self.pc.new_irp(MJ_INTERNAL_CONTROL, parameters=(
            (0x10, 16), (0x18, IOCTL_MOUSE_CONNECT), (0x20, self.pc.alloc())))
        self.assertEqual(self.pc.call("connect", self.pc.send(irp)), 0xC0000043)

    def test_remove_while_touching(self):
        """Disabling the device in the middle of a movement leaves nothing alive."""
        self.pad.touch(line((500, 500), (2500, 1500), 100))
        self.pc.play(200)
        irp = self.pc.new_irp(MJ_PNP, MN_REMOVE)
        self.assertEqual(self.pc.call("remove", self.pc.send(irp)), SUCCESS)
        self.assertIsNone(self.pc.device)
        self.assertEqual(self.pc.play(3000), [])


class SleepTest(DriverTest):
    """S3, the reason this driver was rewritten."""

    def test_pointer_moves_after_sleep(self):
        """The whole point."""
        for _ in range(5):
            self.pc.sleep()
            self.pc.settle(1000)
            self.pad.touch(line((800, 800), (1800, 800), 50))
            dx, dy = travel(self.pc.play(1000))
            self.assertGreater(dx, 900 * GAIN)
            self.assertEqual(dy, 0)
        self.assertEqual(self.pc.hardware.reads_while_off, 0)

    def test_pad_is_told_to_sleep_and_wake(self):
        """SET_POWER(sleep) before D3, SET_POWER(on) before anything else."""
        self.pad.commands.clear()
        self.pc.sleep()
        self.pc.settle()
        self.assertEqual(self.pad.commands[:2], [b"\x01\x08", b"\x00\x08"])

    def test_clock_is_given_back(self):
        """The finer clock tick costs battery: only while the pad is read."""
        self.assertEqual(self.pc.tick_us, 5000)
        self.pc.call("suspend", self.pc.suspend())
        self.assertEqual(self.pc.tick_us, CLOCK_TICK_US)

    def test_no_button_stays_pressed(self):
        """Closing the lid in the middle of a drag must not leave it dragging."""
        self.pad.touch(line((800, 800), (1800, 800), 100), button=1)
        self.pc.play(300)
        self.pc.sleep()
        self.pc.settle()
        self.assertEqual(buttons(self.pc.mouse), [LEFT_DOWN, LEFT_UP])

    def test_sleep_during_bring_up(self):
        """Suspended before the pad was even ready."""
        pc = Laptop(self.image)
        pc.start()
        pc.run(limit_ms=30)
        self.assertFalse(pc.running())
        pc.sleep()
        pc.settle(1000)

    def test_never_gives_up(self):
        """v66 stopped at fifteen attempts. A pad that takes minutes still comes."""
        self.pad.absent_until = self.pc.now_us + 180_000_000
        self.pc.sleep()
        self.pc.run(limit_ms=170_000)
        self.assertFalse(self.pc.running())
        self.pc.settle(15_000)

    def test_recovers_without_a_sleep(self):
        """The block loses power by itself and later comes back."""
        self.pc.hardware.power_off()
        self.pc.run(limit_ms=5000)
        self.assertTrue(self.pc.printed("the controller stopped answering"))
        self.pc.hardware.power_on()
        self.pc.settle(3000)

    def test_mouse_mode_is_corrected(self):
        """A pad that falls back to mouse mode is put back in touchpad mode."""
        self.pad.mode = 0
        self.pad.touch([MIDDLE] * 150)
        self.pc.run(limit_ms=3000)
        self.assertEqual(self.pad.mode, 3)


class TouchTest(DriverTest):
    """Gestures, with and without the last report of each finger."""

    def both(self, points, expected, **options):
        """The same touch, with the final report and without it."""
        for lift in (True, False):
            with self.subTest(lift=lift):
                self.pad.touch(points, lift=lift, **options)
                self.assertEqual(buttons(self.pc.play(1500)), expected)

    def test_tap(self):
        """100 ms, no movement: a left click."""
        self.both([MIDDLE] * 10, [LEFT_DOWN, LEFT_UP])

    def test_long_touch_is_not_a_tap(self):
        """Half a second resting is not a click."""
        self.both([MIDDLE] * 50, [])

    def test_double_tap(self):
        """Two taps: two clicks."""
        for lift in (True, False):
            with self.subTest(lift=lift):
                self.pad.touch([MIDDLE] * 8, lift=lift)
                self.pad.touch([MIDDLE] * 8, start_ms=300, lift=lift)
                self.assertEqual(buttons(self.pc.play(1500)),
                                 [LEFT_DOWN, LEFT_UP] * 2)

    def test_two_finger_tap(self):
        """A right click."""
        for lift in (True, False):
            with self.subTest(lift=lift):
                for contact in (0, 1):
                    self.pad.touch([(1400 + 400 * contact, 1000)] * 10, contact,
                                   start_ms=5 * contact, lift=lift, contacts=2)
                self.assertEqual(buttons(self.pc.play(1500)), [RIGHT_DOWN, RIGHT_UP])

    def test_scroll(self):
        """Each direction turns its wheel, and natural scrolling is the other way round."""
        for (x, y), expected in (((0, 800), (WHEEL, 120)), ((0, -800), (WHEEL, -120)),
                                 ((800, 0), (HWHEEL, -120)), ((-800, 0), (HWHEEL, 120)),
                                 ((300, 800), (WHEEL, 120)), ((800, 300), (HWHEEL, -120))):
            for natural in (1, 0):
                self.pc.registry["NaturalScroll"] = natural
                self.pc.play(2500)
                with self.subTest(x=x, y=y, natural=natural):
                    for contact in (0, 1):
                        start = (1300 + 400 * contact, 1100)
                        self.pad.touch(line(start, (start[0] + x, start[1] + y), 40),
                                       contact, 5 * contact, contacts=2)
                    packets = self.pc.play(2000)
                    self.assertGreater(len(packets), 10)
                    wheel, delta = expected
                    self.assertEqual({packet[3:5] for packet in packets},
                                     {(wheel, delta if natural else -delta)})

    def test_scroll_keeps_its_direction(self):
        """Fingers that go down and then curve away do not move the page sideways."""
        for contact in (0, 1):
            x = 1300 + 400 * contact
            self.pad.touch(line((x, 600), (x, 1000), 20) + line((x, 1000), (x + 600, 1100), 30),
                           contact, 5 * contact, contacts=2)
        self.assertEqual({packet[3] for packet in self.pc.play(2000)}, {WHEEL})

    def test_physical_buttons(self):
        """The bottom strip, split in the middle; anywhere else is a left click."""
        for point, expected in (((600, 2100), [LEFT_DOWN, LEFT_UP]),
                                ((2600, 2100), [RIGHT_DOWN, RIGHT_UP]),
                                ((2600, 900), [LEFT_DOWN, LEFT_UP])):
            with self.subTest(point=point):
                self.pad.touch([point] * 20, button=1)
                self.assertEqual(buttons(self.pc.play(1500)), expected)

    def test_right_button_with_another_finger_on_the_pad(self):
        """The press arrives in the report of the finger that is not pressing."""
        press = [0] * 10 + [1] * 10
        self.pad.touch([(1200, 900)] * 20, 0, 0, button=press, contacts=2)
        self.pad.touch([(2600, 2100)] * 20, 1, 5, button=press, contacts=0)
        self.assertEqual(buttons(self.pc.play(1500)), [RIGHT_DOWN, RIGHT_UP])

    def press(self, held, rest, lift=True):
        """The habit of a Mac: slide to the target and press right there."""
        slide = line((1000, 900), (1400, 900), 30)
        self.pad.touch(slide + [(1400, 900)] * (10 + held + rest), lift=lift,
                       button=[0] * 40 + [1] * held + [0] * rest)
        return buttons(self.pc.play(1500))

    def test_press_without_lifting(self):
        """However long the finger stays after the button, it is one click."""
        for rest in (2, 6, 10, 20, 30, 60):
            for lift in (True, False):
                with self.subTest(rest=rest, lift=lift):
                    self.assertEqual(self.press(8, rest, lift), [LEFT_DOWN, LEFT_UP])

    def test_two_presses_are_two_clicks(self):
        """A real double click with the button still is one."""
        self.pad.touch([MIDDLE] * 60, button=[0] * 10 + [1] * 8 + [0] * 8 + [1] * 8 + [0] * 26)
        self.assertEqual(buttons(self.pc.play(1500)), [LEFT_DOWN, LEFT_UP] * 2)

    def test_tap_after_a_press(self):
        """The next touch is a new one, and may tap."""
        self.press(8, 10)
        self.pad.touch([MIDDLE] * 10)
        self.assertEqual(buttons(self.pc.play(1500)), [LEFT_DOWN, LEFT_UP])

    def test_press_with_another_finger_resting(self):
        """Letting go of the button and of the pad is not a two-finger tap."""
        press = [0] * 10 + [1] * 8 + [0] * 12
        for contact, x in enumerate((1200, 1700)):
            self.pad.touch([(x, 1000)] * 30, contact, button=press, contacts=2)
        self.assertEqual(buttons(self.pc.play(1500)), [LEFT_DOWN, LEFT_UP])

    def test_palm(self):
        """Something as big as a palm does nothing."""
        self.pad.touch(line((800, 800), (1800, 900), 50), size=(60, 140))
        self.assertEqual(self.pc.play(1000), [])

    def test_settings_apply_live(self):
        """Doubling the sensitivity in the registry doubles the travel."""
        self.pc.registry["Smooth"] = 0
        self.pc.play(2500)
        self.pad.touch(line((800, 800), (1800, 800), 50))
        before = travel(self.pc.play(1000))[0]
        self.pc.registry["Sensitivity"] = 100
        self.pc.play(2500)
        self.pad.touch(line((800, 800), (1800, 800), 50))
        self.assertAlmostEqual(travel(self.pc.play(1000))[0], 2 * before, delta=2)

    def test_settings_out_of_range_are_ignored(self):
        """A typo in the registry must not freeze the pointer."""
        self.pc.registry["Sensitivity"] = 0
        self.pc.play(2500)
        self.pad.touch(line((800, 800), (1800, 800), 50))
        self.assertGreater(travel(self.pc.play(1000))[0], 900 * GAIN)


class GrabTest(DriverTest):
    """Taps in a row, and a touch that drags after them."""

    def test_tap_and_drag(self):
        """The second touch finds the button of the tap still down: one long press."""
        for lift in (True, False):
            with self.subTest(lift=lift):
                self.pad.touch([MIDDLE] * 8, lift=lift)
                self.pad.touch(line(MIDDLE, (2400, 1100), 40), start_ms=215, lift=lift)
                packets = self.pc.play(2000)
                self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP])
                self.assertGreater(travel(packets)[0], 700 * GAIN)

    def grab(self, still, end, start_ms=215):
        """Tap, second touch that waits and then moves: where each button change lands."""
        self.pad.touch([MIDDLE] * 8)
        self.pad.touch([MIDDLE] * still + line(MIDDLE, end, 60), start_ms=start_ms)
        packets = self.pc.play(3000)
        self.pc.play(1000)
        return [(packet[3], travel(packets[:i + 1]))
                for i, packet in enumerate(packets) if packet[3]]

    def test_grab_presses_where_the_pointer_was(self):
        """And not 3.5 mm further on, outside the title bar. In any direction."""
        for x, y in ((0, 600), (0, -600), (600, 0), (-600, 0)):
            with self.subTest(x=x, y=y):
                down, release = self.grab(0, (MIDDLE[0] + x, MIDDLE[1] + y))
                self.assertEqual(down, (LEFT_DOWN, (0, 0)))
                self.assertEqual(release[0], LEFT_UP)
                self.assertAlmostEqual(abs(sum(release[1])), 530 * GAIN, delta=8)

    def test_grab_after_holding_still(self):
        """A pause before moving, or moving slowly, is a grab all the same."""
        for still, distance in ((60, 600), (100, 600), (0, 90)):
            with self.subTest(still=still, distance=distance):
                down, release = self.grab(still, (MIDDLE[0], MIDDLE[1] + distance))
                self.assertEqual(down, (LEFT_DOWN, (0, 0)))
                self.assertEqual(release[0], LEFT_UP)
                self.assertGreater(release[1][1], distance * GAIN / 5)

    def test_moving_on_after_a_tap_is_not_a_drag(self):
        """Too late, too far, or after a short stroke: one click, and the pointer moves."""
        for slide, gap, back in ((0, 300, 0), (0, 120, 280), (40, 120, 90)):
            with self.subTest(slide=slide, gap=gap, back=back):
                end = MIDDLE[0] + slide
                self.pad.touch(line(MIDDLE, (end, MIDDLE[1]), 12))
                self.pad.touch(line((end - back, 1100), (end - back + 600, 1100), 60),
                               start_ms=120 + gap)
                packets = self.pc.play(3000)
                self.pc.play(1000)
                self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP])
                press, release = (i for i, packet in enumerate(packets) if packet[3])
                self.assertLessEqual(travel(packets[press:release + 1])[0], 12)
                self.assertAlmostEqual(travel(packets)[0], 600 * GAIN, delta=6)

    def test_slow_double_tap(self):
        """Past the time to drag, two taps are two clicks in the same place."""
        self.pad.touch([MIDDLE] * 8)
        self.pad.touch([MIDDLE] * 8, start_ms=430)
        packets = self.pc.play(1500)
        self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP] * 2)
        self.assertEqual(travel(packets), (0, 0))

    def taps(self, count, then=(), size=(28, 53)):
        """Taps of 80 ms every 200, a last touch, and what comes out of it all."""
        for i in range(count):
            self.pad.touch([MIDDLE] * 8, start_ms=200 * i)
        if then:
            self.pad.touch(then, start_ms=200 * count, size=size)
        packets = self.pc.play(200 * count + 10 * len(then) + 1500)
        self.pc.play(1000)
        return packets

    def test_any_number_of_taps(self):
        """Each one is a click in the same place, and well within a double click."""
        for count in range(1, 6):
            with self.subTest(count=count):
                packets = self.taps(count)
                self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP] * count)
                self.assertEqual(travel(packets), (0, 0))
                presses = [packet[0] for packet in packets if packet[3] == LEFT_DOWN]
                for one, two in zip(presses, presses[1:]):
                    self.assertLess(two - one, 300_000)

    def test_drag_after_several_taps(self):
        """The last press is the drag: two taps select by words, three by paragraphs."""
        for count in (1, 2, 3):
            for still in (0, 60):
                with self.subTest(count=count, still=still):
                    packets = self.taps(count, [MIDDLE] * still + line(MIDDLE, (2200, 1100), 60))
                    self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP] * count)
                    last = max(i for i, packet in enumerate(packets) if packet[3] == LEFT_DOWN)
                    self.assertEqual(travel(packets[:last + 1]), (0, 0))
                    self.assertAlmostEqual(travel(packets[last:-1])[0], 565 * GAIN, delta=35)

    def test_drag_starts_gently(self):
        """No step is longer than the finger's own: 10 units, 5 pixels."""
        steps = [packet[1] for packet in self.taps(2, line(MIDDLE, (2200, 1100), 61))]
        self.assertLessEqual(max(steps), 6)
        self.assertGreater(sum(steps), 500 * GAIN)

    def test_a_trembling_finger_taps(self):
        """A finger that shakes 2 or 3 units goes nowhere, however long it stays."""
        for shake in (2, 3):
            for reports in (8, 20, 30):
                with self.subTest(shake=shake, reports=reports):
                    self.pad.touch([(1600 + shake * (i % 2), 1100) for i in range(reports)])
                    self.pad.touch(line(MIDDLE, (2200, 1100), 60), start_ms=10 * reports + 100)
                    packets = self.pc.play(3000)
                    self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP])
                    self.assertGreater(travel(packets)[0], 500 * GAIN)

    def test_a_firm_finger_is_not_a_palm(self):
        """It gets as big as one when it holds on: at the start of the drag, or halfway."""
        for soft in (4, 30):
            with self.subTest(soft=soft):
                path = line(MIDDLE, (2200, 1100), 60)
                self.pad.touch([MIDDLE] * 8)
                self.pad.touch(path[:soft], start_ms=200, lift=False)
                self.pad.touch(path[soft:], start_ms=200 + 10 * soft, size=(60, 140))
                packets = self.pc.play(3000)
                self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP])
                self.assertGreater(travel(packets)[0], 500 * GAIN)

    def test_the_button_never_stays_down(self):
        """Whatever the touch after a tap turns into, somebody lets go."""
        rest = [MIDDLE] * 100
        for name, then, size in (("palm", rest, (60, 140)),
                                 ("top band", line(MIDDLE, (1600, 100), 100), (28, 53)),
                                 ("too far", line((2400, 1100), (2500, 1100), 100), (28, 53))):
            with self.subTest(name=name):
                self.assertEqual(buttons(self.taps(1, then, size)), [LEFT_DOWN, LEFT_UP])
        self.pad.touch([MIDDLE] * 8)            # a finger that flattens into a palm
        self.pad.touch([MIDDLE] * 5, start_ms=200, lift=False)
        self.pad.touch([MIDDLE] * 100, start_ms=250, size=(60, 140))
        self.assertEqual(buttons(self.pc.play(3500)), [LEFT_DOWN, LEFT_UP])
        self.pad.touch([MIDDLE] * 8)
        for contact, x in enumerate((1500, 1700)):
            self.pad.touch([(x, 1100)] * 60, contact, 200 + 50 * contact, contacts=2)
        self.assertEqual(buttons(self.pc.play(2000)), [LEFT_DOWN, LEFT_UP])

    def test_sleep_in_the_middle_of_a_tap(self):
        """The pad goes away with the button of a tap down."""
        self.pad.touch([MIDDLE] * 8)
        first = len(self.pc.mouse)
        self.pc.play(150)
        self.pc.sleep()
        self.assertEqual(buttons(self.pc.mouse[first:]), [LEFT_DOWN, LEFT_UP])


class PointerTest(DriverTest):
    """How the pointer follows the finger."""

    def test_slow_movement_arrives(self):
        """From 3 mm/s up, the pointer covers the distance of the finger."""
        for units in (40, 80, 160, 400):
            with self.subTest(units=units):
                self.pad.touch(line((800, 1000), (800 + units, 1000), 40))
                self.assertAlmostEqual(travel(self.pc.play(1000))[0], units * GAIN, delta=3)

    def test_steady_movement_is_steady(self):
        """13 units per report are 6.5 pixels: sixes and sevens, nothing else."""
        self.pad.touch(line((800, 1000), (1567, 1000), 60))
        steps = [packet[1] for packet in self.pc.play(1000)]
        self.assertLessEqual(set(steps[6:-6]), {6, 7})

    def test_resting_finger_is_still(self):
        """The tremor of a finger that is not moving never reaches the pointer."""
        self.pad.touch([(1000 + i * 7 % 3, 1000 + i * 5 % 3) for i in range(200)])
        self.assertEqual(self.pc.play(3000), [])

    def test_one_finger_presses_and_another_points(self):
        """Near or far, and with the thumb flat: the pointer follows the finger that
        moves, with the button down and after it, until the thumb lifts.
        """
        press = [0] * 10 + [1] * 50 + [0] * 20
        for thumb, start, size in (((900, 2100), (1200, 1000), (28, 53)),
                                   ((500, 2100), (1900, 900), (28, 53)),
                                   ((900, 2100), (1200, 1000), (70, 120))):
            with self.subTest(thumb=thumb, size=size):
                self.pad.touch([thumb] * 80, 0, button=press, contacts=2, size=size)
                self.pad.touch([start] * 20 + line(start, (start[0] + 500, start[1]), 60),
                               1, button=press, contacts=0)
                packets = self.pc.play(2000)
                self.assertEqual(buttons(packets), [LEFT_DOWN, LEFT_UP])
                self.assertAlmostEqual(travel(packets)[0], 500 * GAIN, delta=10)
                self.assertNotIn(WHEEL, [packet[3] for packet in packets])
                self.pc.play(1500)

    def test_drag_starts_without_a_jump(self):
        """What the finger slides while pressing is not paid back later."""
        self.pad.touch([MIDDLE] * 10 + line(MIDDLE, (2100, 1100), 51), button=1)
        steps = [packet[1] for packet in self.pc.play(1500)]
        self.assertLessEqual(max(steps), 6)
        self.assertGreater(sum(steps), 400 * GAIN)


if __name__ == "__main__":
    unittest.main()
