# 07 — Suspend and resume

Up to v66 the pad was dead after a sleep until the next full shutdown. This is what was
going on, and it took two people to see it: the logs of the driver said *the block has no
power*, and the reverse engineering of the ASUS filter
([research/asus-ptp-filter.md](research/asus-ptp-filter.md#power)) said *nobody
asks for it*.

## The chain

1. On the way to S3 the I²C controller goes to D3 and loses everything.
2. On resume, the **power policy owner** of a device has to ask for D0 with
   `PoRequestPowerIrp`. That request goes down the stack: `acpi.sys` runs `_PS0`, which
   clears the D3 bits of the function, and `pci.sys` restores its config space.
3. A device without a function driver has no power policy owner. Nobody asks, the block
   stays in D3 and every register reads zero.

No amount of poking PMCSR from outside replaces step 2.

## Why v60–v66 did not fix it

The idea of `elanown.sys` was right — give the block an owner — and three things, each
one enough by itself, kept it from working:

| Problem | Where |
|---|---|
| It never installed. `AddService=elanown,%SPSVCINST_ASSOCSERVICE%,...` with no such name in `[Strings]`: the flag that says "this is the function driver" was lost, and SetupAPI answered *missing a necessary entry*. `elan1200.inf` had the same line, which is why the PnP route never worked either and the driver ended up as a loose service. | `elanown.inf`, `elan1200.inf` |
| Its signature was not valid: wrong digest input, wrong signed bytes, wrong `SpcPeImageData`. | `tools/authenticode_sign.py` |
| It never asked for D0. It passed every power request through, and with nobody above it, no device power request was ever made. | `elanown.c` |

And `elan1200.sys` gave up after fifteen attempts.

## What happens now

The driver is of class Mouse, so `mouclass.sys` sits on top of it, and
[Mouclass is the power policy owner for a mouse](https://learn.microsoft.com/en-us/previous-versions/ff542212(v=vs.85)).
The driver only has to follow:

| Request | `elan1200.sys` |
|---|---|
| D3, going down | stop the worker and the polling, release any pressed button, `SET_POWER(SLEEP)`, pass it on |
| D0, coming back up (completion) | wake the worker |
| the worker | LPSS block out of reset, I²C master, `SET_POWER(ON)`, descriptor, touchpad mode, read the mode back, poll |

Taking the LPSS wrapper out of reset (`0x204 = 7`) matters as much as the D0: after a
D3 → D0 trip the DesignWare registers read zero until somebody does it.

## What the callback of the original really is

The first report took it for its suspend code. Two corrections, both checked in the disassembly of `AsusPTPFilter_x64.sys`:

* **`\Callback\PowerState` is the lid, not S3.** The callback at `0x14000f768` compares
  its first argument with 4. That argument is a `PO_CB_*` constant, not a
  `SYSTEM_POWER_STATE`, and 4 is `PO_CB_LID_SWITCH_STATE`; an imminent sleep would be 3,
  `PO_CB_SYSTEM_STATE_LOCK`. Events 14 and 15 are "lid closed" and "lid open". The
  original filter relies on the stack below it for S3, exactly like this driver does.
* **The wait after event 15 is 50 µs, not 50 ms.** `ecx = 0x32` goes to
  `KeStallExecutionProcessor`.

So there is no callback to copy, and shortening the wake-up to 50 ms because the original
does it has no basis.

## Checking it

With the diagnostic build and DebugView, a resume must show:

```
ELAN1200: the pad is asleep, letting the block go
ELAN1200: back in D0
ELAN1200: controller up after 0 ms
...
ELAN1200: v76: touchpad running after 1 attempt(s)
```

No `back in D0`: Windows did not ask for it, look at the stack in Device Manager. `the
block has no power` after it: `_PS0` did not do its job. `controller up` and then
failures: the pad.
