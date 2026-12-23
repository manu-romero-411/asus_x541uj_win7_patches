# Ajustes del driver original (AsusPTPFilter 11.0.0.14) → v42

Minighidra sobre `work/drivers/AsusPTPFilter_x64.sys` (99.320 B, x64) + su INF.
Objetivo: los tres fallos del v42 — puntero super sensible, clic derecho muerto,
arrastre con clic suave muerto.

## 1. Dónde vive la configuración del original

Ruta de registro: `AsusPTPDrv\Parameters\AlgoParameters` (clave leída en
`FUN_14000D100`, llamada desde `FUN_14000EA78`). Cuatro familias de valores
con formato `FLAG_%d`, `RATIO_%d`, `MINIMETER_%d`, `PHYSICAL_%d`. Cada slot
se inicializa a 999999 (0xF423F) = "sin valor"; el INF escribe los reales al
instalar. **Los valores del INF son la configuración de fábrica.**

## 2. Tabla completa (valores de fábrica / defaults del código)

| Slot | Fábrica (INF) | Default código | Semántica (comentario INF + código) |
|------|--------------|----------------|-------------------------------------|
| FLAG_0..5 | 1,1,1,1,1,0 | 0 | flags de speedup (Fin3, Scroll…) |
| RATIO_0 | **4** | 4 | **SPEEDUP_RATIO** (ganancia base) |
| RATIO_1 | **7** | 2 | **FIN3_SPEEDUP_RATIO** (3 dedos) |
| RATIO_2..5 | 5,5,12,0 | −5,−5,−12,0 | SPEEDUPAREA_SHIFT L/R/B/T (%) |
| RATIO_6..9 | 10,10,10,0 | −10,−10,−5,0 | TAPPING_DEFLATE L/R/B/T (%) |
| RATIO_10..13 | 10,10,16,0 | −10,−10,−16,0 | 2.º juego de zonas L/R/B/T (%) |
| RATIO_14 | **300** | 300 | ventana de toque (ms) |
| RATIO_15 | **100** | 100 | retardo de clic sostenido (ms) |
| RATIO_16 | **450** | 450 | ventana de arrastre (ms) |
| MINIMETER_0 | **15** | 6 | **MOVING_THRESHOLD_MM = 1,5 mm** |
| MINIMETER_1 | 100 | 100 | MAX_SPEEDUP_THRESHOLD_MM = 10 mm |
| MINIMETER_2 | **6** | 6 | **TAPPING_THRESHOLD_MM = 0,6 mm** |
| MINIMETER_3 | 50 | 40 | zona cuadrada 5 mm (borde inferior) |
| MINIMETER_4..9 | 4,4,6,28,10,4 | 6,4,6,6,10,3 | filtros de tamaño/velocidad de contacto |
| MINIMETER_10..13 | 10,15,20,24 | 10,15,20,25 | bandas de velocidad (×3 en el código) |
| PHYSICAL_0/1 | 0,0 | — | tamaño físico (0 = automático) |

Unidades confirmadas en `FUN_140007804`: escala = unidades por mm (default 31,
coherente con 3200 unidades / ~104 mm); los MINIMETER son décimas de mm y se
convierten con `valor × escala / 10`. Es decir: **umbral de movimiento 1,5 mm,
tolerancia de toque 0,6 mm**.

El motor de gestos completo es `FUN_140008380` (1.529 líneas de pseudocódigo).
En 0x1400092C8 elige entre los tres tiempos 100/300/450 ms según el estado
(toque → clic → arrastre). Las regiones de borde (cfg+0x570..0x5a0) se construyen
con los RATIO L/R/B/T: son las zonas de speedup/deflate de toques.

## 3. Los tres fallos del v42: causa y arreglo

### 3.1 Puntero super sensible → SIN FILTRO DE RUIDO

El original NO mueve el puntero con menos de **1,5 mm** de desplazamiento
(MOVING_THRESHOLD). El v42 manda cada delta crudo multiplicado por Sensitivity.
Con el jitter normal del panel (decenas de unidades por frame) el puntero vibra
y "corre". Además su ganancia base es bajísima (RATIO_0 = 4).

**Aplicado:**
- Parche A: deadzone acumulativa de 46 unidades (1,5 mm) en `ElanMovePointer`.
  El movimiento pequeño se acumula y sale cuando supera el umbral — no se
  pierde desplazamiento, solo se frena el ruido.
