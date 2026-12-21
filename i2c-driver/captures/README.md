# Captures

| File | How it was taken |
|---|---|
| `touchpad-rdesc.hex` | `cat /sys/kernel/debug/hid/0018:04F3:3045.0001/rdesc` — 356 bytes |
| `touchpad-move.hidraw.txt` | `sudo timeout 8 cat /dev/hidraw0 \| xxd` while moving one finger |

Decode:

```bash
python3 tools/parse_report_descriptor.py captures/touchpad-rdesc.hex --offsets
python3 tools/decode_hidraw.py captures/touchpad-move.hidraw.txt
```

Findings: [../docs/03-report-descriptor.md](../docs/03-report-descriptor.md)
