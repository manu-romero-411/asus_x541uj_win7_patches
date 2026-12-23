"""Just enough of the Windows 7 x64 kernel to run elan1200.sys on Linux.

The real .sys, the one that gets shipped, is loaded into the Unicorn CPU
emulator. Its imports land in Python, its MMIO lands in hardware.py, and time is
virtual. The bench enforces the rules a real kernel punishes with a blue screen:
no waiting at DISPATCH_LEVEL, no touching an unmapped BAR, no completing a
request twice.

Structure offsets are those of the public symbols of Windows 7 SP1 x64, and not
the ones of the headers the driver is built with, so a header that got one wrong
would show up here.
"""

# Methods called k_Something carry the name of the export they stand for, and one
# class holds them all because they share one machine.
# pylint: disable=invalid-name, too-many-public-methods, too-many-instance-attributes

import heapq
import itertools
import re
import struct
from collections.abc import Callable
from dataclasses import dataclass, field
from types import GeneratorType

import pefile
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_64, UC_TLB_VIRTUAL, Uc
from unicorn.x86_const import (UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RAX,
                               UC_X86_REG_RBP, UC_X86_REG_RBX, UC_X86_REG_RCX,
                               UC_X86_REG_RDI, UC_X86_REG_RDX, UC_X86_REG_RIP,
                               UC_X86_REG_RSI, UC_X86_REG_RSP)

from hardware import Controller

IMAGE, STUBS, POOL, STACKS = 0x180000000, 0x7000_0000, 0x1000_0000, 0x2000_0000
SHARED_DATA, BAR = 0xFFFFF78000000000, 0x6000_0000
STACK_SIZE = 0x10000

SUCCESS, PENDING, UNSUCCESSFUL = 0, 0x103, 0xC0000001
MJ_CREATE, MJ_INTERNAL_CONTROL, MJ_POWER, MJ_PNP = 0x00, 0x0F, 0x16, 0x1B
MN_START, MN_REMOVE, MN_SET_POWER = 0x00, 0x02, 0x02
D0, D3 = 1, 4
SYSTEM_WORKING, SYSTEM_SLEEPING3 = 1, 4
PASSIVE, DISPATCH = 0, 2
CLOCK_TICK_US = 15_600          # what Windows 7 does when nobody asks for more

# mov reg, cr8 and mov cr8, reg: how KeRaiseIrql and KeLowerIrql are inlined
CR8_ACCESS = re.compile(rb"\x44\x0f([\x20\x22])([\xc0-\xc7])", re.DOTALL)
LOW_REGISTERS = (UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RBX,
                 UC_X86_REG_RSP, UC_X86_REG_RBP, UC_X86_REG_RSI, UC_X86_REG_RDI)
IOCTL_MOUSE_CONNECT, IOCTL_MOUSE_ATTRIBUTES = 0x0F0203, 0x0F0000


class BlueScreen(AssertionError):
    """Something that would have taken the real machine down."""


@dataclass
class Call:
    """Yielded by a handler: run this guest function and send me its result."""

    function: int
    arguments: tuple


@dataclass
class Wait:
    """Yielded by a handler: come back when ready() is true or time runs out."""

    ready: Callable[[], bool]
    timeout_us: int | None = None


@dataclass
class Context:
    """A thread, or a DPC: registers plus the handlers waiting on guest calls."""

    name: str
    stack: int
    handlers: list = field(default_factory=list)
    saved: object = None
    wait: Callable[[], bool] | None = None
    deadline: int | None = None
    result: object = None
    finished: bool = False