- `Sensitivity` por defecto 50 → **30** (y en el 4-configuracion.bat probar
  25–35; con registro se cambia en 2 s sin reiniciar).

### 3.2 Clic derecho muerto → EL FRAME DEL BOTÓN TRAE COORDENADAS Y NO SE USAN

v42 ya tiene la zona derecha (`RightZone`, pulsar en el 40% derecho = clic
derecho) PERO calcula la posición con `ContactsX[]` y el contacto se da por
muerto a los 120 ms de silencio. Si el frame de pulsación llega cuando el
contacto ya caducó, `x = -1` y sale SIEMPRE clic izquierdo. Eso explica el
log PCGRANDE (rclick=6 en una sesión, 0 en la siguiente).

El propio frame de la pulsación trae la posición (en el log:
`10 00 04 01 b5 05 dd 03 …` = X 0x05B5 = 1461 = 45% del ancho) — es un
informe 0x04 normal con X en bytes 4-5.

**Aplicado:** parche B — si no hay contacto vivo, tomar X del propio `Frame`.

### 3.3 Arrastre con clic suave muerto → LA CADENA DE TOQUES SE ROMPE EN EL RUIDO

El "clic suave" (toque → mantener → arrastrar) necesita: (1) que el primer
toque cuente (≤30 unidades de movimiento — el jitter actual lo supera siempre,
con lo que NUNCA se retiene el clic), y (2) que el segundo contacto arranque el
arrastre. Al revivir los toques con la deadzone, la cadena vuelve. Además el
original da 450 ms de ventana de arrastre (RATIO_16) frente a los 150 ms del v42.

**Aplicado:**
- Parche C: `ELAN_TAP_MAX_MS` 200 → 250, `ELAN_DRAG_START_MS` 150 → 250
  (más margen para decidir "es un arrastre"; el original permite hasta 450).
- `TapHoldMs` se queda en 150 por defecto (ajustable a 200-250 en el .bat si
  el arrastre sigue corto).

## 4. Parche

`parche-v43-ajustes.diff` (junto a este informe). Aplicar en la copia de tu
fuente v42 (el bundle git es incremental — commit base 2e8f7f06 — y no se pudo
clonar completo; el parche va contra `elan1200_v42.c`):

    cd <tu fuente v42>
    patch -p0 --fuzz=3 < parche-v43-ajustes.diff

Requiere añadir a mano 3 campos en `elan1200.h` (junto a Sensitivity/RightZone):

    LONG PendingMoveX;
    LONG PendingMoveY;

(el struct se pone a cero al crear el dispositivo, no hace falta más init).

## 5. Valores a aplicar YA en la máquina (sin reconstruir)

Con el 4-configuracion.bat (o reg add contra
`HKLM\SYSTEM\CurrentControlSet\Services\elan1200\Parameters`):

    Sensitivity   = 30   (probar 25 si sigue caliente)
    NaturalScroll = 1
    RightZone     = 55   (derecha al 45% — más cómodo que 60)
    TapHoldMs     = 200  (más margen para el arrastre con clic suave)

Con el .sys parcheado los toques, el clic derecho y el arrastre se arreglan de
raíz; estos valores solo afinan el "feel".

## 6. Trazas de la RE (por si hay que seguir)

- Lector de parámetros: `FUN_14000EA78` (0x14000EA78), `FUN_14000D100`.
- Mapeo parámetros→config con defaults: `FUN_140007EE4` (0x140007EE4).
- Init del algoritmo (escala, regiones): `FUN_140007804` (0x140007804).
- Motor de gestos: `FUN_140008380` (0x140008380, 1529 líneas).
- Cuerdas: `FLAG_%d` 0x140010CD0, `AlgoParameters` 0x140010CE0,
  `RATIO_%d` 0x140010D30, `MINIMETER_%d` 0x140010D50, `PHYSICAL_%d` 0x140010D70.
- Volcados: work/fe/re/re_asptp_*.txt, asptp_strings_all.txt.


## Anexo RE (sesión 22/12 — RE_INFORME_VALORES.md)

Hallazgos confirmados por desensamblado (citas en `work/fe/n15/re/APENDICE_CITAS.md`):

