# Building

On Linux, with Python 3 and nothing else to download by hand:

```bash
pip install -r i2c-driver/requirements.txt
./i2c-driver/driver/build.sh                 # driver/build/elan1200.sys, with log
./scripts/package.sh                         # build/elan1200.zip: built, tested, signed
```

The compiler, the linker, the driver headers and the export lists of `ntoskrnl.exe` and
`hal.dll` all come inside [zig](https://ziglang.org) (clang, lld and mingw-w64). Up to v66
the WDK 7.1 ISO was needed; it is not any more, and that is what lets GitHub compile each
release.

## Tests

```bash
python -m unittest discover -s i2c-driver/tests -v
```

They run the compiled `.sys`, not a copy of the source: `tests/winkernel.py` loads it into
the Unicorn CPU emulator and plays the part of the Windows 7 kernel, and
`tests/hardware.py` plays the controller and the pad. Time is virtual, so an S3 cycle or
three minutes of retries take a moment. What they cannot tell is whether the real hardware
behaves as modelled.

## What the image needs

Things Windows checks before running a single instruction, all of them learned the hard
way:

| | If it is missing |
|---|---|
| `/DLL` in the link line (`IMAGE_FILE_DLL`) | error 193 |
| a correct `CheckSum`, recomputed after signing | error 193 |
| test signing on, or F8 on each boot | code 52 / error 577 |
| `AddService` with flag `0x00000002` in the INF | "missing a necessary entry", code 28 |

`tools/pe_checksum.py --check` and `tests/test_inf.py` cover the ones that can be checked
from here.

## Signing

`package.sh` makes a key, signs both builds and deletes it; the certificate travels in the
zip. `tools/authenticode_sign.py` does the signing because `signtool` is not available on
Linux. If `osslsigncode` is installed, the result is verified with it.