class Kernel:
    """The emulated machine, with elan1200.sys loaded."""

    def __init__(self, image, registry=None):
        self.now_us = 1_000_000
        self.tick_us = CLOCK_TICK_US
        self.registry = dict(registry or {})
        self.log = []
        self.mouse = []
        self.irql = PASSIVE
        self.pool = itertools.count(POOL, 0x4000)
        self.stacks = itertools.count(STACKS, STACK_SIZE)
        self.dpc_stack = next(self.stacks) + STACK_SIZE - 0x100
        self.contexts = []
        self.current = None
        self.timers = []
        self.signalled = {}
        self.mutexes = {}
        self.dpcs = {}
        self.irps = {}
        self.threads = {}
        self.locks = {}
        self.mapped = False
        self.hardware = Controller(lambda: self.now_us,
                                   lambda: self.current.name if self.current else "?")

        self.cpu = Uc(UC_ARCH_X86, UC_MODE_64)
        self.cpu.ctl_set_tlb_mode(UC_TLB_VIRTUAL)       # or it drops the top bits
        self.cpu.mem_map(POOL, 0x400_0000)
        self.cpu.mem_map(STACKS, 0x400_0000)
        self.cpu.mem_map(STUBS, 0x10000)
        self.cpu.mem_map(SHARED_DATA, 0x1000)
        self.cpu.mmio_map(BAR, 0x1000, self.on_mmio_read, None,
                          self.on_mmio_write, None)
        self.stubs = {}
        self.return_stub = self.stub(None)
        self.stall_stub = self.stub(None)
        self.class_service = self.stub(self.on_mouse)
        self.cpu.hook_add(UC_HOOK_CODE, self.on_stub, begin=STUBS, end=STUBS + 0xFFFF)
        self.entry = self.load(image)
        self.driver = self.make_driver_object()
        self.device = None
        self.pdo = self.make_pdo()

    # --- memory ------------------------------------------------------------

    def alloc(self, size=0x4000):
        """Zeroed nonpaged pool."""
        address = next(self.pool)
        self.cpu.mem_write(address, bytes(max(size, 0x4000)))
        return address

    def get(self, address, fmt="Q"):
        """Read one little-endian value."""
        return struct.unpack("<" + fmt, self.cpu.mem_read(
            address, struct.calcsize("<" + fmt)))[0]

    def put(self, address, value, fmt="Q"):
        """Write one little-endian value."""
        self.cpu.mem_write(address, struct.pack("<" + fmt, value))

    def text(self, address, wide=False):
        """A zero-terminated string."""
        step, out = (2 if wide else 1), bytearray()
        while (piece := self.cpu.mem_read(address, step)) != bytes(step):
            out += piece
            address += step
        return out.decode("utf-16-le" if wide else "latin-1")

    def load(self, path):
        """Map the image, relocate nothing (it is at its base), bind imports."""
        # pefile makes up its members as it parses
        # pylint: disable=no-member
        image = pefile.PE(path)
        self.cpu.mem_map(IMAGE, 0x100000)
        self.cpu.mem_write(IMAGE, image.get_memory_mapped_image())
        for entry in itertools.chain(*(x.imports for x in image.DIRECTORY_ENTRY_IMPORT)):
            name = entry.name.decode()
            if name == "KeStallExecutionProcessor":
                self.put(entry.address, self.stall_stub)
            else:
                self.put(entry.address, self.stub(getattr(self, "k_" + name)))
        for text in image.sections[:1]:
            for match in CR8_ACCESS.finditer(text.get_data()):
                address = IMAGE + text.VirtualAddress + match.start()
                self.cpu.hook_add(UC_HOOK_CODE, self.on_cr8, match.groups(),
                                  address, address)
        return IMAGE + image.OPTIONAL_HEADER.AddressOfEntryPoint

    def on_cr8(self, cpu, address, _size, access):
        """The emulator has no task priority register: this is it."""
        register = LOW_REGISTERS[access[1][0] & 7]
        if access[0] == b"\x20":
            cpu.reg_write(register, self.irql)
        else:
            self.irql = cpu.reg_read(register)
        cpu.reg_write(UC_X86_REG_RIP, address + 4)

    def stub(self, handler):
        """An address that, when called, runs Python."""
        address = STUBS + 16 * len(self.stubs)
        self.stubs[address] = handler
        return address

    # --- time --------------------------------------------------------------

    def advance(self, microseconds):
        """Move the clock, and the copy the driver reads by itself."""
        self.now_us += microseconds
        self.put(SHARED_DATA + 8, self.interrupt_time() * 10)

    def interrupt_time(self):
        """The time as of the last clock tick, which is all that timers know."""
        return self.now_us - self.now_us % self.tick_us

    def expiry(self, delay_us):
        """The clock tick at which a relative timeout expires."""
        return -(-(self.interrupt_time() + delay_us) // self.tick_us) * self.tick_us

    def due_dpc(self):
        """The DPC of a timer that has expired, if one may run now."""
        if self.irql < DISPATCH and self.timers and self.timers[0][0] <= self.now_us:
            return self.dpcs[heapq.heappop(self.timers)[1]]
        return None

    # --- running guest code ------------------------------------------------

    def on_mmio_read(self, _cpu, offset, _size, _data):
        """The driver reads a register."""
        if not self.mapped:
            raise BlueScreen("register read after MmUnmapIoSpace")
        self.advance(1)
        return self.hardware.mmio_read(offset)

    def on_mmio_write(self, _cpu, offset, _size, value, _data):
        """The driver writes a register."""
        if not self.mapped:
            raise BlueScreen("register write after MmUnmapIoSpace")
        self.advance(1)
        self.hardware.mmio_write(offset, value)

    def on_stub(self, cpu, _address, _size, _data):
        """An import was called: leave the emulator, step() takes over."""
        cpu.emu_stop()

    def run_guest(self):
        """Emulate until the next import, and return its address."""
        self.cpu.emu_start(self.cpu.reg_read(UC_X86_REG_RIP), 0)
        return self.cpu.reg_read(UC_X86_REG_RIP)

    def spin(self):
        """KeStallExecutionProcessor without leaving the thread: the driver calls
        it once per microsecond, so this is where the bench spends its life.
        While a byte is on the wire, jump to the moment it arrives.
        """
        wanted = self.cpu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF
        self.advance(max(wanted, self.hardware.next_event() - self.now_us))
        stack = self.cpu.reg_read(UC_X86_REG_RSP)
        self.cpu.reg_write(UC_X86_REG_RIP, self.get(stack))
        self.cpu.reg_write(UC_X86_REG_RSP, stack + 8)

    def enter(self, function, arguments):
        """Set the CPU up to call a guest function."""
        stack = self.cpu.reg_read(UC_X86_REG_RSP)
        stack = (stack & ~0xF) - 0x60
        for index, value in enumerate(arguments[4:]):
            self.put(stack + 0x20 + 8 * index, value)
        self.put(stack - 8, self.return_stub)
        self.cpu.reg_write(UC_X86_REG_RSP, stack - 8)
        for register, value in zip((UC_X86_REG_RCX, UC_X86_REG_RDX,
                                    UC_X86_REG_R8, UC_X86_REG_R9), arguments):
            self.cpu.reg_write(register, value)
        self.cpu.reg_write(UC_X86_REG_RIP, function)

    def spawn(self, name, handler):
        """A new thread that starts inside a Python generator."""
        context = Context(name, next(self.stacks) + STACK_SIZE - 0x100)
        context.handlers.append((handler, None))
        self.contexts.append(context)
        return context

    def step(self, context):
        """Run a context until it waits or ends."""
        previous, self.current = self.current, context
        if context.saved is None:
            self.cpu.reg_write(UC_X86_REG_RSP, context.stack)
        else:
            self.cpu.context_restore(context.saved)
        value, context.wait = context.result, None
        while self.resume(context, value):
            address = self.run_guest()
            while address == self.stall_stub:
                self.spin()
                while (dpc := self.due_dpc()) is not None:
                    self.run_dpc(dpc)
                address = self.run_guest()
            if address == self.return_stub:
                value = self.cpu.reg_read(UC_X86_REG_RAX)
                continue
            self.dispatch(context, address)
            value = None
        context.saved = self.cpu.context_save()
        self.current = previous

    def dispatch(self, context, address):
        """Start the Python side of an import."""
        handler = self.stubs[address]
        stack = self.cpu.reg_read(UC_X86_REG_RSP)
        arguments = [self.cpu.reg_read(register) for register in (
            UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)]
        arguments += [self.get(stack + 0x28 + 8 * index) for index in range(8)]
        result = handler(*arguments)
        if not isinstance(result, GeneratorType):
            result = self.immediate(result)
        # Whatever was called has to come back to where it was called from, so
        # the caller's registers are kept with the handler.
        context.handlers.append((result, self.cpu.context_save()))

    @staticmethod
    def immediate(value):
        """A handler that needs nothing from the guest."""
        return value
        yield                           # pylint: disable=unreachable

    def resume(self, context, value):
        """Feed the innermost handler. True means there is guest code to run."""
        while context.handlers:
            handler, caller = context.handlers[-1]
            try:
                request = handler.send(value)
            except StopIteration as stop:
                context.handlers.pop()
                value = stop.value
                if caller is None:
                    continue
                self.cpu.context_restore(caller)
                stack = self.cpu.reg_read(UC_X86_REG_RSP)
                self.cpu.reg_write(UC_X86_REG_RIP, self.get(stack))
                self.cpu.reg_write(UC_X86_REG_RSP, stack + 8)
                self.cpu.reg_write(UC_X86_REG_RAX,
                                   (value or 0) & 0xFFFFFFFFFFFFFFFF)
                return True
            if isinstance(request, Call):
                self.enter(request.function, request.arguments)
                return True
            if self.irql >= DISPATCH:
                raise BlueScreen(f"{context.name} waits at DISPATCH_LEVEL")
            context.wait = request.ready
            context.deadline = (None if request.timeout_us is None
                                else self.expiry(request.timeout_us))
            return False
        context.finished = True
        context.result = value
        return False

    def runnable(self, context):
        """Has what this context was waiting for happened?"""
        if context.finished:
            return False
        if context.wait is None:
            context.result = None
            return True
        if context.wait():
            context.result = True
            return True
        if context.deadline is not None and context.deadline <= self.now_us:
            context.result = False
            return True
        return False

    def run_dpc(self, dpc):
        """A DPC gets its own stack and DISPATCH_LEVEL, and cannot wait."""
        address, routine, argument = dpc
        keep = self.cpu.context_save(), self.irql
        context = Context("dpc", self.dpc_stack)
        self.irql = DISPATCH
        context.handlers.append((self.one_call(routine, address, argument, 0, 0), None))
        self.step(context)
        self.cpu.context_restore(keep[0])
        self.irql = keep[1]

    @staticmethod
    def one_call(function, *arguments):
        """The simplest thread: call a guest function."""
        return (yield Call(function, arguments))

    def run(self, until=None, limit_ms=60_000):
        """Run the machine until a condition holds or virtual time runs out."""
        end = self.now_us + limit_ms * 1000
        while until is None or not until():
            if (dpc := self.due_dpc()) is not None:
                self.run_dpc(dpc)
                continue
            ready = next((c for c in self.contexts if self.runnable(c)), None)
            if ready is not None:
                self.step(ready)
                continue
            future = [c.deadline for c in self.contexts
                      if not c.finished and c.deadline is not None]
            future += [timer[0] for timer in self.timers[:1]] + [end]
            if self.now_us >= end:
                break
            self.advance(max(0, min(*future, end) - self.now_us))
        return until is None or bool(until())

    def call(self, name, handler):
        """Run a generator as a thread, to the end, and return its result."""
        context = self.spawn(name, handler)
        if not self.run(lambda: context.finished):
            raise BlueScreen(f"{name} never finished")
        return context.result

    # --- objects -----------------------------------------------------------

    def make_driver_object(self):
        """DRIVER_OBJECT with its extension."""
        driver = self.alloc()
        self.put(driver + 0x30, driver + 0x200)
        return driver

    def make_pdo(self):
        """The device object of pci.sys, bottom of the stack."""
        pdo = self.alloc()
        self.put(pdo + 0x4C, 1, "B")
        return pdo

    def major(self, function):
        """An entry of the driver's dispatch table."""
        return self.get(self.driver + 0x70 + 8 * function)

    # --- requests ----------------------------------------------------------

    def new_irp(self, major, minor=0, parameters=(), buffer=0):
        """A request, with the top stack location filled in for the driver."""
        irp = self.alloc()
        count = 4
        self.put(irp + 0x42, count, "B")
        self.put(irp + 0x43, count, "B")
        self.put(irp + 0x18, buffer)
        self.put(irp + 0x30, 0xC00000BB, "I")
        self.put(irp + 0xB8, irp + 0x100 + 0x48 * (count - 1))
        stack = self.get(irp + 0xB8)
        self.put(stack, major, "B")
        self.put(stack + 1, minor, "B")
        self.put(stack + 0x28, self.device or 0)
        for offset, value in parameters:
            self.put(stack + offset, value)
        self.irps[irp] = False
        return irp

    def send(self, irp):
        """Send a request to the driver and wait for it. Returns its status."""
        major = self.get(self.get(irp + 0xB8), "B")
        status = yield Call(self.major(major), (self.device, irp))
        if status & 0xFFFFFFFF == PENDING:
            yield Wait(lambda: self.irps[irp])
        if not self.irps[irp]:
            raise BlueScreen("request neither pending nor completed")
        return self.get(irp + 0x30, "I")

    def complete(self, irp):
        """IoCompleteRequest: back up the stack, through completion routines."""
        if self.irps[irp]:
            raise BlueScreen("request completed twice")
        location = self.get(irp + 0x43, "B")
        while location <= self.get(irp + 0x42, "B"):
            stack = self.get(irp + 0xB8)
            routine = self.get(stack + 0x38)
            control = self.get(stack + 3, "B")
            self.put(irp + 0x41, control & 1, "B")
            location += 1
            self.put(irp + 0x43, location, "B")
            self.put(irp + 0xB8, stack + 0x48)
            if routine and control & 0x40:
                self.put(stack + 0x38, 0)
                device = self.get(stack + 0x48 + 0x28)
                status = yield Call(routine, (device, irp, self.get(stack + 0x40)))
                if status & 0xFFFFFFFF == 0xC0000016:
                    return
        self.irps[irp] = True

    def k_IofCompleteRequest(self, irp, *_):
        """The driver finishes a request."""
        yield from self.complete(irp)

    def k_IofCallDriver(self, device, irp, *_):
        """The driver sends a request down: pci.sys and acpi.sys answer."""
        if device != self.pdo:
            raise BlueScreen("request sent to a device that is not below")
        self.put(irp + 0x43, self.get(irp + 0x43, "B") - 1, "B")
        stack = self.get(irp + 0xB8) - 0x48
        self.put(irp + 0xB8, stack)
        self.put(stack + 0x28, device)
        if self.get(stack, "B") in (MJ_PNP, MJ_POWER):
            self.put(irp + 0x30, SUCCESS, "I")
        if (self.get(stack, "B") == MJ_POWER and self.get(stack + 0x10, "I") == 1
                and self.get(stack + 1, "B") == MN_SET_POWER):
            if self.get(stack + 0x18, "I") == D0:
                self.hardware.power_on()
            else:
                self.hardware.power_off()
        yield from self.complete(irp)
        return self.get(irp + 0x30, "I")

    k_PoCallDriver = k_IofCallDriver

    def k_IoForwardIrpSynchronously(self, device, irp, *_):
        """Copy the stack location, send down, come back with it intact."""
        stack = self.get(irp + 0xB8)
        self.cpu.mem_write(stack - 0x48, bytes(self.cpu.mem_read(stack, 0x38)) + bytes(16))
        self.put(irp + 0x30, SUCCESS, "I")
        if self.get(stack, "B") == MJ_PNP and self.get(stack + 1, "B") == MN_START:
            self.hardware.power_on()
        return device == self.pdo

    def k_PoStartNextPowerIrp(self, *_):
        """Nothing to do since Vista."""

    def k_PoSetPowerState(self, *_):
        """Only informs the power manager."""

    # --- devices -----------------------------------------------------------

    def k_IoCreateDevice(self, driver, size, _name, _type, _flags, _exclusive, out, *_):
        """A device object and its extension."""
        self.device = self.alloc()
        extension = self.alloc(size & 0xFFFFFFFF)
        self.put(self.device + 0x08, driver)
        self.put(self.device + 0x40, extension)
        self.put(self.device + 0x30, 0x80, "I")
        self.put(out, self.device)
        return SUCCESS

    def k_IoAttachDeviceToDeviceStack(self, device, target, *_):
        """The stack is always ours on top of pci.sys."""
        self.put(target + 0x18, device)
        self.put(device + 0x4C, 2, "B")
        return target

    def k_IoDetachDevice(self, target, *_):
        """Off the stack."""
        self.put(target + 0x18, 0)

    def k_IoDeleteDevice(self, *_):
        """The device is gone: nothing of it may still be running."""
        if self.timers or not all(t.finished for t in self.threads.values()):
            raise BlueScreen("device deleted with a timer or a thread alive")
        self.device = None

    def k_IoInitializeRemoveLockEx(self, lock, *_):
        """A count of requests in flight."""
        self.locks[lock] = 0

    def k_IoAcquireRemoveLockEx(self, lock, *_):
        """One more."""
        self.locks[lock] += 1
        return SUCCESS

    def k_IoReleaseRemoveLockEx(self, lock, *_):
        """One less."""
        self.locks[lock] -= 1
        if self.locks[lock] < 0:
            raise BlueScreen("remove lock released twice")

    def k_IoReleaseRemoveLockAndWaitEx(self, lock, *_):
        """Drain it."""
        self.locks[lock] -= 1
        yield Wait(lambda: self.locks[lock] == 0)

    def k_MmMapIoSpace(self, physical, _length, *_):
        """There is only one BAR to map."""
        if physical != 0xEF336000:
            raise BlueScreen("mapping something that is not BAR0")
        self.mapped = True
        return BAR

    def k_MmUnmapIoSpace(self, *_):
        """From here on, touching it is a crash."""
        self.mapped = False

    # --- synchronisation ---------------------------------------------------

    def k_KeInitializeEvent(self, event, *_):
        """Synchronization events only."""
        self.signalled[event] = False

    def k_KeSetEvent(self, event, *_):
        """Wake whoever waits."""
        self.signalled[event] = True

    def k_KeInitializeMutex(self, mutex, *_):
        """Free."""
        self.mutexes[mutex] = None

    def k_KeReleaseMutex(self, mutex, *_):
        """Only its owner may."""
        if self.mutexes[mutex] is not self.current:
            raise BlueScreen("mutex released by a stranger")
        self.mutexes[mutex] = None

    def k_KeWaitForSingleObject(self, target, _reason, _mode, _alertable, timeout, *_):
        """Threads, mutexes and events."""
        owner = self.current
        if target in self.threads:
            yield Wait(lambda: self.threads[target].finished)
            return SUCCESS
        if target in self.mutexes:
            yield Wait(lambda: self.mutexes[target] is None)
            self.mutexes[target] = owner
            return SUCCESS
        limit = None if not timeout else -self.get(timeout, "q") // 10
        if (yield Wait(lambda: self.signalled[target], limit)):
            self.signalled[target] = False
            return SUCCESS
        return 0x102

    def k_KeDelayExecutionThread(self, _mode, _alertable, interval, *_):
        """Sleep."""
        yield Wait(lambda: False, -self.get(interval, "q") // 10)
        return SUCCESS

    def k_KeInitializeTimer(self, *_):
        """Timers live in self.timers."""

    def k_KeInitializeDpc(self, dpc, routine, argument, *_):
        """Remember what to call."""
        self.dpcs[dpc] = (dpc, routine, argument)

    def k_KeSetTimer(self, timer, due, dpc, *_):
        """Relative times only, as the driver uses them."""
        self.k_KeCancelTimer(timer)
        delay = -struct.unpack("<q", struct.pack("<Q", due))[0] // 10
        heapq.heappush(self.timers, (self.expiry(delay), dpc, timer))

    def k_ExSetTimerResolution(self, desired, enable, *_):
        """Every request has to be given back."""
        if self.irql != PASSIVE:
            raise BlueScreen("ExSetTimerResolution above PASSIVE_LEVEL")
        self.tick_us = desired // 10 if enable & 0xFF else CLOCK_TICK_US

    def k_KeCancelTimer(self, timer, *_):
        """Out of the queue."""
        self.timers = [item for item in self.timers if item[2] != timer]
        heapq.heapify(self.timers)

    def k_KeFlushQueuedDpcs(self, *_):
        """One emulated CPU: a DPC is never half way when a thread runs."""
        if self.irql != PASSIVE:
            raise BlueScreen("KeFlushQueuedDpcs above PASSIVE_LEVEL")

    # --- threads and the rest ----------------------------------------------

    def k_PsCreateSystemThread(self, handle, _access, _attributes, _process, _client,
                               routine, argument, *_):
        """The driver's worker."""
        thread = self.alloc()
        self.threads[thread] = self.spawn("worker", self.one_call(routine, argument))
        self.put(handle, thread)
        return SUCCESS

    def k_PsTerminateSystemThread(self, *_):
        """The end of the current thread: it is never scheduled again."""
        self.current.finished = True
        yield Wait(lambda: False)

    def k_ObReferenceObjectByHandle(self, handle, _access, _type, _mode, out, *_):
        """Handles are the objects themselves."""
        self.put(out, handle)
        return SUCCESS

    def k_ObfDereferenceObject(self, *_):
        """No reference counting here."""

    def k_ZwClose(self, *_):
        """No handle table here."""
        return SUCCESS

    def k_RtlQueryRegistryValues(self, _where, _path, table, *_):
        """One DWORD at a time, from self.registry."""
        if self.irql != PASSIVE:
            raise BlueScreen("registry read above PASSIVE_LEVEL")
        name = self.text(self.get(table + 0x10), wide=True)
        if name in self.registry:
            self.put(self.get(table + 0x18), self.registry[name], "I")
        return SUCCESS

    def k_memset(self, target, value, size, *_):
        """From ntoskrnl."""
        self.cpu.mem_write(target, bytes([value & 0xFF]) * size)
        return target

    def k_memcpy(self, target, source, size, *_):
        """From ntoskrnl."""
        self.cpu.mem_write(target, bytes(self.cpu.mem_read(source, size)))
        return target

    def k_DbgPrint(self, fmt, *arguments):
        """printf, as far as the driver takes it."""
        values, out, text = iter(arguments), "", self.text(fmt)
        while "%" in text:
            before, text = text.split("%", 1)
            if text.startswith("%"):
                out, text = out + before + "%", text[1:]
                continue
            flags = ""
            while text[0] in "0123456789":
                flags, text = flags + text[0], text[1:]
            for kind in ("I64x", "lx", "lu", "ld", "ws", "x", "u", "s"):
                if text.startswith(kind):
                    break
            else:
                raise NotImplementedError(f"format %{text[:4]}")
            text = text[len(kind):]
            value = next(values)
            if kind in ("ws", "s"):
                value = self.text(value, wide=kind == "ws")
            elif kind == "ld":
                value = struct.unpack("<i", struct.pack("<I", value & 0xFFFFFFFF))[0]
            elif kind != "I64x":
                value &= 0xFFFFFFFF
            out += before + format(value, flags + ("x" if kind.endswith("x") else ""))
        self.log.append((self.now_us, (out + text).rstrip()))
        return SUCCESS

    # --- mouclass ----------------------------------------------------------

    def on_mouse(self, device, start, end, consumed, *_):
        """MouseClassServiceCallback."""
        if self.irql != DISPATCH:
            raise BlueScreen("class service called below DISPATCH_LEVEL")
        if device != 0x11111000:
            raise BlueScreen("class service called with somebody else's device")
        while start < end:
            raw = bytes(self.cpu.mem_read(start, 24))
            buttons, wheel = struct.unpack_from("<Hh", raw, 4)
            dx, dy = struct.unpack_from("<ii", raw, 12)
            self.mouse.append((self.now_us, dx, dy, buttons, wheel))
            start += 24
        self.put(consumed, 1, "I")
