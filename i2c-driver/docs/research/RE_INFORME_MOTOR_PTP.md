# RE_INFORME_MOTOR_PTP.md — Motor Precision Touchpad de Windows 10 (análisis estático)

**Fecha**: 2026-12-22 · **Sesión**: `RE_TIEMPO_MOTOR.log` (inicio 1797969193 = 19:53:13, ≥3600 s)
**Fuente**: PC ajena con Windows 10 (recogida con `recolectar_motor_ptp.bat`), build **Win10.0.19045.6456 (22H2)** (version.txt).
**Objetivo**: extraer las constantes de velocidad (tap/arrastre/scroll) del motor PTP original para igualarlas en el driver v42 en Win7.
**Método**: RE estático con minighidra (mg.py) sobre `ninput.dll` (motor de gestos PTP), + tablas de constantes por volcado de código, + claves de registro exportadas en vivo. Sin WPR (decisión del usuario).

---

## 1. Artefactos

| Archivo | Tamaño | Rol |
|---|---|---|
| ninput.dll | 409 088 | ★ Motor de gestos PTP (InteractionContext + reconocedor touchpad) |
| win32kfull.sys | 3 809 792 | Superficie gráfica + puntero (kernel) |
| win32kbase.sys | 2 911 744 | Base win32k (kernel) |
| user32.dll | 1 709 160 | API de entrada |
| hidclass.sys | 233 472 | Clase HID |
| hidi2c.sys | 62 976 | Transporte I2C HID (Win10 ≠ 8.1) |
| hidparse.sys | 46 080 | Parser HID |
| mouclass.sys / mouhid.sys | 67 600 / 35 328 | Ratón |
| ptp_hklm.reg / ptp_hkcu.reg / hidi2c.reg | — | Registros en vivo (PrecisionTouchPad, configuración usuario) |
| motor_ptp.zip | 4 405 455 | Lote original (conservado) |
| version.txt | — | Win10.0.19045.6456 |
| miner.py / ninput_strings.txt | — | 1 863 cadenas UTF-16 de ninput |

## 2. Registros exportados en vivo (la PC ajena)

**HKLM\SYSTEM\CurrentControlSet\Services\mshidkmdf\Parameters\PrecisionTouchPad** (≈documentación MS):
- AAPDisabled=0, HorizontalOffset=0, **RightClickZoneHeight=0, RightClickZoneWidth=0** (0 ⇒ el motor usa defaults: **25 % / 50 %**), SpaceBarOffset=1000
- subclaves: IgnoredExternalMice, LegacyControlled (vacías de tuning)
- **Sin** claves nuevas de ajuste de velocidad en INF ASUS ni en HKLM (confirmado: los INF no escriben tuning del motor).

**HKCU\…\PrecisionTouchPad** (preferencias usuario):
- AAPThreshold=2, **CursorSpeed=10**, **EnableEdgy=1** (¡valores no documentados oficialmente!), LeaveOnWithMouse=1, PanEnabled=1, RightClickZoneEnabled=1, ScrollDirection=0, TapAndDrag=1, TapsEnabled=1

**Clave oculta descubierta por RE (ninput.dll)**: `HKLM\Software\Microsoft\Wisp\Touch` ← **el motor lee aquí los umbrales de tap** (§4). Además aparece `SOFTWARE\Microsoft\Palm` (rechazo de palma) y `DelayManipulationDuration` / `DelayManipulationConfiguration` (usadas como nombres ETW / parciales).

## 3. Constantes del motor ninput.dll (defaults de fábrica)

### 3.1 Detector de toque (FUN_180004360, 2 instancias: sub-structs @ctx+0x? y ctx+0x2a8)

| Campo | Default | Semántica (inferida) |
|---|---|---|
| +0x00 | 1 | habilitado |
| +0x14 / +0x18 | **TapThreshold (270)** | umbral de movimiento del tap, en himetric (270 = **2,7 mm**); ambos campos = mismo valor |
| +0x1c | **500** | duración máxima del tap (ms) |
| +0x28 / +0x2c | 8 / 8 | máx. contactos/touches |
| +0x30 | 1 | flag |
| +0x34 | **0.001 f** | coef. inercia/decaimiento |
| +0x38 | **0.9 f** | retención de velocidad por paso |
| +0x3c | **0.999 f** | decaimiento largo (fling) |
| +0x40 | **0.001 f** | coef. final |