- **Ganancia de velocidad = RATIO_1 (fábrica 7)**: `smooth[id] += vel[id] × RATIO_1`
  (Gestos L667/L772). El hermano AsusDigiFilter usa 3. RATIO_0 (SPEEDUP_RATIO=4)
  no tiene consumidor directo identificado.
- **RATIO_14/15/16 (300/100/450 ms) = ventanas de deformación temporal**: por banda
  de movimiento el filtro estira el ScanTime del contacto
  (`tiempo += ventana × métrica / 300`) — Windows percibe toques más largos/cortos.
- **Síntesis de toque**: el PRE escribe `byte9=1` (bit de botón) si
  movimiento < MIN2×escala (TAPPING_THRESHOLD) o si pasaron <500 ms desde el
  último evento. NO hay síntesis de botón derecho en el driver: el clic derecho
  (2 dedos/zona) lo hacía el motor PTP de Windows 10.
- **Zonas**: TAPPING_DEFLATE L/R/B/T = 10% de borde (taps suprimidos),
  SPEEDUPAREA_SHIFT = 5/5/12/0%, zona inferior MIN3 (margen 7,5 mm por lado).
  Cuadran con v42: RightZone 55-60% razonable; el RightZone de v42 NUNCA existió
  como tal en el original (era trabajo de Windows).
- **Compuerta de movimiento**: `delta ≤ MIN0×escala/10 (1,5 mm)` = ruido; estado
  1→2 (movimiento confirmado) exige ≥2 contactos vivos. = ELAN_MOVE_DEADZONE
  ((ELAN_SCALE_X*3)/2 ≈ 46 u).
- **Unidades**: escala = unidades/mm (def 31 = 3200/104 mm); MINIMETER = décimas
  de mm en los derivados del init (×escala/10).
- x64/x86: misma tabla de valores (diff de INFs) y mismo init con sentinel 999999
  (x86 @0x40c5ef). MSI SetupTPDriver = solo runtimes VC; sin valores.

---

# Anexo Motor PTP Win10 (22/12 noche) — constantes de velocidad REALES

RE estático de `ninput.dll` (motor PTP Win10 22H2, build 19045.6456) + `win32kfull.sys`. Informe completo: `../motor/RE_INFORME_MOTOR_PTP.md`. Constantes extraídas (defaults de fábrica del motor Microsoft):

| Gesto | Constante motor Win10 | Valor | v42 actual | **Para igualar velocidad** |
|---|---|---|---|---|
| Tap (mov. máx.) | TapThreshold (`HKLM\Software\Microsoft\Wisp\Touch`, clamp 270..500) | **270 himetric = 2,7 mm** | 30 u ≈ 1 mm (MIN2×escala) | subir tolerancia de tap a ~46–80 u |
| Tap (duración) | detector+0x1c | **500 ms** | TapHoldMs 200–250 | 250 ms recomendado (500 = idéntico Windows pero drags lentos) |
| **Arrastre (drag)** | timing+0x1fc | **450 ms** | 250 ms | **DRAG_START = 450 ms** |
| Doble tap | timing+0x1f0 / +0x1f8 | **300 / 300 ms** | MIN10-13 ×3 | trasladar 300/300 |
| Separación toques | timing+0x1f4 | **200 ms** | — | referencia |
| Ventana doble-tap | tap+0x294 | **500 ms** | — | referencia |
| Inercia/fling | detector+0x34..0x40 | **0.001 / 0.9 / 0.999 / 0.001** | — | scroll con inercia: ×0.9/paso, corte 0.001 |
| Rueda | inercia+0x08..0x14 | **300.0 / 0.8 / 0.025 / 250 000** | — | escala máx/mín y granularidad |
| Curva aceleración | inercia+0x00/0x04 | **cos60°/sin60° = 0.5/0.866** | — | ángulo 60° de la curva de puntero |
| Palm/bordes | EdgePalmRejection | Horiz/Top 1000, Vert 530 (clamp 1500) | — | rechazo de palma en bordes |
| Zona clic derecho | PrecisionTouchPad | 50 % ancho / 25 % alto | RightZone 55 | **50** |

