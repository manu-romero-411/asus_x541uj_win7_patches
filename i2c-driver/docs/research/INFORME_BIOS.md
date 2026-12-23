# INFORME BIOS X541UJ-AS.310 — análisis ACPI y mapa de parche Win7

Fecha: 22/12/2026. Fuente: `X541UJ-AS.310` (6.293.504 B, AMI Aptio, 2019-04-18).
Herramientas: `sacar_acpi.py` (extractor FFS/LZMA propio) + `iasl` 20260930 (ACPICA, enviado por el usuario).
Salidas: `tablas/` = DSDT (174.735 B) + 45 SSDTs, todos decodificados a `.dsl`.
**El DSDT del BIOS = el DSDT en runtime** (offsets de acpi.txt coinciden byte a byte, p.ej. _STA TPL0 @0x2AA20).

## 1. Mapa de dispositivos touchpad (todos en \_SB.PCI0.I2C1 salvo TPD0)

| Device | Bus | _HID | _CID | Gate _STA | Notas |
|---|---|---|---|---|---|
| **ETPD** | I2C1 (9D61) | `ETPH[TPHI]` si `TPDI&4` → **ELAN1200**/1201/1203/1300/1301…; si `TPDI&0x10` → FTE1200; si no → ELAN1010 | PNP0C50 | **`TPIF==1 && !(DSYN&1)`** | _DSM HID-over-I2C (desc addr=1); _CRS estático: I2cSerialBus + ExtendedInterrupt **IRQ 0x6D**; **= el pad ELAN1200 que ve Linux** |
| TPL0 | I2C1 | `HIDS[TPLI]` = FTSC1000 / 04F35501 / ATML1000 | PNP0C50 | **`TPLP≠0`** | _CRS con SlaveAddress = `SADR[TPLI]` |
| TPL1 | I2C1 | `HIDS2[TPLI]` (ATML3432…) | PNP0C50 | `SDS1≠0` | _INI rutea GPIO **solo si OSYS>0x07DC** |
| TPD0 | I2C0 (9D60) | SDS0: 1→SYNA2393, 2→06CB2846, 5→CUST0001 | PNP0C50 | `SDS0∈{1,2,5}` | _INI rutea GPIO **solo si OSYS>0x07DC** |

Controladores I2C: `Device(I2Cn)` **dual-mode por `SMDn`**: `==2` → PCI (`_ADR 0x0015000X`, lo que Win7/Linux usan); `!=2` → ACPI `INT3443` con `_STA=LSTA(SMDn)` que **devuelve 0 si OSYS<0x07DC**. `SMD1` lo fija el firmware (sin escrituras AML).

## 2. Por qué Win7 no ve el pad (confirmado)

- `TPIF/TPDI/TPLP/TPLI/TPHI/DSYN` = campos GNVS (memoria 0xFFFF0000):
  TPIF=0x00FF, TPDI=0x0100, TPLP=0x0101, TPLI=0x0102, TPHI=0x0108, DSYN=0x008A (alias `LTRJ`).
  **El AML nunca los escribe** (0 stores en DSDT+SSDTs) → los escribe firmware/EC en el POST.
- **`\_SB.PCI0._INI` fija OSYS por _OSI**: Win7 → 0x07D9 ("Windows 2009"); Linux → 0x07DF ("Windows 2015").
- Los `_STA/_INI/_CRS` del subárbol touchpad y `LSTA()` usan el gate **`OSYS < 0x07DC → oculto`**:
  Win7 cae fuera; Linux no. Además los `_INI` solo enrutan el GPIO/IRQ con OSYS>0x07DC.
- El diag Win7 lo confirma: 158 dispositivos PnP, cero ELAN/PNP0C50/desconocidos; 9D61 existe (PCI) sin hijos.
- Pregunta abierta: si el EC varía TPIF/DSYN por OS (RWEverything lo dirá). **No importa para el parche** (P1/P2 hacen el _STA incondicional).

## 3. MAPA DE PARCHE (aplicado en `tablas/dsdt_parcheado.aml`)

Misma longitud (174.735 B); checksum ACPI recalculado (byte 9 = 0xA0); 39 bytes cambiados.

| # | Sitio | Offset AML | Qué | Cómo |
|---|---|---|---|---|
| P1 | ETPD._STA | **0x2A8ED** (cuerpo 0x2A8F4+) | gate TPIF/DSYN | cuerpo → `Return(0x0F)` + Returns muertos (misma longitud) |
| P2 | TPL0._STA | **0x2AA1E** (cuerpo 0x2AA25+) | gate TPLP | ídem |
| P3 | TPD0._INI | constante @**0xEBF6** | OSYS>0x07DC (GPIO/IRQ) | `0B DC 07` → `0B D0 07` (0x07DC→0x07D0) |
| P4 | TPD0._CRS | constante @**0xED62** | variante _CRS | ídem |
| P5 | TPL1._INI | constante @**0xF0FE** | GPIO/IRQ | ídem |
| P6 | TPL1._CRS | constante @**0xF35A** | variante _CRS | ídem |

Con 0x07D0: Win7 (OSYS 0x07D9) pasa; Win8+/Linux siguen pasando. **NO se tocan** las otras 6 constantes 0x07DC (LSTA y usos ajenos) ni el setter de OSYS — cambio quirúrgico, cero efecto en el resto del sistema.
Verificado: `iasl -d` del parcheado = sin errores; `_STA` = Return(0x0F); constantes 0x07DC: 10→6.
md5 original a6260f7e2ae7892a273c85ead67c31cc → parcheado e3a98d43b6bc5d60e94938efe2034533.

## 4. Rutas de aplicación (decisión pendiente del usuario)

1. **Flashear BIOS parcheada** (AFUWIN/AFUEFI/FPT): reemplaza el DSDT dentro de la imagen (rebuild FFS+LZMA con `sacar_acpi.py` inverso o iasl + recompresión). Efectivo desde el arranque; requiere herramienta AMI y aceptar riesgo de flash (reservado: programador SPI de respaldo).
2. **Parche en runtime (driver Win7)**: filtro que localiza la tabla DSDT cargada en memoria (KBLO/physical) y aplica los mismos 39 bytes al arranque (testsigning ya activo). Sin tocar el flash; reversible; hay que escribir el driver (WDK/mingw).
3. **Ruta RAW (elan1200)**: no necesita nada de esto (PCI crudo + polling) — sigue en paralelo.

## 5. Próximos pasos
- RWEverything en Win7: leer GNVS 0xFFFF00FF (TPIF), 0x100 (TPDI), 0x101 (TPLP), 0x8A (DSYN) en frío y con Linux — cierra el misterio EC.
- DebugView del elan1200 (pendiente desde ayer).
- Elegir ruta 1 o 2 para el parche DSDT.