### 3.2 Struct de tiempos de gesto (ctx+0x1f0, inicializada por FUN_180007470)

| Campo | Default | Semántica (inferida) |
|---|---|---|
| +0x1f0 | **300** | ventana temporal 1 (ms) — doble tap / primer toque |
| +0x1f4 | **200** | ventana temporal 2 (ms) — separación toques |
| +0x1f8 | **300** | ventana temporal 3 (ms) |
| +0x1fc | **450** | **retardo de arrastre (drag) en ms** |
| +0x208 | 50.0 (double) | escala / distancia asociada |
| +0x210 | 1 | flag |
| +0x220 | 1 | flag |

### 3.3 Struct de inercia / rueda (ctx+0x228)

| Campo | Default | Semántica (inferida) |
|---|---|---|
| +0x00 | **cos(π/3) = 0.5** | vector de la curva de aceleración |
| +0x04 | **sin(π/3) = 0.866** | (ángulo exacto **K = 60°** cargado de .rdata 0x180050910) |
| +0x08 | **300.0 f** | traducción de rueda (familia CHAR/PAGE_TRANSLATION — en himetric) |
| +0x0c | **0.8 f** | factor de rueda (familia DELTA_SCALE/ROTATION) |
| +0x10 | **0.025 f** | factor de rueda (familia DELTA_SCALE/ROTATION) |
| +0x14 | **250 000** | granularidad de translación (himetric; el setter valida con 2540 = 1") |
| +0x18 | **350 / 100** | ventana temporal — **350 ms en modo 0, 100 ms en modo 1** (FUN_1800041E0, edx selector) |
| +0x20 | **270.0 f** | TapThreshold como float |
| +0x24 / +0x28 | 1 / 1 | flags |
| +0x2c / +0x30 | **150 / 100** | ventanas (ms) |
| +0x34 | **1e-5 f** | decaimiento mínimo |
| +0x38 | **0.003 f** | decaimiento |
| +0x3c | **0.2 f** | factor |
| +0x40 / +0x48 | 1 / **150** | flag / ventana (ms) |
| +0x4c | **1.0 f** | factor |
| +0x58 | **250** | ventana (ms) |

**Mapeo API verificado (exportes de ninput.dll)**: los enums oficiales son `MOUSE_WHEEL_PARAMETER_{CHAR_TRANSLATION_X=1, CHAR_TRANSLATION_Y=2, DELTA_SCALE=3, DELTA_ROTATION=4, PAGE_TRANSLATION_X=5, PAGE_TRANSLATION_Y=6}` e `INERTIA_PARAMETER_{TRANSLATION_DECELERATION=1, TRANSLATION_DISPLACEMENT=2, ROTATION_DECELERATION=3, ROTATION_ANGLE=4, EXPANSION_DECELERATION=5, EXPANSION_EXPANSION=6}`. `SetMouseWheelParameterInteractionContext` (0x180011cc4) valida el parámetro 1..6 y guarda en el bloque **ctx+0x378**; los parámetros van en PARES (1/5 → mismo slot, 2/6 → ídem, 3/4 → ídem) y la validación usa **0x9EC = 2540 himetric = 1 pulgada** (¡el motor trabaja en himetric!). `SetInertiaParameterInteractionContext` (0x180011b5c) opera sobre el bloque **ctx+0x324** (4 xmmwords = 16 floats). Las traducciones exactas de cada float de §3.3 a nombre de enum quedan pendientes de volcado de los stores finales; los valores numéricos son fiables.

### 3.4 Contadores de tap (ctx+0x284..0x2a4) — familia de conteos de contacto/ventanas

| +0x284 | +0x288 | +0x28c | +0x290 | +0x294 | +0x298 | +0x29c | +0x2a0 | +0x2a4 |
|---|---|---|---|---|---|---|---|---|
| 4 | 4 | 4 | 4 | **500** | 3 | 3 | **96** | **96** |

(los enums oficiales `TAP_PARAMETER_{MIN,MAX}_CONTACT_COUNT`, `HOLD_PARAMETER_{MIN,MAX}_CONTACT_COUNT, THRESHOLD_RADIUS, THRESHOLD_START_DELAY`, `TRANSLATION_PARAMETER_{MIN,MAX}_CONTACT_COUNT` son los candidatos naturales de este bloque: 4 pares de conteos + ventana 500 ms + radio/retardo de hold 96/96. Segunda instancia del reconocedor (ctx alternativo @0x18002f68e) usa la variante **3,3,3,3 / 500 / 2,2 / 95,95**.)

### 3.5 Curva de aceleración

- `[ctx+0x228] = cos(K)`, `[ctx+0x22c] = sin(K)` con **K = π/3 rad = 60°** (constante 0x180050910).

### 3.6 ★ TABLA MAESTRA DE VELOCIDAD: CursorSpeed/MouseSensitivity (1..20) → factor (win32kbase.sys)

`UpdateMouseSensitivity`/`IsValidMouseSensitivity`/`GetMouseSensitivity` (exportes win32kbase) + el setter de `NtUserSetPrecisionTouchPadConfiguration` (0x1c011c2e0) validan **[1..20]** (`v-1 ≤ 0x13`) — igual que la doc MS. La conversión (FUN_1c000d2e4, gMouse+0x68 → gMouse+0x6c) es **lineal a trozos en coma fija 8.8** (256 = 1.0×):

| v | fórmula | factor 8.8 | × | | v | fórmula | factor 8.8 | × |
|---|---|---|---|---|---|---|---|---|
| 1 | 8·v | 8 | 0,031 | | 11 | 64·(v−6) | 320 | 1,25 |
| 2 | 8·v | 16 | 0,063 | | 12 | | 384 | 1,50 |
| 3 | 32·(v−2) | 32 | 0,125 | | 13 | | 448 | 1,75 |
| 4 | | 64 | 0,25 | | 14 | | 512 | 2,00 |
| 5 | | 96 | 0,375 | | 15 | | 576 | 2,25 |
| 6 | | 128 | 0,50 | | 16 | | 640 | 2,50 |
| 7 | | 160 | 0,625 | | 17 | | 704 | 2,75 |
| 8 | | 192 | 0,75 | | 18 | | 768 | 3,00 |
| 9 | | 224 | 0,875 | | 19 | | 832 | 3,25 |
| **10** | | **256** | **1.00** | | **20** | | **896** | **3,50** |

(Continuidad verificado en v=10: ambas fórmulas dan 256. MouseSensitivity usa el mismo conversor: +0x68 = valor crudo, +0x6c = factor.) **El default CursorSpeed=10 = ganancia neutra 1.0×.** Tras cambiar CursorSpeed, win32k notifica a todos los dispositivos touchpad (0x1c006f718 → vtable por device, contexto +0xc8) para recomputar.

**Validación de rangos en código (cross-check con doc MS)**: AAPThreshold `[0..4]` (`cmp eax,4` en 0x1c011c31a), CursorSpeed `[1..20]` (0x1c011c337). Estructura de entrada del setter: +0x08=AAPThreshold, +0x0c=flags (bits 3,4,8,9,10,11), +0x10=CursorSpeed, +0x14=flags (bits 1,2,3,7).

### 3.7 ★ Curva de aceleración de puntero y pipeline de deltas (ninput + win32kbase)

**SmoothMouseXCurve por defecto embebida en win32kbase (.data 0x1c024ea00)** — 5 puntos (16.16 fijo): **{0, 0.43, 1.25, 3.86, 40.0}** (los breakpoints clásicos de Windows; slot Y = 0 → interpolación built-in). Leída como SPI 0x266/0x267 (`SmoothMouseXCurve`/`SmoothMouseYCurve`, 40 B = 5 puntos × 8 B) por FUN_1c000f254 (default curves por device-id).

**Pipeline de deltas en ninput (consumidor de TapThreshold)** — función 0x18001263c sobre el objeto de estado:
- `+0x0c` = **5.0f** (ganancia máx.), `+0x10` = **1.0f** (ganancia mín.), `+0x14` = punto de ruptura, `+0x20` = umbral X (float, = TapThreshold), `+0x24` = umbral Y
- FUN_180012408(umbral, delta): **gain = 1.0 + (5.0−1.0)·(umbral/breakpoint)** si umbral ≤ breakpoint, si no gain = 5.0; salida = delta·gain (en double). Rampa lineal de ganancia.
- Signo aplicable por byte +2 (flip con xorps de máscara).

**Conversión CursorSpeed→factor (§3.6) + breakpoints (§3.7) + rampa 1→5** = el sistema completo de "velocidad" del puntero Windows.

### 3.8 Bloque de parámetros de rueda (API) y unidades

- `GetMouseWheelParameterInteractionContext` (0x18000c17c): `CHAR_TRANSLATION_X → bloque+0x48`, `CHAR_TRANSLATION_Y → +0x4c`, `DELTA_SCALE → +0x50`, `DELTA_ROTATION → +0x58` (enteros convertidos a float). El puntero al bloque está en `ctx+0x378`; **bloque por defecto embebido en `ctx+0x170`** (fallback si no hay bloque custom).
- Unidades: **himetric** confirmado por la inicialización 0x1800120c0: `GetPointerDeviceRects` + `MulDiv(dim_px, 2540, dim_phys)` = dimensiones del display en himetric (2540 himetric = 1 pulgada), con defaults 96/96. El setter de parámetros (0x180012002) normaliza: `out = valor × dim1 / dim2`.
- El setter `SetMouseWheelParameterInteractionContext` agrupa parámetros en pares que comparten slot (1/5, 2/6, 3/4).
- Timing struct: el setter de configuración (0x1800055e0) copia desde los structs de configuración de interacción (campos +0xb4..+0xc0 y +0xe0..+0xe8 del config) a `ctx+0x1e8..0x200` — las ventanas 300/200/300/450 son **configurables vía SetInteractionConfigurationInteractionContext**, no fijas.

### 3.9 Mapeo API de parámetros TAP/HOLD/TRANSLATION (bloque interno, default en `ctx+0x170`)

| API | Parámetro | Offset en bloque | Notas |
|---|---|---|---|
| SetTapParameter | MIN_CONTACT_COUNT | **+0x40** | float→int (cvttss2si + redondeo) |
| SetTapParameter | MAX_CONTACT_COUNT | **+0x44** | |
| SetHoldParameter | MIN_CONTACT_COUNT | **+0x48** | |
| SetHoldParameter | MAX_CONTACT_COUNT | **+0x4c** | |
| SetHoldParameter | THRESHOLD_RADIUS | **ctx+0x35c** | fuera del bloque |
| SetHoldParameter | THRESHOLD_START_DELAY | +0x50/+0x58 (vía FUN_18000c368 ×2) | |
| SetTranslationParameter | MIN_CONTACT_COUNT | **+0x5c** | |
| SetTranslationParameter | MAX_CONTACT_COUNT | **+0x60** | |
| SetMouseWheelParameter | CHAR_TRANSLATION_X/Y | +0x48/+0x4c (parejas 1/5, 2/6, 3/4) | comparte bloque |
| SetMouseWheelParameter | DELTA_SCALE / DELTA_ROTATION | **+0x50 / +0x58** | |

Todos los setters exieren `ctx+0x2c0 == -1` (estado sin configurar; después de SetInteractionConfiguration → E_ACCESSDENIED). Valores float convertidos a int con redondeo (+0.5). El bloque interno de conteos (§3.4: 4/4/4/4/500/3/3/96/96) es la copia de trabajo del motor; la API escribe en el bloque param anterior.

## 4. Registro oculto `HKLM\Software\Microsoft\Wisp\Touch` (¡hallazgo principal!)

| Valor | Rango validado | Default | Efecto |
|---|---|---|---|
| **TapThreshold** | **[270..500]**; fuera de rango ⇒ 270 | 270 | Umbral de movimiento máximo para que un contacto sea **tap** (himetric = 0,01 mm ⇒ **2,7–5,0 mm**). Escrito como dword a `detector+0x14/+0x18` y como float a `inercia+0x20`. |
| DelayManipulationDuration | — | — | (cuerda presente; uso ETW/parcial) |
| DelayManipulationConfiguration | — | — | (cuerda presente) |

Flujo (0x180003a30 / FUN_180004360): `RegOpenKeyExW(HKLM, "Software\\Microsoft\\Wisp\\Touch")` → `RegGetValueW("TapThreshold")` → clamp `v-270 ≤ 230` → store.
También `SOFTWARE\Microsoft\Palm` referenciado (rechazo de palma).

### 4b. Otras claves ocultas halladas en win32kfull.sys (kernel)

**`HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows\Input\EdgePalmRejection`** (función 0x1c0206edc — cargador de umbrales de palma en bordes):

| Valor | Default | Clamp |
|---|---|---|
| HorizEdgeThreshold | **1000** (10 mm si himetric) | ≤ 1500 |
| TopEdgeThreshold | **1000** | ≤ 1500 |
| VertEdgeThreshold | **530** | ≤ 1500 |

Se escriben en 3 globales de .data (gTPThresholds-family). Relacionado: `gdwMDAQThreshold`, `gAapState`, `EtwTraceTouchPadAAP`, `AddEdgePalmRejectionZone`, `EditionCreateEdgePalmRejectionZones` (procesado "Edgy" = `EnableEdgy` de HKCU).

**`HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Edgy`** (+ valor `forcelegacy`) — configuración del feature Edgy (EnableEdgy=1 activo en la PC ajena).

**`HKLM\...\Wisp\MultiTouch`**, `Wisp\Pen\SysEventParameters` (+`FlickCommands`) — familias WISP adicionales referenciadas.

user32.dll exporta `NtUserGet/SetPrecisionTouchPadConfiguration` (canal de configuración PTP user→kernel; por aquí circulan CursorSpeed y afines).

### 4c. `HKCU\Software\Microsoft\Windows\CurrentVersion\TouchPad\LegacyBehavior` (¡velocidad de scroll por aplicación!)

Función 0x180019c40 de ninput: abre la clave, lee `TargetImage` (nombre de EXE), compara con el módulo actual (`GetModuleFileNameW` + `_wcsicmp`) — **ajustes de comportamiento legacy por aplicación**. Valores del conjunto:

| Valor | Papel |
|---|---|
| TargetImage | EXE objetivo del ajuste |
| VerticalScrollMode / HorizontalScrollMode | modo de scroll |
| **VerticalSpeedModifier / HorizontalSpeedModifier** | ★ **modificadores de velocidad de scroll** (vía heredada WM_MOUSEWHEEL) |
| ScrollbarMethod | método de scrollbar |
| WheelDelta | delta de rueda (estándar 120) |
| ZoomModifiers / ZoomMethod | zoom |

Nota: la documentación MS ("no way to modify scrolling speed") se refiere al motor PTP moderno; esta clave es el contrato heredado que SÍ permite modificar la velocidad de scroll en la ruta legacy (por aplicación). Para v42 la velocidad de scroll del "original" se toma de las constantes §3.3 (300/0.8/0.025) y del fling 0.9.

### 4d. Esquema ETW del motor PTP (win32kbase.sys — nombres de campo del manifiesto de telemetría)

Confirma la semántica del motor (los nombres son los que Windows registra al vuelo):

- **PTPSettingsConfig**: PTPEnabled, PanInverted, TapEnabled, TapAndDragEnabled, ExternalMousePresent, AAPSetting, **CursorSpeed**, TouchpadType, LegacyTP, TouchpadVID/PID, MousePresent, TouchPresent, Logical/Physical Height/Width
- **PTPAction/PTPGestureUsage**: EnterGestureModeCount, EnterOneFingerDragCount, EnterTwoFingerDragCount, ButtonOnlyClickCount, LeftClickCount, LeftClickDragCount, **RightClickZoneCount**, **RightClickZoneDragCount**, TwoFingerLeftClick{,Timeout}Count, TwoFingerRightClickCount, Left/RightDiscreteCount, TapCount, Two/Three/FourFingerTapCount, Three/FourFingerClickCount, StartMouseMoveCount, DroppedInputCount
- **PTPUsageDetails**: **TotalTapTime, MaxTapTime, MinTapTime, TapCount, TimeUntilMove**, MouseMoveCount, LeftClickX/Y, RightClickX/Y
- **PTPActionWhileTyping**: MsSinceKeyEvent, MsSinceKeyDown/Up, ModifierDown
- **PTPEngineFailure**: ErrorCode, vendorID, productID, productName
- **PTP::GestureOutput / PTP::MouseOutput**: InputQPC, KernelInputReadQPC, FrameId, PointerCount, ShellGesture, CachedFrame, MouseQ

Además win32kbase exporta `ReadDefaultAccelerationCurves`, `EnableMouseAcceleration`, `MouseAccelerationEnabled` (infraestructura de curvas de aceleración de puntero; la tabla de curvas se indexa en .data con entradas de 24 B en 0x1c0245098 — `ReadDefaultAccelerationCurves(id)` → FUN_1c000f254). El campo ETW "CursorSpeed" es la instantánea del ajuste (el valor 1..20 se consume en win32k; su tabla de conversión no está en ninput).

## 5. Tabla oficial Microsoft (PrecisionTouchPad) — contrastada

Fuente: learn.microsoft.com "Touchpad tuning guidelines" (22/12):
- **RightClickZoneWidth = 50 % / Height = 25 %** (defaults; el equipo exportado tiene 0/0 ⇒ usa defaults)
- SuperCurtains=100 himetric, SpaceBarOffset=1000, HorizontalOffset=0, AAPNonCurtainTop/BaseWidth=1500
- AAPThreshold 0-4 (def 2), **CursorSpeed 1-20 (def 10)**
- TapsEnabled/TwoFingerTapEnabled/TapAndDrag/RightClickZoneEnabled/PanEnabled/ZoomEnabled=1, ScrollDirection=0, LeaveOnWithMouse=1
- **"There is currently no way to modify the scrolling or zooming speed"** ⇒ velocidad de scroll/zoom **hardcoded** en el motor (las constantes de §3.3/§3.4 son precisamente esos valores fijos).

## 6. Mapeo motor Win10 → v42 (para igualar "exactamente la velocidad")

| Constante motor Win10 | Valor | Traducción v42 (Win7) |
|---|---|---|
| TapThreshold | 270 himetric = **2,7 mm** | Umbral de movimiento de tap (MIN2×escala en v42): hoy 30 u ≈ 1 mm — más estricto que Windows. **Ajustar a ~46–80 u (1,5–2,7 mm)** para igualar sensación. |
| Tap duration +0x1c | 500 ms | TapHoldMs: v42 recomendado 200–250 ms ⇒ **para igualar, máx. 500 ms** (pero mantener 250 evita drags fantasma; decisión de gusto). |
| Drag delay +0x1fc | **450 ms** | DRAG_START: v42 hoy 250 ms ⇒ **cambiar a 450 ms** para idéntico retardo de arrastre. |
| Ventanas gesto +0x1f0.. | 300/200/300 ms | Doble-tap 300 ms, separación 200 ms → MIN10-13 (timing windows ×3): trasladar 300/200/300. |
| +0x208 | 50.0 | Distancia asociada a ventanas (himetric mm?) — referencia. |
| Contadores tap | 500 ms ventana doble-tap, 96/96 ms, 4/4, 3/3 | Tapping thresholds MIN2/3 y doble-tap window 500 ms. |
| Inercia fling | 0.9 / 0.999 / 0.001 | Scroll con inercia v42: multiplicador por paso 0.9, corte 0.001. |
| Rueda escala | 300.0 / 0.8 / 0.025 / 250000 | Escala máx/mín de rueda y granularidad — scroll de 2 dedos v42. |
| Curva aceleración | (cos60°, sin60°) = (0.5, 0.866) | Pendiente de la curva de velocidad de puntero (si v42 emula aceleración, usar ángulo 60°). |
| RightClickZone | 50 % ancho / 25 % alto | RightZone v42 recomendado 50 (ya reflejado en AJUSTES). |
| CursorSpeed | 10 (default, exportado) | Sensitivity v42 = 30 (el mapa 1..20→factor queda abierto). |

**Notas**:
- El motor Win10 NO aplica gain configurable de arrastre como el ELAN: los RATIO/§MIN de v42 son inventario del filtro ELAN (AsusPTPFilter), no del motor Windows. Las constantes de arriba son las que usa Windows para el mismo gesto; v42 debe usarlas como referencia de "sensación original" en Win7 (donde no hay motor Microsoft).
- `EnableEdgy=1` está activo en la PC ajena (edges/curtains habilitados) pese a no figurar en la documentación oficial.

## 7. Pendientes / límites del análisis

- Tabla CursorSpeed(1..20)→factor: no localizada (CursorSpeed aparece como campo ETW de PTPSettingsConfig en win32kbase; el consumidor está en win32k, no en ninput).
- DelayManipulationDuration/Configuration: sin uso de registro confirmado (cuerdas presentes, sin xrefs LEA a lectura).
- Mapeo float→enum exacto del bloque §3.3: pendiente de volcar los stores finales de los setters (0x180011f9a/9f/11fc6); los valores numéricos están verificados.
- mshidkmdf.sys no recogido (el .bat copió de System32 en vez de drivers\; irrelevante para constantes).

## 8. Reloj de la sesión

- Inicio: **1797969193 = 19:53:13** (RE_TIEMPO_MOTOR.log)
- Cierre: ver RE_TIEMPO_MOTOR.log (DEBE ser ≥ 3600 s; veredicto firmado al cierre).

## §3.9 — Curva de aceleración: VERIFICACIÓN COMPLETA (22/12 noche, reloj 3)

Pendiente resuelto ("verificar blob Y aparte"):

- **FUN_1c000f254** (win32kbase, imgbase 0x1c0000000): lee **reg 0x266 y 0x267** vía FUN_1c000fe10 (arg 0xc, buffer 0x28=40 B cada uno); exige ambas lecturas = 40 B; copia **X a ctx+0x10 (40 B)**, **Y a ctx+0x38 (40 B)**, flag válido en ctx+8. **40 B = 5 DOUBLES** = formato SmoothMouseXCurve/YCurve.
- **Conclusión**: el motor PTP Win10 toma la curva de aceleración **del propio pad** (registros 0x266/267 del ELAN, "hardware curve"), en formato de 5 doubles por eje. Si el pad no la da, usa el fallback de win32kbase .data.
- **Fallback X** (win32kbase file-offset 0x24da00 = RVA 0x24ea00): qwords 16.16 **{0, 0x6e15, 0x14000, 0x3dc29, 0x280000} = {0, 0.430, 1.250, 3.860, 40.0}** — idéntico al **SmoothMouseXCurve default** de Windows (HKCU\Control Panel\Mouse). Verificado byte a byte; existe SOLO en win32kbase (no en win32kfull/user32/ninput).
- **Fallback Y** (file 0x24da28): **5 qwords a CEROS** — verificado: confirmado como zeros en .data; 0x15eb8/0x33354 (defaults Y clásicos) **no existen en ningún módulo del motor** → el default Y de este binario es "sin curva Y" (ganancia Y lineal) hasta que el pad suministre la suya.
- ⚠️ **Implicación para v66**: el driver reescrito usa ganancia plana (Sensitivity/100) **sin curva de aceleración**. Para replicar la velocidad exacta del Win10 haría falta aplicar la curva X {0, 0.43, 1.25, 3.86, 40.0} (o leer la del pad) como función de la velocidad instantánea.

## §3.10 — Tabla de tuning PTP COMPLETA (win32kbase, verificación 22/12 reloj 3)

Estructura: file 0x2486f0, stride 16 B = {u32 name_rva|0xc0000000, u32 min?, u32 default, u32 live}, nombres UTF-16 en .rdata. **26 entradas** (default = live en binario):

| Nombre | def | Notas |
|---|---|---|
| AAPThreshold | 2 | 0..4 (setter 0x1c011c2e0) |
| EnableEdgy | 1 | |
| **ScrollDirection** | **0** | ← clásico (confirma el mismatch con NaturalScroll=1 de v66) |
| PanEnabled | 1 | |
| ZoomEnabled | 1 | |
| TapsEnabled | 1 | |
| TwoFingerTapEnabled | 1 | |
| CursorSpeed | 10 | 1..20 → tabla FUN_1c000d2e4 |
| LeaveOnWithMouse | 1 | |
| RightClickZoneEnabled | 1 | |
| TapAndDrag | 1 | |
| **HonorMouseAccelSetting** | **0** | ★ NO usa la curva del ratón por defecto — la aceleración PTP sale del pad (0x266/267) |
| MultiTouchEnabled | 1 | |
| PanningDisabled | 0 | |
| Inertia | 1 | |
| Bouncing | 1 | |
| Friction | 50 | |
| **TouchModeN_DtapDist** | 50 | doble-tap distancia |
| **TouchModeN_DtapTime** | 50 | doble-tap tiempo |
| TouchGate | 1 | |
| **TouchModeN_HoldTime_Animation** | 50 | |
| **TouchModeN_HoldTime_BeforeAnimation** | 50 | |
| TouchMode_hold | 1 | |
| Mobile_Inertia_Enabled | 0 | (desktop) |
| Minimum_Velocity | 0 | |
| Thumb_Flick_Enabled | 1 | |

**Unidades (corroboración)**: los tres "50" de tiempo (DtapTime + 2×HoldTime) = **500 ms en unidades de 10 ms** (coincide con la ventana de doble-tap de ninput = 500 ms). DtapDist=50 → ~**5 mm (0.1 mm/unidad)**, coherente con el radio de doble-tap medido en ninput (2-4 mm). Implicación v66: DoubleTapMs=600 es más laxo que los 500 ms del motor; DoubleTapArea=300 u (=9.7 mm) más amplia que los ~5 mm.

## §3.11 — Scroll POR APLICACIÓN (ninput, verificación 22/12 reloj 4)

Función 0x180019c90 (ninput.dll) = configuración de scroll por proceso en primer plano:
1. Comprueba el manifiesto de la app (esquema SMI 2013): **ultraHighResolutionScrollingAware** y **highResolutionScrollingAware** (strings .rdata 0x51e00/0x51ed0).
2. Obtiene la ruta de la imagen del proceso foreground (buffer 0x104) y extrae el nombre de fichero (barrido atrás hasta '\').
3. Consulta **HKCU\Software\Microsoft\Windows\CurrentVersion\TouchPad\LegacyBehavior** (lista de apps "legacy") + flags → índice en tabla de 8 DWORD en 0x520f8: **{1, 1, 1, 40, 120, 120, 40, 120}** (idx = 3·flagB + flagA ∈ {0,1,3,4}: 1/1/40/120).
4. El valor (≠ −1) se pasa a 0x18001a43c = **paso de scroll a aplicar**: **1 = scroll por píxel** (apps hi-res aware), **40/120 = detentes clásicos** (120 = WHEEL_DELTA; 40 = legacy).

**Implicación v66**: el Win10 ajusta la granularidad de scroll por app (píxel vs detente 40/120); v66 manda pasos fijos de 60 u. La paridad exacta de scroll es imposible sin esa heurística; lo razonable es elegir el paso fijo (60 u ≈ coherente con 120-delta legacy) y documentarlo.

### §3.12 — Setter de parámetros de rueda (fórmula exacta, reloj 4)

Función 0x180011f60 (ninput) = setter con switch por ID de parámetro MOUSE_WHEEL_PARAMETER:
- ID 1/2 (CHAR_TRANSLATION_X/Y) y ID 5/6 (PAGE_TRANSLATION_X/Y): conversión **out = valor × (den/num)** con **num/den = 2540 (0x9EC)** como base himetric (flags ecx/edx eligen default vs valor provisto).
- ID 3/4 (DELTA_SCALE/DELTA_ROTATION): passthrough num=den=1.
- ID fuera de 1..6 → 0x8000FFFF (E_INVALIDARG).

El mismo 0x9EC aparece como `imul eax, [r10+0x114], 0x9EC; div [r10+0x130]` en 0x180033cf4 (conversión himetric = valor·2540/unidad). **Nota**: el "default 96/96" del bloque de rueda no se ha re-verificado en este reloj (sin inmediatos en .rdata; probable valor dinámico/float) — se mantiene como estimación previa.

### §3.13 — Negación de scroll (NaturalScroll) — sitio exacto (reloj 4)

En 0x180012805-0x180012846 (ninput): flags en [rcx+2]/[rcx+4] → (a) cero en los campos de delta [r8+0x10/0x24/0x38] o (b) **XORPS con máscara de signo (0x80000000) = inversión de la dirección de los deltas float**. Es la implementación del "scroll natural" del pipeline. v66 NaturalScroll=1 (invertido por defecto) — la recomendación NaturalScroll 0 del Anexo v66 queda respaldada por el lugar exacto del flip.

### §3.9-bis — Corrección: curva Y real (23/12, reloj 5)

El "Y = ceros" de §3.9 es el fallback SIN INICIALIZAR de win32kbase. Los valores
reales de fábrica del registro (HKCU\Control Panel\Mouse, idénticos XP/Vista/7) son
**SmoothMouseYCurve = {0, 1.37, 5.30, 24.3, 568}** en 16.16 fixed-point (hex
b8,5e,01,00 / cd,4c,05,00 / cd,4c,18,00 / 00,00,38,02) — fuente: ESR tutorial +
Mark Cranness (donewmouseaccel), citas en `../re/VALORES_ORIGINALES_COMPLETOS.md` §15.
Escalado interno: Win10 = mov×(96/120)×curvaY (XP: ×(60/96)).
Los 4 qwords de raw 0x24d9e0 NO son doubles: RESUELTO (VALORES §22) = la curva Y×100/128
EXACTA en 16.16 {1.070, 4.141, 18.785, 445.4} — la curva Y pre-escalada Win10;
la X cruda está en 0x24da00 (VALORES §15/§22).