**Registros ocultos descubiertos** (para ajuste fino en vivo): `HKLM\Software\Microsoft\Wisp\Touch` (TapThreshold), `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows\Input\EdgePalmRejection` (Horiz/Top/VertEdgeThreshold), `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Edgy`, y **`HKCU\Software\Microsoft\Windows\CurrentVersion\TouchPad\LegacyBehavior`** (Vertical/HorizontalSpeedModifier, WheelDelta, ScrollbarMethod, ZoomMethod — velocidad de scroll por aplicación en la ruta legacy; TargetImage = EXE objetivo). La velocidad de scroll/zoom del motor PTP moderno es **hardcoded** (constantess §3.3).

**Conclusión de velocidad**: el "motor original" de Windows usa tap 2,7 mm/500 ms, drag 450 ms y fling ×0.9 — v42 debe mover DRAG_START a 450 ms y la tolerancia de tap hacia ~46–80 u para sentirse igual.

## Tabla maestra de velocidad (RE hora 2 — win32kbase/ninput)

**CursorSpeed/MouseSensitivity (1..20) → factor de ganancia (8.8 fijo, 256 = 1.0×)** — validación `[1..20]` en código, fórmula lineal a trozos (FUN_1c000d2e4):

| v | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | **10** | 11 | 12 | 13 | 14 | 15 | 16 | 17 | 18 | 19 | 20 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| × | 0,03 | 0,06 | 0,125 | 0,25 | 0,375 | 0,5 | 0,625 | 0,75 | 0,875 | **1,0** | 1,25 | 1,5 | 1,75 | 2,0 | 2,25 | 2,5 | 2,75 | 3,0 | 3,25 | 3,5 |

- **Default CursorSpeed=10 = ganancia neutra 1.0×** → v42 Sensitivity debe equivaler a 1.0× para "misma velocidad".
- Curva de puntero: breakpoints **{0, 0.43, 1.25, 3.86, 40.0}** (SmoothMouseXCurve por defecto embebida en win32kbase) + rampa de ganancia **1.0→5.0** del pipeline de deltas de ninput (FUN_180012408).
- Nuevos ajustes descubiertos (win32k, tabla grupo-2 con defaults): **Friction=50, TouchModeN_DtapDist=50, TouchModeN_DtapTime=50, TouchModeN_HoldTime_Animation=50, TouchModeN_HoldTime_BeforeAnimation=50, Inertia=1, Bouncing=1, TouchGate=1, Min_Velocity=0, Thumb_Flick_Enabled=1** — struct de 14 dwords vía NtSetSystemInformation(0x93) con persistencia en registro.
- Validación de rangos en código: **AAPThreshold [0..4]**, **CursorSpeed [1..20]** (setter 0x1c011c2e0).

---

# Anexo v66 (2026-12-22) — Revisión de valores del driver reescrito vs RE del motor y factory

Fuente: `work/fe/n15/lote3/repo/asus_x541uj_win7_patches-main/i2c-driver/driver/elan1200.c` (v66, 5158 L), ElanSetDefaults L2957-2987 + constantes L1925+. Escala del pad: **31 u/mm** (ELAN_PAD_WIDTH 3200 u ≈ 103 mm). Ganancia: `Rem += Delta * Sensitivity / 100` (fixed 1.00 = 100), con resto acumulado, filtro Smooth (alpha = 100−Smooth) y clamp MaxStep.

## Pipeline de velocidad v66 (L3655+)

| Elemento | v66 | Efecto |
|---|---|---|
| Sensitivity | **65 [5..400]** | ganancia 0.65× de u-pad a u-ratón (1:100 fixed) |
| Smooth | 40 | media exponencial, alpha=60/100 |
| MaxStep | 400 u/evento | clamp anti-recorte (v50: el viejo 48 limitaba a 115 mm/s) |
| noise gate | \|Δ\|>2 | pasos de 1-2 u al resto (anti-tremor) |
| TapAcc | acumula y deshace | si resulta ser tap, el puntero vuelve (anti "sensible al hacer clic") |

## Tabla comparativa de valores

