# Routes considered

Before this driver worked there were several ways to try. What ruled each of them out:

| Route | Why not |
|---|---|
| The ASUS filter on Windows 7 | it loads, but the HID device it filters does not exist |
| ELAN SMBus driver on `8086:9D23` | it runs, and there is nothing on that bus: this pad is I²C only |
| Intel Serial IO 30.61, the last one for Windows 7 | it has a private replacement for SpbCx that no standard client can talk to |
| `hidi2c.sys`, `spbcx.sys` and `reshub.sys` of 8.1 with Intel 30.100 | 30.100 binds to KMDF 1.15, which needs Windows 10; Windows 7 stops at 1.11. Also needs somebody to create `\Device\RESOURCE_HUB` and to invent the connection resources |
| Porting an open-source `hidi2c` | same SPB contract below it |
| **One driver that owns the controller** | the one that was built |
