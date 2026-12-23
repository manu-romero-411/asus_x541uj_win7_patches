# ESTUDIO DE VIABILIDAD — Backport HID-over-I2C para Windows 7
## ASUS X541UJ (ELAN1200, I2C HID) · 21/12/2026

---

## 1. Pregunta y veredicto

**Pregunta:** ¿se puede hacer funcionar el touchpad ELAN1200 (HID-sobre-I2C) en
Windows 7?

**VEREDICTO:**

| Nivel | Descripción | Veredicto |
|---|---|---|
| 1. Backport puro | `hidi2c.sys` de Win8.1 + driver Serial IO Win7 tal cual | ❌ **NO viable directamente** (evidencia en §4) |
| 1.5. Backport del stack SPB | `spbcx.sys`+`reshub.sys`+`hidi2c.sys` (Win8.1) + Intel Serial IO **30.100** (INF modificado para Win7) | ✅ **Viable — primer intento recomendado** |
| 2. Cliente a medida | Portar la fuente pública del cliente HID-I2C (jxleyo) al interfaz real del driver Intel Win7 | ✅ **Viable — respaldo** (1–2 semanas) |
| 3. Driver todo-en-uno | I2C host propio (DesignWare) + cliente + minidriver HID | ✅ Viable (último recurso, 4–8 semanas) |

Todos exigen `bcdedit /set testsigning on` (o certificado EV). Resultado funcional
esperado: **touchpad clásico (puntero, clic, quizá scroll)** — Win7 no tiene stack
PTP, sin gestos de precisión.

---

## 2. Piezas analizadas (todas en `work/fe/`)

| Pieza | Versión | Origen | Notas |
|---|---|---|---|
| `iaLPSS2_I2C.sys` + `iaLPSS2_I2C_SKL.inf` | **30.61.1519.07** (04/05/2015) | download-drivers.net (reparto ASUS/Intel) | **Build oficial Win7 x64**: PE 6.01, sección INF `[Intel.NTamd64.6.1]`, `PCI\VEN_8086&DEV_9D60/9D61` nativos (¡sin parchear!) |
| `iaLPSS2_I2C.sys` | 30.100.1914.3 (04/2019) | ídem | Build Win10/8.1 de la misma familia |
| Fuente `MouseLikeTouchPad_I2C` (jxleyo) | 1.1.0.0 (2024) | github.com/jxleyo | **Reimplementación open-source (GPL) de `hidi2c.sys`** — "framework basado en el RE de hidi2c.sys, todas las estructuras y funciones restauradas" — driver HID minidriver completo con fuente |
| Docs | — | learn.microsoft.com (SPB IOCTLs), Intel Bring-Up Guide, win-raid, MSFN | Contrato SPB y contexto |

---

## 3. Evidencia A — El driver Intel Serial IO Win7 (30.61.1519.07)

- **PE32+ subsystem 6.01** = construido explícitamente para Windows 7 ✓
- INF minimalista: `CopyFiles` de UN fichero + `AddService` — **sin coinstalador,
  sin sección Wdf, sin spbcx/reshub** ✓ (arranca en Win7 de serie; la comunidad
  confirma que enumera los hijos ACPI — `ACPI\ELAN1200` aparece como desconocido).
- Imports (29): WDFLDR (KMDF), ntoskrnl/HAL clásicos... y **`MmGetSystemRoutineAddress`**
  con cadenas de resolución dinámica (mismo truco que los drivers ASUS que analizamos):
  `RtlIsNtDdiVersionAvailable`, `PsGetVersion`, `EtwRegisterClassicProvider`, etc.
- Contiene **`SpbDeviceInitConfig` / `SpbDeviceInitialize`** (API de la capa SPB) y
  trazas con nombres de la DDI SPB (`EvtSpbIoRead/IoWrite/IoSequence/Other`,
  `EvtSpbTargetConnect/Disconnect`) + **`SPB_STUB_OBJECT`**.
- **CATÁLOGO DE IOCTLs (escaneo byte a byte de toda la imagen): los códigos
  `IOCTL_SPB_EXECUTE_SEQUENCE/LOCK/UNLOCK/FULL_DUPLEX` (0x23C00C etc.) NO EXISTEN
  en el binario.** El switch de IOCTLs del contrato SPB público no está aquí.

## 4. Evidencia B — El hallazgo decisivo (30.61 vs 30.100)

| Cadena | 30.61 (Win7) | 30.100 (Win10) |
|---|---|---|
| `"SPBCx"` (nombre de class extension para `WdfVersionBindClass`) | **AUSENTE** | **PRESENTE** |
| `SPB_STUB_OBJECT` | PRESENTE | ausente |
| `EvtSpbTargetConnect/Disconnect` (trazas) | PRESENTE | ausente |

**Interpretación:** el build Win10 se enlaza a la class extension **SpbCx del
sistema** (spbcx.sys, Win8+) — que es quien implementa los `IOCTL_SPB_*` y el
Resource Hub. El build **Win7 NO puede usar SpbCx (no existe en Win7) y Intel le
montó una capa interna "stub"** con interfase de cliente **distinta del contrato
SPB público** (superficie identificada: EvtSpbIoRead/Write/Sequence/Other).

### Consecuencia — por qué ha fallado siempre todo el mundo

1. `hidi2c.sys` de Win8.1 habla `IOCTL_SPB_EXECUTE_SEQUENCE` vía **Resource Hub**
   (`RESOURCE_HUB_CREATE_PATH_FROM_ID`) — ambos componentes son Win8+ y ausentes en Win7.
2. El driver Serial IO Win7 **sí** enumera `ACPI\ELAN1200` (de ahí el "desconocido"
   de los foros), pero su capa SPB "stub" **no habla el contrato que usaría cualquier
   cliente estándar**.