| Parámetro | v66 (default) | Motor Win10 (RE) | Factory ELAN / v42 | Veredicto |
|---|---|---|---|---|
| TapDist (TapMaxMove) | 55 u = 1.8 mm | **270 himetric = 2.7 mm** (clamp 270-500) | 46-80 u recomendado (v42: 30 u) | OK — entre ambos; dentro de rango recomendado |
| TapMaxMs | 320 ms | 500 ms (duración tap) | 300 ms (RATIO_14) | OK — fiel a factory; Win10 más laxo |
| TapMinMs / TapHoldMs | 45 / 150 ms | (hold 96,96) | — | plausible |
| DragWindowMs | **450 ms** | **450 ms** ✓ | 450 (RATIO_16) ✓ | ✓✓ TRIPLE COINCIDENCIA |
| DragStartMove | 110 u = 3.5 mm | (tras hold 450 ms, sin umbral) | 1.5 mm = 46.5 u (comentario L3348) | conservador (2.4× factory); si se quiere réplica Win10 → bajar a ~50 u |
| DoubleTapMs | 600 ms | ~500 ms (ventana) | 300 (RATIO_14) | más laxo que ambos — aceptable |
| DoubleTapArea | 300 u | DtapDist=50 (win32k, u. propias) | — | plausible |
| RightZone | **50 %** | **50 %** ✓ | 55 (v42 rec) | ✓ igual que Win10 |
| ButtonBand | 85 u | RCZ Height 25 % | — | OK |
| ScrollNotch | 60 u/notch | rueda 300/0.8/0.025/250000 himetric | 100 (RATIO_15) | revisable perceptualmente |
| Sensitivity (gain) | 65 → 0.65× | CursorSpeed 10 = 1.0× + curva aceleración | RATIO_1 (φ4) | **diferente por diseño** (v66 sin curva de aceleración); subir a 100 = paridad 1.0× de base |
| Smooth / MaxStep | 40 / 400 | (filtrado dentro del motor) | — | propio |
| NaturalScroll | **1 (natural)** | ScrollDirection=0 (clásico) | 0 | ⚠️ MISMATCH de default — el Win10 exportado es clásico; considerar default 0 |
| PalmSize / PalmHoldMs / PalmBreak | 110 u / 1200 / 300 | EdgePalm 1000/530 himetric (10/5.3 mm = 310/164 u) | MIN8/9 palm | plausible |
| TypingGuardMs | 200 ms | (supresión AAP al escribir) | — | OK |
| Tap settle | 200 ms | — | — | propio |
| InertiaOn / fling | 1 / ×0.9 | 60°, 300/0.8/0.025/250000, fling 0.9 | — | ✓ fiel al motor |
| ResumeRestart | 1 | — | — | ver RE_INFORME_SUSPENSION.md |

## Veredicto v66

Los valores están en su mayoría **bien calibrados respecto a la RE** (DragWindowMs=450 exacto, RightZone=50 como Win10, tap 55 u dentro del rango recomendado 46-80, inercia fiel). Tres ajustes recomendados para paridad con el motor Win10:
1. **NaturalScroll default 0** (clásico, como ScrollDirection=0 exportado de Win10) o documentarlo como decisión deliberada.
2. **Sensitivity 65 → 100** si se quiere la velocidad base 1.0× del motor (hoy corre a 0.65×; la tabla CursorSpeed 1-20 de win32kbase multiplicaría encima: v=10 → 1.0×).
3. **DragStartMove 110 → ~50 u** para la semántica Win10 ("drag al mover tras 450 ms de hold", umbral ~1.5 mm del factory).
4. **Curva de aceleración**: el motor Win10 aplica la curva X {0, 0.43, 1.25, 3.86, 40.0} (SmoothMouseXCurve, y la lee además del pad en regs 0x266/267) — v66 va con ganancia plana; si se quiere paridad fina de velocidad, implementar esa curva en función de la velocidad del paso (ver RE_INFORME_MOTOR_PTP.md §3.9).

## Anexo rec4-bis — Curva de aceleración COMPLETA: ejes X e Y (23/12, reloj 5)

**SmoothMouseXCurve** (16.16): {0, 0.43, 1.25, 3.86, 40.0} — confirmada byte a byte
en win32kbase raw 0x24da00.
**SmoothMouseYCurve** (16.16, valores REALES de fábrica del registro HKCU\Control
Panel\Mouse — el "Y = ceros" del binario era solo el fallback sin inicializar):
**{0, 1.37, 5.30, 24.3, 568}**
(hex: 00…00, b8,5e,01,00…, cd,4c,05,00…, cd,4c,18,00…, 00,00,38,02…).

