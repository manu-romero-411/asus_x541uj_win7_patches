# 05 — DesignWare I²C controller

The Sunrise Point-LP I²C controllers embed a Synopsys **DesignWare** I²C master. This is
the same IP used on Haswell/Broadwell onwards, and the Linux driver
(`drivers/i2c/busses/i2c-designware-*`) is the reference implementation.

## Register map (BAR0 + offset)

| Offset | Register | Notes |
|---|---|---|
| 0x00 | `IC_CON` | control |
| 0x04 | `IC_TAR` | target address |
| 0x08 | `IC_SAR` | slave address (unused) |
| 0x10 | `IC_DATA_CMD` | FIFO, read/write data |
| 0x14 | `IC_SS_SCL_HCNT` | standard mode high count |
| 0x18 | `IC_SS_SCL_LCNT` | standard mode low count |
| 0x1C | `IC_FS_SCL_HCNT` | **fast mode high count** |
| 0x20 | `IC_FS_SCL_LCNT` | **fast mode low count** |
| 0x2C | `IC_INTR_STAT` | masked interrupt status |
| 0x30 | `IC_INTR_MASK` | interrupt mask |
| 0x34 | `IC_RAW_INTR_STAT` | raw status |
| 0x38 | `IC_RX_TL` | RX FIFO threshold |
| 0x3C | `IC_TX_TL` | TX FIFO threshold |
| 0x40 | `IC_CLR_INTR` | clear all interrupts |
| 0x54 | `IC_CLR_TX_ABRT` | clear abort |
| 0x6C | `IC_ENABLE` | enable / abort |
| 0x70 | `IC_STATUS` | FIFO and activity status |
| 0x74 | `IC_TXFLR` | TX FIFO level |
| 0x78 | `IC_RXFLR` | RX FIFO level |
| 0x7C | `IC_SDA_HOLD` | SDA hold time |
| 0x80 | `IC_TX_ABRT_SOURCE` | abort reason |
| 0x9C | `IC_ENABLE_STATUS` | enable readback |
| 0xA0 | `IC_FS_SPKLEN` | spike suppression (databook; not in the Linux header) |
| 0xF4 | `IC_COMP_PARAM_1` | FIFO depths, feature bits |
| 0xF8 | `IC_COMP_VERSION` | IP version |
| 0xFC | `IC_COMP_TYPE` | **must read `0x44570140`** |

There is also an LPSS-specific private block at **BAR0 + 0x200**
(`LPSS_PRIV_OFFSET`, size 0x100): reset register at 0x204, activity/idle LTR at 0x210,
capabilities at 0x2FC. A first driver can ignore it, but if the controller looks dead it
is worth clearing the function reset there (bit 1 of `LPSS_PRIV_RESETS`).

## Initialisation for 400 kHz

Clock: 120 MHz (from `spt_i2c_info.clk_rate`). Standard DesignWare formulas:

```
high_count = (bus_clock_hz * tHIGH_s)      ~= 120e6 * 600e-9  = 72  = 0x48
low_count  = (bus_clock_hz * tLOW_s)       ~= 120e6 * 1.3e-6  = 156 = 0x9C
sda_hold   = (bus_clock_hz * hold_s)       ~= 120e6 * 230e-9  = 28  = 0x1C
```

Suggested sequence:

```c
WR(IC_ENABLE, 0);                       // disable while programming
WR(IC_CON,    0x00000065);              // master | speed=fast | restart_en | slave_disable
WR(IC_TAR,    0x15);                    // ELAN1200 address
WR(IC_FS_SCL_HCNT, 0x48);
WR(IC_FS_SCL_LCNT, 0x9C);
WR(IC_SDA_HOLD,    0x1C);
WR(IC_RX_TL, 0);  WR(IC_TX_TL, 0);
WR(IC_INTR_MASK, 0);                    // polled transfers, no interrupts
RD(IC_CLR_INTR);
WR(IC_ENABLE, 1);
```

`IC_CON` bits: `MASTER` = bit0, `SPEED_FAST` = `2 << 1`, `RESTART_EN` = bit5,
`SLAVE_DISABLE` = bit6. That gives `0x65` — the same value Linux ends up with for a
polled 400 kHz master on this IP.

**These numbers are computed, not observed**: `/dev/mem` is blocked on the test machine
(`CONFIG_STRICT_DEVMEM`), so the live values could not be dumped. Verify inside the
driver: read `IC_COMP_TYPE` (0xFC), it must be `0x44570140`; then read back
`IC_FS_SCL_HCNT/LCNT` after writing them.

## Transfer algorithm (polled)

`IC_DATA_CMD` (0x10) bits: `DAT` [7:0], `CMD` bit8 (1 = read), `STOP` bit9,
`RESTART` bit10.

Write:

```
for each byte:
    wait until IC_STATUS.TFNF (bit1) set
    IC_DATA_CMD = byte | (last ? STOP : 0)
wait until IC_STATUS.MST_ACTIVITY (bit5) clear
check IC_TX_ABRT_SOURCE; clear with a read of IC_CLR_TX_ABRT
```

Read (HID-over-I²C "write register then read"):

```
IC_DATA_CMD = reg_lo
IC_DATA_CMD = reg_hi
for i in 0..n-1:
    IC_DATA_CMD = CMD | (first ? RESTART : 0) | (last ? STOP : 0)
    wait until IC_STATUS.RFNE (bit3) set
    data[i] = IC_DATA_CMD & 0xFF
```

Error handling: if `IC_TX_ABRT_SOURCE` is non-zero, read `IC_CLR_TX_ABRT`, and retry the
whole transfer once. A NAK on the address usually means the pad is asleep — send
`SET_POWER(ON)`, wait 10 ms, retry.

`RESTART` goes out *before* the byte that carries it. An earlier version of this page had
it on the address bytes, and so had the driver: the pad received half an address and
answered with an input report. Since v67 the driver writes the address, stops, and reads,
which is what every good answer in the logs came from.

## Notes for Windows 7

* Everything above is plain MMIO + polling: no DMA, no interrupts on the controller, no
  `SpbCx`. About 200 lines of C.
* The LPSS private block has to be taken out of reset first, `0x204 = 0` and then `7`, on
  every trip to D0. A cold boot of this laptop leaves it in reset too (log of 22/12:
  `resets 0x00000000 -> 0x00000007`), and until then `IC_COMP_TYPE` reads zero.