3. Los intentos de la comunidad forzaron drivers ELAN **de época PS/2** (no clientes
   SPB): Code 39/12 predecibles. **Nadie había probado un cliente SPB/I2C-HID real.**

## 5. Evidencia C — El cliente open-source (jxleyo)

- Reimplementación completa de `hidi2c.sys` (GPL, ~2024, para Win10): driver
  **HID minidriver** (`hidport.h`, `HidRegisterMinidriver`) que habla el protocolo
  **HID-over-I2C 1.0** y traduce a ratón.
- Transporte = contrato SPB estándar: `RESOURCE_HUB_CREATE_PATH_FROM_ID` +
  `WdfIoTargetSendIoctlSynchronously(IOCTL_SPB_EXECUTE_SEQUENCE)` con
  `SPB_TRANSFER_LIST` (verificado en el fuente).
- Su INF ya lista IDs ACPI ELAN (`ACPI\VEN_04F3...`) — en Win7 el nuestro sería
  `ACPI\ELAN1200` (una línea de INF).
- Dato de refuerzo (MSFN): existe un port de `hidi2c` **para Windows XP**
  ("Generic_Touchpad_6.2.9200.16384", George King) — la superficie de dependencias
  del cliente es manejable.

---

## 6. Los caminos

### Nivel 1.5 — Backport del stack SPB (RECOMENDADO, primer intento)
Instalar en Win7 x64:
1. `iaLPSS2_I2C.sys` **30.100.1914.3** (el que SÍ se enlaza a SpbCx) con INF
   modificado a mano para Win7 (técnica comunitaria probada: secciones
   `NTamd64.6.1`, `FeatureScore=00`) sobre `PCI\VEN_8086&DEV_9D60/9D61`;
2. **`spbcx.sys` (Win8.1 x64)** — class extension SPB (KMDF 1.11 → compatible Win7);
3. **`reshub.sys` (Win8.1 x64)** — resource hub (WDM, pequeño);
4. **`hidi2c.sys` (Win8.1 x64)** + `hidi2c.inf` adaptado a `ACPI\ELAN1200`/`PNP0C50`.
Todo con `testsigning on`. **Riesgos:** (a) el mecanismo `WdfVersionBindClass` de
SpbCx debe funcionar en el WdfLdr de Win7 (KMDF 1.11 lo soporta — a verificar);
(b) la interrupción GPIO (iaLPSS2_GPIO2, también en el paquete Win7) — si no rutea,
`hidi2c` puede requerir modo polling (parche de una función si hiciera falta).
**Es el camino más barato: integración, cero RE de interfases privadas.**

### Nivel 2 — Cliente a medida (respaldo)
Portar la fuente de jxleyo:
1. RE acotado del "stub SPB" de `iaLPSS2_I2C` 30.61: determinar el interfaz real
   (IRPs Read/Write sobre el target o IOCTLs privados) — superficie ya identificada
   por trazas; **~1 día de mini Ghidra**.
2. Cambiar el transporte del cliente (Resource Hub → apertura directa del target).
3. Retarget KMDF 1.11, INF `ACPI\ELAN1200`, testsigning.
**1–2 semanas** incluyendo pruebas en el portátil.

### Nivel 3 — Todo-en-uno (último recurso)
Function driver propio para `PCI\8086:9D60` (I2C DesignWare — el driver de Linux
es la especificación de facto) + cliente HID-I2C + minidriver HID. 4–8 semanas.

---

## 7. Plan de experimento (en el X541UJ)

1. **Hito 0 (30 min):** instalar Serial IO 30.61 Win7 → confirmar que aparece
   `ACPI\ELAN1200` (desconocido) bajo el host I2C. Valida capa 1 y el `CheckSupportedOs`.
2. **Hito 1 (Nivel 1.5):** paquete `spbcx+reshub+hidi2c` (Win8.1 x64) + iaLPSS2
   30.100 mod → instalar → ¿aparece `I2C HID Device` y hay puntero?
3. **Hito 2 (si falla):** capturar el estado (Device Manager, códigos de error,
   `DIAGNOSTICO_TOUCHPAD.bat`) → decidir Nivel 2 con los datos.
4. **Siempre:** ratón USB conectado durante las pruebas.

### Binarios que hay que conseguir (Win8.1 x64)
`hidi2c.sys` (6.3.9600.16384 — MD5 `4ac33c5e591f9845e34da8681e558a58`,
32.256 B; o 6.2.9200.16384 — MD5 `d96c09f3c4a9c642c06089481f375c2d`, 29.696 B),
`spbcx.sys`, `reshub.sys`. Fuentes: copia de un PC con Win8.1/10
(`C:\Windows\System32\drivers\`) o ISO de Win8.1 x64 (`install.wim`). Verificar
siempre la **firma Microsoft embebida** al obtenerlos (PKCS#7 en el PE).

---

## 8. Estado de los artefactos

- `work/fe/sio3061/` — paquete Serial IO Win7 completo (I2C + GPIO + INF + CAT).
- `work/fe/sio30100/` — paquete Serial IO 30.100 (I2C/GPIO/SPI/UART).
- `work/fe/mltp/MouseLikeTouchPad_I2C-main/` — **fuente completa** del cliente
  HID-I2C (SRC/*.cpp/.h/.inf/.vcxproj).
- `work/fe/spb.h`, `work/fe/reshub.h` — (pendientes de localizar mirror; la
  semántica está verificada en learn.microsoft.com).
- Mini Ghidra re-instalado para el RE (`work/fe/minighidra_src/`).

*Fin del estudio.*