Semántica: (velocidad física → velocidad puntero), ganancia por segmento Y/X
(3,2× / 4,2× / 6,3× / 14,2×), extrapolación lineal más allá del último punto.
Escalado interno del SO: XP = mov×(60/96)×curva; **Win10 = mov×(96/120)×curva**
(valores de registro Win10 = XP×100/128, efecto equivalente) — Mark Cranness,
donewmouseaccel + ESR tutorial (citados en VALORES_ORIGINALES_COMPLETOS.md §15).

**Implementación v66 (rec4, ahora completa)**: curva por tramos sobre la velocidad
instantánea del contacto con X/Y anteriores + factor de escala del SO. Con "Mejorar
la precisión del puntero" activo, ESTA es la curva que define la sensación del cursor
en Win10 — no un gain plano.

**Corolario del mismo reloj**: el driver original AsusPTPFilter **no acelera el
movimiento de 1 dedo** (verificado en binario, VALORES_ORIGINALES_COMPLETOS.md §10):
el informe de contactos pasa crudo y la velocidad la pone el motor PTP de Windows.

---

## Anexo rec5 (23/12, RELOJ 5): valores originales COMPLETOS para el driver custom v66

Fuentes nuevas (binario AsusPTPFilter + win32kbase + ninput, todo VA-verificado):
`re/VALORES_ORIGINALES_COMPLETOS.md` §10-22 y `re/TABLA_IMPLEMENTACION_V66.md`
(mapeo valor→parámetro→línea de elan1200.c). **Resumen de lo nuevo:**

1. **★ Interfaz de registro del original descifrada (§20)**: el AsusPTPFilter lee sus
   parámetros de `HKLM\SYSTEM\CurrentControlSet\Services\AsusPTPDrv\Parameters\
   AlgoParameters` con 4 familias REG_DWORD de 20 entradas y nombres con printf:
   **FLAG_%d, RATIO_%d, MINIMETER_%d, PHYSICAL_%d**; sentinel 999999 corta cada lista.
   ⇒ Los nombres MIN_n/RATIO_n/FLAG_n de este documento SON los del propio driver.
   ⇒ v66 puede implementar la misma interfaz para ajuste 1:1.
2. **★ Palm rejection Win10 "DelayZone" (§18)**: defaults de fábrica
   **RejectionEnabled=1, DelayZonePalmRejectionThresholdMS=175 ms,
   DelayZonePalmRejectionExtensionSizeDips=250 dips, DisableTimeThreshold=60000**;
   clave `HKLM\...\Windows\Input\DelayZonePalmRejection` (lector 0x1c006cf28).
   ⇒ v66: PalmHoldMs 1200 → ~175-250 ms (hoy 7× más agresivo).
3. **★ Tap-and-drag Win10 (§17)**: defaults en ninput 0x18000377d/0x180003ac6 =
   **4,4 / 500 ms / 3,3 / 96,96 ms** (ventana 500, delay inicio 96, máx 96, dist 4,
   stop 3) — resuelve el cabo "def 96/96" (era HOLD, no rueda). ⇒ v66: TapHoldMs 150→96.
4. **★ Curva aceleración Y real = {0, 1.37, 5.30, 24.3, 568}** y los 4 qwords de
   win32kbase 0x24d9e0 = **esa curva ×100/128 exacta** (§15/§22) — el "Y=ceros" del
   binario era solo fallback sin inicializar. X = {0, 0.43, 1.25, 3.86, 40.0}.
   Escalado interno SO: XP = mov×(60/96)×curva; Win10 = mov×(96/120)×curva.
5. **★ Clic derecho muerto: causa raíz confirmada en código v66** (TABLA §H1):
   `ELAN_CONTACT_STALE_MS=120` — si el contacto no tiene frame reciente al pulsar, la
   zona derecha no se evalúa → clic izquierdo. El original mantiene la posición hasta
   el levantamiento. Arreglo: usar última posición conocida / ampliar ventana.
6. **★ .reg aplicable ya creado**: `AJUSTES_V66_RECOMENDADOS.reg` (raíz del workspace)
   — los 6 cambios de mayor impacto Sensitivity=100, NaturalScroll=0, PalmHoldMs=250,
   TapMaxMs=500, DoubleTapMs=500/Area=155, TapHoldMs=96, DragStartMove=50, dentro de
   los rangos del cargador v66 (ElanLoadParameters L1987-2290) — probar en caliente.
7. Defaults v66 no documentados descubiertos en el fuente: PalmBreak=300, TopGuard=15,
   PalmSize=110, ButtonBand=85, TapHoldMs=150, TypingGuardMs=200, PairSpread=50.
8. Suspensión (§21): el original NO maneja DEVICERESET_NOTIFICATION; usa
   \Callback\PowerState evento 14/15 + 50 ms. v66: primer WakeWaitMs=3000 ms →
   bajar a ~300-500 ms (el original re-inicializa en 50 ms).

---

## Anexo rec5-bis (23/12, RELOJ 5, tarde): respuesta definitiva de velocidad + gestos

9. **★★★★ EL ORIGINAL NO MODIFICA LA VELOCIDAD DEL PUNTERO (§37 VALORES_ORIG,
   binario 0x1400081c4-0x140008346)**: el informe normal inyectado copia las X/Y del
   pad VERBATIM — sin ganancia, sin suavizado, sin clamp. La velocidad en Win10 =
   datos crudos del pad × stack PTP de Windows × curvas de aceleración de Windows.
   ⇒ Para v66: Sensitivity=100 (1,0× sobre datos crudos), suavido mínimo, curva
   emulada (rec4). Los 3 inventos de v66 (Sensitivity=65, EMA Smooth=40, MaxStep=400)
   son necesarios en Win7 por la ausencia de stack PTP — pero el objetivo es
   parecerse al original = gain 1,0 + curva Windows.
10. **Gesto 3-dedos del original = movimiento rápido vertical (§36)**: posición
    suavizada += delta × RATIO_1(7), clamp al rango físico (pad_h − touchdown),
    solo contactos verticales (modo 1/3), primeros 50 informes (~0,5 s). v66 hoy:
    el 3er dedo se ignora — opción de paridad de gestos.
11. **Scroll del original = ±20 u por informe** inyectado como posiciones (§27),
    con clamp y reset a 100/max−100; umbral de gesto en [[device+0x268]+0x1794].
    ⇒ notch efectivo v66 ≈ 20-30 u para igualar la finura original (hoy 60).
12. **Tap del original = clic SIEMPRE izquierdo** (byte+9=1, dist²<186 u² = 13,6 u,
    vía2 ventana 500 ms) — el derecho lo pone Windows (§28/§35). Doble liberación
    de contacto por salto de posición con umbrales y marcas 0x1fa/0x1fc (§34) —
    v66 no detecta saltos (fix H1: implementar liberación por salto + última
    posición conocida, §24/§25/§34).

---

## Anexo rec5-ter (23/12, RELOJ 5): guía oficial ELAN + spec PTP Microsoft

13. **★★★ La spec PTP de Microsoft EXIGE el fix del clic derecho (§42)**: "When a
    contact is being reported with the tip switch clear, the (X, Y) location being
    reported should be the same as the last position reported with the tip switch
    set" — conservar la última posición con tip=0 es CUMPLIMIENTO DE SPEC, no solo
    emulación del original. El stale-120ms de v66 la viola.
14. **★★★ La guía oficial ELAN (2012) dice que el pad SIEMPRE envía el frame final**
    ("After all finger left... it will send the last packet to inform the host") —
    el "a veces no lo envía" del código v66 contradice la spec del fabricante:
    revisar el polling en modo PTP (¿se pierde el frame final?) — si se captura, el
    stale sobra también para gestos.
15. **Tabla DPI oficial ELAN (reg 0x0108)**: 0x01=800 … 0x0A=890 DPI en pasos de 10 —
    **el 31 u/mm del driver = el ajuste ~800 DPI del pad (31,5 u/mm)** — y los
    registros 0x0106/0x0107 dan los máximos X/Y REALES del pad (12 bits) — leerlos en
    vez de hardcodear 3200×2198 (aunque la medición del usuario confirma 2198 ✓).
16. **Valores de modo confirmados por spec**: switches {03 00} = Surface Switch (0x57)
    + Button Switch (0x58) ON; mode {03 00} = Input Mode 3 (PTP); buttonType {00 00}
    = clickpad; contact count máx = 3-5 (ELAN absoluto: 5 dedos).
