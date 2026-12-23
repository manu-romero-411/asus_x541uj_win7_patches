# VALORES ORIGINALES COMPLETOS — AsusPTPFilter 11.0.0.14 (RE binaria, reloj 5)

Continuación de `RE_INFORME_VALORES.md` (minighidra) con **verificación binaria
instrucción a instrucción** (capstone sobre `AsusPTPFilter_x64.sys`). Cada valor
lleva VA. Reloj: `RE_TIEMPO_VALORES.log` (inicio 1798053165 = 23/12 19:12:45).

## 1. Mapa completo cfg (FUN_140007EE4, mapper registro→cfg) — NUEVO

Los arrays de 20 dwords del registro (dev+0x1188 flags, +0x11d8 ratios, +0x1228 mins)
se mapean a cfg (sentinel 0xF423F = "sin valor" → default):

| Registro | cfg | Slot | Fábrica | Default código | Nota |
|---|---|---|---|---|---|
| dev+0x1188 | cfg+0x10 | FLAG_0 | 1 | 0 | rama 3-contactos (Fin3) |
| dev+0x118c | cfg+0xc | FLAG_1 | 1 | 0 | **gate rama 2-contactos** (0x14000886f, con cfg+0x88==2) — NUEVO |
| dev+0x1190 | cfg+0x14 | FLAG_2 | 1 | 0 | gate en PRE (movimiento, 0x140009a2c) |
| dev+0x1194 | cfg+0x18 | FLAG_3 | 1 | 0 | se anula si dimensión > 0x295a (10.586) |
| dev+0x1198 | cfg+0x1c | FLAG_4 | 1 | 0 | rama 2-contactos (2ª vía) |
| dev+0x119c | cfg+0x20 | FLAG_5 | 0 | 0 | **rechazo palm por tamaño** (0x1400089e4, con MIN8) |
| dev+0x11d8 | cfg+0x24 | RATIO_0 | 4 | 4 | SPEEDUP_RATIO — **sin consumidor en .text** (verificado por barrido) = legacy |
| dev+0x11dc | cfg+0x28 | RATIO_1 | 7 | 2 | **gain ×7 SOLO en ramas 3-contactos** (0x1400085c7, 0x14000880b) — CORRIGE informe previo |
| dev+0x11e0..11ec | cfg+0x3c/40/44/48 | RATIO_2..5 | 5,5,12,0 | −5,−5,−12,0 (¡NEGADOS!) | SPEEDUPAREA: rect cfg+0x590 deflactado % |
| dev+0x11f0..11fc | cfg+0x2c/30/34/38 | RATIO_6..9 | 10,10,10,0 | −10,−10,−5,0 | TAPPING_DEFLATE: rect cfg+0x580 |
| dev+0x1200..120c | cfg+0x4c/50/54/58 | RATIO_10..13 | 10,10,16,0 | −10,−10,−16,0 | 2ª zona: rect cfg+0x570 |
| dev+0x1210/14/18 | cfg+0x6c/70/74 | RATIO_14/15/16 | 300/100/450 | 100/100/100 | ventanas timing (ms) |
| dev+0x1228 | cfg+0x5c | MIN_0 | 15 | 6 | MOVING_THRESHOLD → cfg+0x550 = MIN0·escala/10 = **46 u** (1,5 mm) |
| dev+0x122c | cfg+0x60 | MIN_1 | 100 | 100 | MAX_SPEEDUP → cfg+0x548 = 310 u; cfg+0x554 = **mitad = 155 u** |
| dev+0x1230 | cfg+0x64 | MIN_2 | 6 | 6 | TAPPING_THRESHOLD |
| dev+0x1234 | cfg+0x68 | MIN_3 | 50 | 40 | margen zona cuadrada: rect cfg+0x5a0 (deflactado MIN3·escala·3/20 ≈ 232 u) |
| dev+0x1238 | cfg+0x558 | MIN_4 | 4 | 6 | micro-movimiento (×escala/10) |
| dev+0x123c | cfg+0x55c | MIN_5 | 4 | 4 | **paso de suavizado: Δ·MIN5·escala/10 = Δ·12,4** (0x140008f57-8f70) |
| dev+0x1240 | cfg+0x560 | MIN_6 | 6 | 6 | banda velocidad inferior → MIN6·escala/10 = 18 u (0x140008a46-8a5e) |
| dev+0x1244 | cfg+0x564 | MIN_7 | 28 | 6 | banda velocidad superior |
| dev+0x1248 | cfg+0x568 | MIN_8 | 10 | 10 | divisor velocidad + umbral tamaño palm (0x1400089ee) |
| dev+0x124c | cfg+0x56c | MIN_9 | 4 | 3 | ganancia ajuste de banda |
| dev+0x1250/54/58/5c | cfg+0x78/7c/80/84 | MIN_10..13 | 10/15/20/24 | 10/15/20/25 | bandas de timing |

**Unidades derivadas (FUN_140007804, verificado en binario)**: escala = cfg+0x54c,
default **31**; derivada = 10·unidades_pad/Δ_mm; cfg+0x540/0x544 = dimensiones mm.

## 2. Algoritmo de posición por informe — COMPLETO (binario) — NUEVO

Estado por contacto id (stride 8 en cfg): raw/previas:
- +0x220/+0x224 = posición cruda actual X/Y (guardada en PRE al leer el informe)
- +0x2c0/+0x2c4 = **posición reportada anterior** (raw+smooth, guardada por el tail)
- +0x1d0/+0x1d4 = **posición de touchdown X/Y** (fija al empezar el contacto)
- +0x400/+0x404 = **smooth X/Y** = delta suavizado acumulado (no posición absoluta)
- +0x450/+0x454 = vel X/Y
- +0x90 = estado (1=nuevo, 2=moviendo, 3=levantado); +0x310 = contador estado;
  +0x360 = modo contacto; +0x388 = contador informes en movimiento

Flujo por informe (FUN_140007C50 → PRE 0x14000977C → GESTOS 0x140008380 → tail):
1. **PRE** (0x140009873-9a1d): por contacto con tip==1: lee raw X/Y del informe;
   - vel_X = smooth_X − reportada_prev_X + raw_X = **Δraw exacto** (¡la fórmula se
     simplifica! reportada_prev = raw_prev + smooth_prev ⇒ vel = raw_now − raw_prev)
   - id nuevo: touchdown(+0x1d0) = raw, reportada(+0x2c0) = raw, smooth = 0
2. **GESTOS**:
   - **3-contactos** (FLAG_0 && n==3, 0x1400085b8/0x1400087fc): smooth += vel×RATIO_1(7),
     clamp [−touchdown, pad−touchdown]; solo mientras cfg+0x5b0 < 50
   - **SPEEDUPAREA** (fuera del rect cfg+0x590, 0x14000892f-895e): smooth = borde_rect − raw
     (reflejo de borde — el "speedup" de los bordes del pad)
   - **suavizado MIN5** (modo contacto 1/3, 0x140008f57-8f70): smooth += Δ·MIN5·escala/10
     mientras cfg+0xec < 10
   - bandas de velocidad (MIN6/MIN7/MIN9), deformación temporal (RATIO_14/15/16)
   - **síntesis del informe** (0x140008fa2-8fee, si cfg[0]==1): 
     **posición_reportada = raw + smooth**, clamp [0, pad]
3. **tail GESTOS** (0x140009642-969d): si nº contactos coincide → informe = reportada
   guardada; con tip==1 → reportada(+0x2c0) = posición del informe (raw+smooth)
4. **POST** (0x1400096D0): limpieza de estado.

**CLAVE PARA "IGUALAR EL PAD"**: el original **no acelera el movimiento normal de 1 dedo**
(RATIO_1 solo existe en las ramas de 3 dedos — barrido binario: 2 usos en todo .text);
la velocidad del cursor en Win10 la pone el **motor PTP de Windows** (CursorSpeed + curva
0x266/267, documentado en RE_INFORME_MOTOR_PTP §3.6-3.10). El original filtra la CALIDAD
del contacto (suavizado, bandas, zonas, timing). v66 en Win7 debe sintetizar ambas mitades.

## 3. Constantes y funciones-algoritmo del original — NUEVO

- **FUN_14000A3FC** = |x| (valor absoluto)
- **FUN_14000A40C(dx,dy)** = **atan2 entero en GRADOS [0..360)** (0x168=360, 0xB4=180,
  0x5A=90, 0x2D=45; tabla atan 46 DWORD en .data 0x140012030, calculada en runtime)
- **FUN_14000A500(p1,p2)** = distancia² (dx²+dy²)
- **FUN_14000A524(rect, punto)** = punto-dentro-de-rect (L@0, T@4, R@8, B@0xC)
- **FUN_14000A54C(rect, L, T, R, B)** = fijar rect
- **FUN_14000A4E8(rect, dL, dT, dR, dB)** = inflar/deflactar rect (zonas por % del pad)
- **Zonas**: cfg+0x570 (2ª zona, RATIO_10..13), cfg+0x580 (TAPPING_DEFLATE, RATIO_6..9),
  cfg+0x590 (SPEEDUPAREA, RATIO_2..5), cfg+0x5a0 (zona cuadrada, MIN_3)
- Umbrales globales verificados: cfg+0x5b0 (contador cuadrático n(n+1)/2 de informes en
  movimiento; gates <50 para gain 3-dedos, >0x14=20 para el camino de timing),
  cfg+0xec (gate <10 del suavizado MIN5), cfg+0x5b8 (habilitado, =1 desde init),
  cfg+0x5bc/0x5c4 (flags de síntesis del informe), cfg[0] (=1 desde init, gate síntesis)

## 4. Correcciones al RE_INFORME_VALORES.md previo

1. **RATIO_1=7 NO es "la ganancia de velocidad" general** — solo se aplica en las ramas
   de 3 contactos (0x1400085c7 y 0x14000880b, únicos usos en .text). El movimiento normal
   de 1 dedo no pasa por ninguna ganancia ×7.
2. RATIO_2..13 se guardan **negados** en cfg (el mapper hace −valor); los rects de zona se
   construyen con FUN_14000A4E8 sobre porcentajes del pad (÷100, magia 0x51EB851F).
3. FLAG_1 = gate de la rama 2-contactos (no "uso suelto"); FLAG_2 = gate en PRE.

## 5. Traslado al driver custom (v66/v43) — implicaciones

- La **velocidad** del pad original en Win10 = motor Windows (CursorSpeed=10→1,0× + curva
  pad 0x266/267) — ya traducido en AJUSTES_DRIVER_ORIGINAL.md (Sensitivity 65→100 + curva
  SmoothMouseXCurve). El gain ×7 del filtro NO afecta al cursor normal.
- **Zonas del original que v66 no replica**: SPEEDUPAREA (reflejo de bordes), 
  TAPPING_DEFLATE (sin toques en bordes), 2ª zona, zona cuadrada MIN3 — candidatos a
  parámetros nuevos del driver si se quiere el comportamiento de bordes ASUS.
- **Suavizado MIN5** (Δ·12,4 durante los primeros 10 informes de contacto) = el
  "arranque suave" del original — candidato a implementar como rampa de inicio.

## 6. Selector de timing y deformación temporal (0x140009270-931e) — NUEVO

Con la métrica de movimiento r8d del contacto y factores r9d/ebx:
- métrica < umbral(MIN12×…) → ventana = **cfg+0x74 = RATIO_16 = 450 ms (ARRASTRE)**
- métrica > MIN10×3×… → ventana = **cfg+0x6c = RATIO_14 = 300 ms (TOQUE)**
- métrica < MIN11×(−3)×… → ventana = **cfg+0x6c = 300 ms**
- resto → ventana = **cfg+0x70 = RATIO_15 = 100 ms (retardo corto)**

Deformación (0x1400092c8-92f1): **tiempo_contacto += ventana × métrica / 300**
(magia 0x51EB851F = ÷100 y 0x55555556 = ÷3) — clamp [0, pad_h];
cfg+0x19c[id] = 1 (decisión aplicada). Confirma §4 del informe previo con la
asignación exacta banda→ventana.

## 7. Máquina de estados del contacto (PRE 0x140009BA0-9c67) — NUEVO

- **Deadzone (0x140009BA0)**: `cmp métrica, cfg+0x550 (46 u); jle skip` — ≤46 u = ruido.
  Es EL umbral que parchea v43. Además: **el paso estado 1→2 (movimiento confirmado)
  exige cfg+0x8c ≥ 2** (¡solo desde el 2º contacto de la sesión! — el 1er toque tras
  arrancar ignora el movimiento; quirk "first touch").
- estado 2: cfg+0x388[id]++ (contador de informes en movimiento del contacto).
  **CORRECCIÓN (verificada 0x140007c8e)**: cfg+0x5b0 se RESETEA A 0 al inicio de CADA
  informe (FUN_140007C50, el procesador) — durante GESTOS su valor = cfg+0x388[id],
  así que el gain ×7 de 3-dedos dura los **primeros 50 informes de movimiento** del
  contacto (≈0,5 s a 100 Hz), no 9.
- **Dirección del movimiento (0x140009bfc-9c47)**: Δ = raw − touchdown; 
  FUN_14000A40C = atan2 en grados [0..360); cuantizado a **16 cubos de 22,5°**
  (×16, magia 0xB60B60B7, >>8) → **FUN_14000A4AC(cubo) → modo del contacto**
  (cfg+0x360[id]): cubos 3-6 → **modo 1**, 7-10 → **modo 2**, 11-13 → **modo 3**,
  14 → **modo 4**, resto → modo 0. Los gates "modo ∈ {1,3}" = **movimiento vertical**
  (el suavizado MIN5 actúa en vertical). Cuadrante Y: raw − touchdown (Y abajo +).

## 8. Síntesis de toque COMPLETA (0x140009cda-9dbc) — NUEVO

Al levantar el contacto (tip 1→0):
1. **Zona cuadrada MIN3** (rect interior {155, 0, pad_w−155, pad_h−155}, margen
   = MIN3×escala/10 = **155 u = 5 mm**; init A54C(pad completo) + A4E8(dL=−m, dR=−m,
   dT=0, dB=−m), magia 0x99999999 = ÷(−10)): si touchdown O posición actual están
   **dentro** del rect interior → se salta la vía 1 (el tap por movimiento solo se
   sintetiza en los bordes/franjas de 5 mm; en el interior manda el tip del firmware).
2. **Vía 1 (movimiento)**: dist²(touchdown, actual) < MIN2×escala (6×31=186 u² ⇒
   **√186 ≈ 13,6 u ≈ 0,44 mm**) → bit de botón (byte+9 del contacto) = 1.
3. **Vía 2 (tiempo, 0x140009d8d)**: si modo dispositivo == 0x0F && cfg+0x738==0 &&
   (ahora − cfg+0x74c) < **500 ms (0x1F4)** → bit de botón = 1.
4. Limpieza: estado = 0.

## 9. Valores sueltos nuevos (verificados en binario)

- **0x96 = 150 u (≈4,8 mm)**: margen de borde `x > pad_w − 150` (0x140009c7c) —
  detección de contacto en el borde derecho.
- cfg+0x7c8 = contador de "modo 3-dedos" (inc en 1→2, dec al levantar, clamp ≥0,
  forzado a 0 si > cfg+0x8c); cfg+0x8c = contactos tracked (inc nuevo / dec levantar).
- cfg+0x5b4, cfg+0x5bc (=1 en 0x1400089ba), cfg+0x5c0 (inc 0x1400089c4), cfg+0x5c4
  (=1 tras gain 3-dedos 0x140008858) = flags de estado del pipeline.
- 0x14000932b-9365: si cfg+0xf4==1 (lo pone el suavizado MIN5) → **fuerza tip=1**
  en contactos con cfg+0x198[id]==1 (síntesis de toque asistida).

## 10. Rama 2-contactos y CIERRE de la cuestión de velocidad (0x140008862-89ba) — NUEVO

Gate: cfg+0x5b8==1 && FLAG_1(cfg+0xc)==1 && cfg+0x88==2 (2 dedos) && cfg+0x5c0==0.
Calcula el **bounding box** de los 2 contactos (cfg+0x5d4=maxX, 0x5cc=minX, 0x5d8=maxY,
0x5d0=minY) y declara **gesto 2-dedos VÁLIDO si span_x < 35%·pad_w y span_y < 25%·pad_h**
(0x140008973-89ba: pad_w·0x23÷100 con magia 0x51EB851F; pad_h>>2). Si es válido →
**cfg+0x5bc = 1** (si no → cfg+0x5c0++). Dentro: chequeo SPEEDUPAREA (rect cfg+0x590).

**★★ CIERRE — la velocidad del cursor en el original:**
La síntesis `posición_reportada = raw + smooth` (0x140008fa2) solo se ejecuta si
`cfg[0]==1 && (cfg+0x5bc==1 || cfg+0x5c4==1)` — es decir, **SOLO con gestos de 2 dedos
válidos (cfg+0x5bc) o tras el gain de 3 dedos (cfg+0x5c4)**. Con **1 dedo el informe
pasa CRUDO** (sin gain ×7, sin suavizado de posición). **Conclusión verificada:
el driver original NO altera la velocidad del movimiento normal de 1 dedo — la
velocidad del cursor en Win10 la produce ÍNTEGRAMENTE el motor PTP de Windows**
(CursorSpeed + curva del pad). Para igualar el pad en v66: emular esa cadena de
Windows (Sensitivity 100 + curva SmoothMouseXCurve — recomendación ya del Anexo v66),
no trasladar el gain ×7 del filtro (que solo existe para gestos de 3 dedos).

## 11. Filtro de bandas de velocidad (0x140008d40-8dba) — COMPLETADO en §23

Acumulador por contacto cfg+0x4a0[id] (init 0 al nacer el contacto): se le suma
una cuantización que depende de **MIN8 (divisor, idiv cfg+0x568)** y del término
**|Δy desde touchdown| × (MIN7−MIN6) × escala** con signo (magias 0x66666667/0x99999999
= ÷10 con signo). Es la "banda de velocidad" que usa la desviación vertical desde el
touchdown. Fórmula fina completa pendiente de cerrar (umbral r12d por confirmar).

## 12. EMISOR (FUN_1400072BC): síntesis de gesto de 2 dedos (0x1400072BC-768a) — NUEVO

**EL ORIGINAL SINTETIZA INFORMES DE 2 CONTACTOS** (no eventos de ratón) para que el
motor PTP de Win10 interprete el gesto. Máquina de estados cfg+0x738 (0→1→2→3) con
cfg+0x73c=2 como disparador:

- **Disparo**: cfg+0x7c8==2 && n_contactos==2 && todos los contactos en estado 2 con el
  **mismo modo de dirección ∈ {1,3} (verticales)** && campo 0x114 del informe ≥ umbral
  (word [dims+0x1794]) && cfg+0x738==0 → cfg+0x73c=2, cfg+0x750=0.
- **Estado 1 (0x1400075d5)**: limpia contactos del informe (tip=0), cfg+0x7c8=cfg+0x8c=0,
  memset(cfg+0x90, 0, 0x28); fija la **geometría canónica del gesto sintético**:
  - modo 1 → Y = pad_h−100; si no → Y = **100 u desde arriba** (0x64)
  - X = **pad_w/2 − 100** y **pad_w/2 + 100** (dos dedos sintéticos, 200 u ≈ 6,5 mm
    de separación, centrados horizontalmente) → cfg+0x754/0x75c/0x758/0x760
- **Estado 2 (0x14000746e)**: reescribe el informe: **n_contactos = 2 forzado**,
  contactos con **tip=1 e ids 1 y 2** (byte +0x12/+0x2a), word [informe+0x1c] = 4;
  si campo 0x114 ≥ umbral y n≥2 → tips=1; si no → tips=0 y cfg+0x738=3.
- **Estado 3**: cfg+0x738=0, cfg+0x748=n, cfg+0x74c = marca de tiempo (FUN_14000A5C8).

**Implicación v66**: el gesto de 2 dedos del original se normaliza a una geometría
canónica {centro±100 u, 100 u del borde} antes de que Windows lo interprete. En Win7
(sin motor PTP) el equivalente es detectar el patrón real (2 dedos verticales modo 1/3)
y sintetizar el evento de ratón correspondiente (scroll / clic derecho) — los umbrales
del patrón ya están en §7 (modos de dirección).

## 13. Funciones auxiliares adicionales del original

- **FUN_14000A5C8** = lectura del reloj (ms) — usada para la ventana de 500 ms del tap.
- **FUN_14000A4AC(cubo_dirección)** = cubo [0..15] → modo (1/2/3/4/0) (§7).

## 14. Informes PTP inyectados en gestos (0x1400076f4-77d5) — CORREGIDO en §26 (no eran "comandos ELAN hw")

El EMISOR construye un buffer de **34 bytes (0x22)** con **tag de informe 0x102** y lo
envía al dispositivo con el escritor HID **FUN_14000E568**. Layout del comando:
`+0x00 word = id de comando; +0x02 dword = parámetro (modo/contador); +0x06 dword =
campo 0x114 del informe (scan time); +0x0a dword = nº contactos o parámetro`.
Comandos identificados:
- **0x1401** — inicio del gesto de 2 dedos (estado cfg+0x738: 1→2), parámetro = campo 0x114
- **0x1402** — mantenimiento del gesto (si cfg+0x748 == cfg+0x8c y contador ≥ umbral),
  parámetro = contador r8d
- **0x1403** — fin del gesto (cfg+0x738 → 0, cfg+0x748 = n), parámetro = campo 0x114
- **0x1407** — informe de estado (¡valor nuevo, no documentado antes!), se emite en el
  cambio de estado con cfg+0x73c = nº contactos y campo 0x114

**Implicación v66**: estos son los comandos que el driver original manda al ELAN1200
durante gestos de 2 dedos. El driver custom puede replicarlos (mismo dispositivo) para
igualar el comportamiento del hardware (p. ej. sensibilidad de palm durante scroll).

## 15. ★★ CURVA DE ACELERACIÓN DE RATÓN DE WINDOWS — AMBOS EJES COMPLETOS (NUEVO)

**Corrección mayor a §3.9 de RE_INFORME_MOTOR_PTP.md**: el "Y = ceros" del binario es
solo el **fallback sin inicializar** de win32kbase. Los valores por REALES de fábrica
(idénticos en XP/Vista/7, documentados en el registro HKCU\Control Panel\Mouse):

**SmoothMouseXCurve** (16.16 fixed-point, 5 puntos de inflexión — velocidades de entrada):
`{0, 0.43, 1.25, 3.86, 40.0}`
hex: `00,00,00,00,00,00,00,00 15,6e,00,00,00,00,00,00 00,40,01,00,00,00,00,00
29,dc,03,00,00,00,00,00 00,00,28,00,00,00,00,00` ✓ (coincide byte a byte con el
fallback de win32kbase raw 0x24da00 — nuestro RE previo era correcto)

**SmoothMouseYCurve** (16.16 fixed-point, 5 puntos — velocidades de salida):
`{0, 1.37, 5.30, 24.3, 568}`
hex: `00,00,00,00,00,00,00,00 b8,5e,01,00,00,00,00,00 cd,4c,05,00,00,00,00,00
cd,4c,18,00,00,00,00,00 00,00,38,02,00,00,00,00`

Semántica (ESR tutorial + Mark Cranness, donewmouseaccel): los puntos (X,Y) son
**velocidad física del ratón → velocidad del puntero**, en 16.16 fixed-point; el primer
punto siempre (0,0); **extrapolación lineal más allá del último punto**. La ganancia
por segmento = Y/X (3,2× a 0,43; 4,2× a 1,25; 6,3× a 3,86; 14,2× a 40).

**Factores de escalado interno por OS** (Mark Cranness): XP = `movimiento × (60/96) ×
curvaY`; Win10 = `movimiento × (96/120) × curvaY` (los valores de registro de Win10 son
los de XP × 100/128 — el resultado final es equivalente). [1](https://www.esreality.com/?a=post&id=1945096) [4](http://donewmouseaccel.blogspot.com/2009/06/out-of-sync-and-upside-down-windows.html)

**⇒ Implementación v66 (rec4 completa)**: emular la curva por tramos con X={0, 0.43,
1.25, 3.86, 40.0} → Y={0, 1.37, 5.30, 24.3, 568} (16.16) sobre la velocidad instantánea
del contacto, con el factor de escala del OS anfitrión. Esto es lo que hace que el
cursor "se sienta" como en Win10 con "Mejorar la precisión del puntero" activado.

## 16. Los 4 qwords de win32kbase raw 0x24d9e0 — CORREGIDO

No son doubles sino **16.16 fixed-point**: 0x111FD/0x42400/0x12FC00/0x1BBC000 =
**{1.070, 4.141, 18.785, 445.4}** — una segunda curva de 4 puntos contigua a la
SmoothMouseXCurve. Sin xrefs directos en .text (acceso indirecto/runtime). Hipótesis:
curva de aceleración secundaria del ratón (umbrales MDA) — pendiente de confirmar.
Bloque acompañante con words empaquetados en 0x24d9a0-0x24d9d8 (0xF4F3/0xF5F6,
pares 0x0013/0x0103/0x0091, 0x006A=106/0x002C=44) = posibles umbrales de aceleración
clásica (MouseThreshold) — pendiente.

## 17. Defaults de TAP-AND-DRAG de Win10 en ninput (0x18000377d / 0x180003ac6) — NUEVO

Dos bloques de inicialización de contexto (idénticos salvo +0x28c) en ninput.dll:

| Campo ctx | Valor | Semántica (HOLD_PARAMETER_*) |
|---|---|---|
| +0x28c | 4 | (solo 2º bloque) |
| +0x290 | 4 | THRESHOLD_START_DISTANCE |
| +0x294 | **500** | ventana hold/drag (ms) |
| +0x298 | 3 | STOP_DISTANCE? (X) |
| +0x29c | 3 | STOP_DISTANCE? (Y) |
| +0x2a0 | **96** | THRESHOLD_START_DELAY (ms) |
| +0x2a4 | **96** | THRESHOLD_MAX_DELAY (ms) |

Confirma el patrón "4×4/500/3,3/96,96" de sesiones previas y **resuelve el cabo
suelto "def 96/96" del bloque de rueda**: esos 96/96 son los delays del HOLD
(tap-and-drag), NO defaults de rueda (los defaults de rueda siguen sin verificar —
§3.12 de RE_INFORME_MOTOR_PTP.md).

**⇒ v66 (drag, el problema del usuario)**: los valores Win10 de referencia para el
doble-tap-y-arrastrar son ventana **500 ms**, delay de inicio **96 ms**, delay máximo
**96 ms**, distancia umbral **4**, distancia de parada **3**. v66 actual:
DragWindowMs=450 (≈, triple coincidencia) + TapHoldMs 200-250 (parche-v43). El delay
de inicio de 96 ms es el candidato a ajustar si el arrastre "muere" al mantener.

## 18. ★★ PALM REJECTION "DELAY ZONE" de Win10 — valores originales (win32kbase 0x1c006cf28) — NUEVO

Clave de registro: `HKLM\Software\Microsoft\Windows NT\CurrentVersion\Windows\Input\DelayZonePalmRejection`
(strings en .rdata 0x20d760-0x20dba8). Lector: función 0x1c006cf28 (init una-vez +
lectura registro con fallback). **Defaults de fábrica verificados en binario**:

| Valor de registro | Default | Significado |
|---|---|---|
| **RejectionEnabled** | **1** | rechazo de palma activo por defecto |
| **DelayZonePalmRejectionThresholdMS** | **175** ms | umbral de tiempo de la "delay zone" |
| **DelayZonePalmRejectionExtensionSizeDips** | **250** dips | extensión de la zona de rechazo (size) |
| **DisableTimeThreshold** | **60000** ms (60 s) | umbral para desactivar temporalmente |

**⇒ v66 (palm, el problema clásico del pad)**: el rechazo de palma de Win10 usa una
"delay zone" con umbral de **175 ms** y extensión de **250 dips** (≈ 2,6 mm a 96 dpi),
activo por defecto, con desactivación temporal a los 60 s. v66 actual: PalmHoldMs=1200
— **mucho más agresivo** (1200 vs 175 ms). Candidato directo: PalmHoldMs ≈ 175-250 ms
+ zona de exclusión en bordes de ~250 dips. Los 4 valores son ajustables vía registro
en el Win7 del usuario (misma ruta HKLM funciona en Win7 si el driver custom los lee).

## 19. Otros nombres de registro del sistema de entrada (win32kbase .rdata)

- `HKLM\...\Windows\Input\...`: **Acceleration.Level** (0x2113c8) y **CapabilityOverride**
  (0x2113a0) — bajo `Software\Microsoft\Windows NT\CurrentVersion\Windows` (lectores en
  0x1c0015462 / 0x1c001558c, movups = construcción de nombre en runtime).
- `PTPEnvironmentThresholds` (0x21fa42) + ETW `EtwTracePTPReadThresholdsStart/Stop`
  (0x280b5b/0x280b7a) = el motor PTP lee umbrales de entorno del dispositivo.
- Nombres FilterKeys (no confundir): MaximumSpeed/TimeToMaximumSpeed/TimeToWait/
  BounceTime/DelayBeforeAcceptance/AutoRepeatRate/AutoRepeatDelay (0x20c848-0x20c958).

## 20. ★★★★ LA INTERFAZ DE REGISTRO ORIGINAL DEL DRIVER ASUS (FUN_14000EA78 + FUN_14000d100) — NUEVO

El driver original NO tiene los parámetros clavados: **los lee del registro con nombres
formateados por índice**. Descifrado completo (binario, 23/12):

**Clave**: `HKLM\SYSTEM\CurrentControlSet\Services\AsusPTPDrv\Parameters\AlgoParameters`
(ruta relativa "AsusPTPDrv\Parameters\AlgoParameters" abierta contra la raíz de
servicio del driver, servicio = AsusPTPDrv).

**4 familias de valores REG_DWORD, 20 entradas cada una** (inicializadas en memoria al
sentinel **999999 = 0xF423F** = "sin valor, usar el default compilado"):

| Familia | Formato de nombre | Destino en cfg | Equivalente en este informe |
|---|---|---|---|
| Flags del algoritmo | **`FLAG_%d`** (0x140010cd0) | cfg+0x1188 | FLAG_5, FLAG_9, FLAG_11, FLAG_14, FLAG_15 |
| Ratios | **`RATIO_%d`** (0x140010d30) | cfg+0x11d8 | RATIO_1=7, RATIO_13=7, RATIO_14=300, RATIO_15=100, RATIO_16=450 |
| Mínimos (décimas de mm) | **`MINIMETER_%d`** (0x140010d50) | cfg+0x1228 | MIN0=15, MIN1=100, MIN2=6, MIN3=50, MIN4=4, MIN5=4, MIN6=6, MIN7=28, MIN8=10, MIN9=3, MIN10-13=10/15/20/24 |
| Dimensiones físicas | **`PHYSICAL_%d`** (0x140010d70) | cfg+0x1278 | dimensiones del pad (pad_w/pad_h/…) |

**Validación cruzada**: los nombres con los que este informe bautizó las constantes
(Min_n, RATIO_n, FLAG_n) **coinciden con los nombres de registro del propio driver**
(MINIMETER_%d, RATIO_%d, FLAG_%d) — la nomenclatura era la correcta desde el principio.
Nota: existe también el formato "R_%d" (0x140010d60) pero **sin ningún xref en .text**
= nombre muerto/sin usar; el real es RATIO_%d.

**Semántica del cargador (FUN_14000d100, verificado instrucción a instrución)**:
1. Para i = 0,1,2,…: formatea el nombre con printf (RtlStringCbPrintfW, 0x140010818)
   → "FLAG_0", "FLAG_1", …
2. Lee el REG_DWORD (FUN_14000d1b4, default 999999).
3. **El bucle termina en el primer índice ausente o con valor 999999** (el sentinel
   corta la lista) → los valores son una LISTA CONTIGUA por familia.
4. Los valores ausentes conservan el default compilado (los MIN/RATIO/FLAG de §1-9).

**⇒ CONSECUENCIAS PRÁCTICAS**:
1. **El usuario puede afinar el pad ASUS original EN CALIENTE (Win10)** creando
   valores DWORD en esa clave — p. ej. `MINIMETER_6=18` (umbral de movimiento 0,6 mm),
   `R_16=450` (ventana de arrastre), `R_1=7` (gain 3-dedos), `MINIMETER_0=15`
   (deadzone 1,5 mm), `FLAG_5=1` (gate de movimiento). Sin reinstalar nada.
2. **Para el driver custom v66**: implementar la MISMA interfaz (4 familias
   FLAG_%d/MINIMETER_%d/R_%d/PHYSICAL_%d bajo `...\Services\elan1200\Parameters\
   AlgoParameters`) da compatibilidad de ajuste 1:1 con el original — el usuario
   podría usar los mismos valores en ambos drivers. Los defaults compilados ya están
   capturados en §1-9 y en la TABLA_IMPLEMENTACION_V66.md.
3. El sentinel 999999 explica por qué el original tolera claves a medias: solo
   sobrescribe lo que el usuario define.

## 21. Suspensión/resume — comparativa de valores (original vs Win10 vs v66) — NUEVO

| Aspecto | Original AsusPTPFilter | Win10 (motor) | v66 actual (código) |
|---|---|---|---|
| Detección de suspensión/resume | `\Callback\PowerState` → evento 14 (S3) / 15 (resume) | PoFx runtime-PM (hidclass: PoFxIdleComponent/SetDeviceIdleTimeout/CompleteDevicePowerNotRequired) | heurística `gap > 1500 ms` en ElanPollDpc (L4572) + hilos |
| Re-inicialización al despertar | callback evento 15 + **50 ms** → restaura cfg (FUN_1400055ac: cfg+0x5b8=1, cfg+0x88=1…) | hidi2c: RESET(0x01)+SET_POWER(0x08) + re-init SpbCx (RE_INFORME_SUSPENSION §6) | escalera ElanRecover L2565: reinicio PnP (ResumeRestart=1, ≤400 intentos) → ElanFastWake → PCI kick (1º y cada 4) → unmap/map → ControllerInit → 50 ms → ProbeAddresses → SET_POWER ON + **60 ms** → EnterTouchpadMode → BusRecovery |
| Esperas | 50 ms post-evento | — | WakeWaitMs = 3000 (1ª) / 300 (resto) |
| Tras 15 intentos | — | — | veredicto "el bloque I2C sigue apagado" (tope RecoverTries=15, L2573) |
| DEVICERESET_NOTIFICATION (IOCTL 0x2B01C0) | **NO lo maneja** (sin string/imm en el binario) — usa su callback propio | **SÍ lo emite hidclass** ("Received IOCTL_HID_DEVICERESET_NOTIFICATION with a cancel routine" 0x21c40, "DeviceResetNotificationFailed" 0x237d3) a sus clientes HID | no aplica (driver propio dueño del PCI) |

**⇒ Recomendación v66 (suspensión)**: el original se re-inicializa en 50 ms tras el
evento 15 — el v66 actual tarda 3000 ms en el primer intento de wake. Bajar el primer
WakeWaitMs a ~300-500 ms y mantener el reinicio PnP (que es lo que enciende el
bloque: el comentario L2401 del propio v66 documenta que **nadie manda D0 al
8086:9d61 al despertar** — coincide con la RE de suspensión). El tope de 15 intentos
puede subirse (el comentario dice "lo intentara otra vez cada 2 segundos, media hora").

## 22. ★★★★ RESUELTO: los 4 qwords de win32kbase 0x24d9e0 = la CURVA Y pre-escalada Win10 — NUEVO

Verificación numérica exacta (16.16 fixed-point, bytes del binario):

| Curva Y (registro, §15) | ×100/128 | qwords 0x24d9e0 (binario) | ¿Coincide? |
|---|---|---|---|
| 0 | 0 | 0 | ✓ |
| 1,37 (0x15EB8) | **1,0703** | 1,0703 (0x111FD) | ✓ EXACTO |
| 5,30 (0x54CCD) | **4,1406** | 4,1406 (0x42400) | ✓ EXACTO |
| 24,3 (0x184CCD) | **18,9844** | 18,9844 (0x12FC00) | ✓ EXACTO |
| 568 (0x2380000) | **443,75** | 443,75 (0x1BBC000) | ✓ EXACTO |

**Los 4 qwords de 0x24d9e0 = la curva SmoothMouseYCurve de fábrica × (100/128),
idéntica bit a bit.** El "posible curva secundaria, pendiente" de §15-16 queda
**CERRADO**: win32kbase lleva AMBAS curvas de fábrica en .data —
**X cruda en 0x24da00** ({0, 0.43, 1.25, 3.86, 40.0} = bytes del registro ESR) e
**Y pre-escalada ×100/128 en 0x24d9e0** — y el loader FUN_1c000e700 (RE_INFORME_MOTOR_PTP
§3.9) aplica/escala los valores de registro en runtime. La asimetría (X cruda, Y
escalada) sugiere que la escala ×100/128 se aplica solo al canal Y en la ruta de
carga — coherente con el "Win10 = XP×100/128" de Mark Cranness (§15).

**⇒ v66 (rec4)**: los valores a clavar en el driver custom son los de REGISTRO
{X: 0, 0.43, 1.25, 3.86, 40.0; Y: 0, 1.37, 5.30, 24.3, 568} + la escala ×100/128 del
canal Y si se emula el comportamiento interno de Win10 (o ×96/120 si se emula la
ruta XP/Win10 de entrada) — documentado en §15 y en TABLA_IMPLEMENTACION_V66.md §A.

## 23. ★★★★ FÓRMULA DEL BAND-FILTER + MAPEO MINIMETER→cfg COMPLETO (0x140008060-0x14000815f + 0x140008d40) — NUEVO

### Mapeo de los valores de registro a los campos cfg (aplicación runtime, 0x140008060)

El bloque 0x14000806a-0x14000815f vuelca las listas de registro (si el valor == sentinel
→ default compilado, cmove; **rcx=100, edx=6, ecx=40→edx=10, ecx=3**):

| Slot de registro | Campo cfg | Default compilado |
|---|---|---|
| RATIO[13] (rbx+0x120c) | cfg+0x6c | 100 |
| RATIO[14] (rbx+0x1210) | cfg+0x70 | 100 |
| RATIO[15] (rbx+0x1214) | cfg+0x74 | 100 |
| RATIO[16] (rbx+0x1218) | cfg+0x78 (cont.) | 100 |
| MINIMETER[0] (rbx+0x1228) | cfg+0x5c | 6 |
| MINIMETER[1] (rbx+0x122c) | cfg+0x60 | 100 |
| MINIMETER[2] (rbx+0x1230) | cfg+0x64 | 6 |
| MINIMETER[3] (rbx+0x1234) | cfg+0x68 | 100 |
| MINIMETER[4] (rbx+0x1238) | cfg+0x558 | 6 |
| MINIMETER[5] (rbx+0x123c) | cfg+0x55c | r8d (reg.) |
| **MINIMETER[6]** (rbx+0x1240) | **cfg+0x560** | **6** |
| **MINIMETER[7]** (rbx+0x1244) | **cfg+0x564** | **10** (ecx=40 → edx=40−30) |
| **MINIMETER[8]** (rbx+0x1248) | **cfg+0x568** | **3** (edx−7) |
| MINIMETER[9] (rbx+0x124c) | cfg+0x56c | 3 |

(Estos cmove son los FALLBACKS de sentinel; los valores compilados completos de cada
familia están en §4-6 — los índices coinciden con los MIN_n ya extraídos: MIN6=6 ✓,
MIN8=10 ✓, MIN9=3 ✓. La diferencia en algún índice es por los dos caminos de lectura:
init FUN_140007C50 vs aplicación runtime.)

### Fórmula del filtro de banda (0x140008d40-0x140008dcf, COMPLETA)

```c
// por contacto id, por informe:
acc = cfg+0x4a0[id];                         // acumulador de banda
acc += (Δ >> 2) / cfg+0x568;                 // Δ en cuartos / MINIMETER[8] (def 3)
Δpos = cfg+0x224[id] − cfg+0x1d4[id];         // pos_actual − pos_touchdown (eje)
umbral = |Δ| × (cfg+0x564 − cfg+0x560) × cfg+0x54c / n_contactos;
//      = |Δ| × (MINIMETER[7]−MINIMETER[6]) × escala / n  (def: |Δ|×4×31/n)
umbral = ajustar_signo(umbral) / 10;          // 0x66666667 (+/10) / 0x99999999 (−/10)
// ⇒ umbral por defecto = |Δ| × 12,4 / n_contactos   (×31×4/10)
// si acc supera el umbral → cambio de banda / evento de velocidad
```

Constantes mágicas verificadas: **0x66666667 = división firmada por 10 (positivos)**
y **0x99999999 = ídem (negativos)** con sar 2 + ajuste de signo (idioma MSVC).

**⇒ v66**: el filtro de banda del original = acumular Δ/4/3 por contacto y comparar
contra |Δ_pos|×12,4/n — implementable directamente en ElanMovePointer como
"banda de velocidad" para decidir cuándo aplicar el gain extra (relacionado con la
curva de aceleración §15 y la rampa MIN5 §2-9). Cierra el "§11 parcial".

## 24. ★★★★ CAUSA RAÍZ DEFINITIVA del "clic derecho muerto" — diferencia de PROTOCOLO (nº contactos) — NUEVO

Análisis de por qué el original no necesita timeout de contacto y v66 sí:

- **Original AsusPTPFilter**: recibe informes **HID PTP (página 0x0D)** vía hidclass.
  Cada informe lleva **nº de contactos (contact count) + tip-switch por contacto** —
  cuando el pad "deja de hablar" de un dedo, el contact count del informe baja y el
  original libera el contacto **en ese mismo informe, sin debounce** (0 ms). El
  filtro de banda lo confirma: `r12d = n_contactos` viene del propio informe (§23).
- **v66 (protocolo raw ELAN, frames propios)**: el pad **no siempre envía el frame
  final con tip-up** (documentado en el propio código, L3331-3334: "The pad does not
  always send a last frame with the tip up: it just stops talking about that
  contact") ⇒ v66 debe SINTETIZAR la liberación por tiempo: `ELAN_CONTACT_STALE_MS
  = 120 ms`. Ese timeout es un artefacto del protocolo raw, no un valor del original.
- **Consecuencia para el clic derecho** (TABLA §H1): al pulsar el botón físico, la
  zona derecha solo se evalúa si hay contacto "vivo" (<120 ms). Si el dedo está
  quieto (el pad calla) → x=−1 → **clic izquierdo**. En el original esto NO ocurre
  porque la posición del contacto se conserva hasta que el contact count baja.
- **⇒ Fix definitivo recomendado para v66** (emular al original a nivel de
  protocolo): (a) para la consulta de posición del botón, usar la **última posición
  conocida del contacto sin ventana de obsolescencia** (el original la conserva hasta
  que el informe dice otra cosa); y/o (b) si el frame ELAN trae campo de nº de
  contactos/tip (revisar el parser de frames de v66), usarlo como el original —
  liberación por contact count, 0 ms. La ventana de 120 ms solo debe gobernar la
  *presencia* del dedo para gestos, no la *posición* para el botón.

## 25. Parser de frames v66 — detalles que cierran el fix del clic derecho y la palma (L3760-3900) — NUEVO

- **Formato del frame ELAN raw (v66)**: un frame POR CONTACTO, con **id de contacto en
  el nibble alto del byte de flags** (`contact = Flags >> 4`) y **bit de tip en el
  propio frame** (`ContactsTip[contact] = tip`, L3893). Bytes 12/13 = **width/height
  del contacto** ("yema 15-50, palma 116-153" — datos de los logs del usuario!).
- ⇒ El tip-up SÍ llega en los frames… **cuando el pad lo envía**. El problema
  documentado (L3331): a veces el pad **omite el frame final con tip-up** ⇒ el
  contacto queda "tip=1" y solo lo mata ELAN_CONTACT_STALE_MS=120. **El fix (a) de
  §24 es el correcto**: para la posición del botón, conservar la última posición
  conocida sin timeout; el stale solo debe gobernar gestos.
- **Palma en v66**: tamaño de contacto `Frame[12]/Frame[13] ≥ PalmSize(110)` → latch
  hasta que el tip baja; si el pad calla, el latch vive **PalmHoldMs (1200 → rec
  250)** y se rompe con PalmBreak=300 u de recorrido real (v51: "the same palm reads
  116 to 153 tall in some frames and as a normal finger in others… up to 1.8 seconds
  apart" — logs reales). El umbral 110 está bien elegido entre yema (15-50) y palma
  (116-153) ✓ — el ajuste fino es el TIEMPO (PalmHoldMs→~175-250, §18), no el tamaño.
- **"Typing wins" (L3878)**: tras una tecla, los tiempos de contacto se dejan
  morir a propósito (TypingGuardMs=200) — diseño deliberado, conservar.

## 26. ★★★★ CORRECCIÓN: FUN_14000E568 = servicio de INYECCIÓN de informes PTP a Windows (no comandos al pad) — NUEVO

Evidencia (binario, 23/12 — llamadores + construcción del payload):

1. **FUN_14000E568** (0x14000e568) es un wrapper mínimo: construye un descriptor
   {device, buffer, size, tag} y llama al callback `[device+0x300]` — el **servicio de
   inyección de informes** (obtenido del stack inferior, guardado en el device).
2. **Dirección = HACIA ARRIBA (Windows/hidclass)**, probado por el llamador
   0x140008346 (función 0x1400081c4, llamada SOLO desde 0x140007e41 = proceso de
   informes): el payload de **tag 0x109, 544 B (0x220)** se construye EN UN BUCLE
   desde el ESTADO DE CONTACTOS VIVO (cfg+0x8c nº contactos, cfg+0x90[id] estado,
   cfg+0xb8[id] flags — 0x14000828c-0x140008327) — datos que solo tienen sentido como
   informe de entrada hacia el host. (544 B = 34 B × 16 contactos de capacidad.)
3. **Llamada de power** 0x14000ec19 (tag 0x10b, 20 B) en la ruta idle/power
   (función 0x14000eb28, llamada desde 0x14000ee33 y 0x14000f507) = informe de
   estado inyectado en transiciones de energía.
4. **⇒ §14 CORREGIDO**: los envíos de 34 B con tag 0x102 y words 0x1401/0x1402/
   0x1403/0x1407 son **informes de entrada PTP inyectados a Windows** (la síntesis
   del gesto 2-dedos que §12 describe: "reescribe informe: n=2 forzado, tips=1,
   ids 1/2, word[+0x1c]=4") — NO comandos al hardware ELAN. El "inicio/mantenimiento/
   fin/estado de gesto" son CÓDIGOS DE GESTO dentro del informe inyectado.
5. ** mapa completo del servicio de emisión del original** (5 llamadores):
   | Emisión | tag | tamaño | origen | destino |
   |---|---|---|---|---|
   | informe normal de contactos | 0x109 | 544 B | proceso de informes (0x140007e41→0x1400081c4) | Windows |
   | gesto 2-dedos (inicio/mant/fin/estado) | 0x102 | 34 B | EMISOR FUN_1400072BC (0x140007787/0x1400077d0/0x140007d95) | Windows |
   | estado en power/idle | 0x10b | 20 B | ruta power (0x14000ee33/0x14000f507→0x14000eb28) | Windows |

**⇒ v66**: esto valida el diseño del driver custom (ElanInjectMouse = inyección de
ratón hacia Windows) y aclara que el original **no habla "comandos de gesto" con el
pad**: TODO el trabajo de gestos es síntesis de informes hacia el host. Los comandos
reales al hardware ELAN son solo los de init/power (HIDI2C SET_POWER etc., §21).

## 27. ★★★★ SCROLL 2-DEDOS DEL ORIGINAL — valores completos (0x14000746e-0x1400075a0) — NUEVO

La síntesis de scroll del original (informe PTP inyectado, tag 0x102, 34 B) — TODO
verificado instrucción a instrucción:

| Parámetro | Valor original | Instrucción |
|---|---|---|
| **Paso de scroll por informe** | **±0x14 = ±20 unidades** (por eje, en los campos de posición del informe sintetizado) | 0x14000752f/0x14000753f: `add dword [rbx+0x758], 0x14` / `−0x14` (y +0x760 ídem) |
| Dirección | cfg+0x744==1 → +20, si no → −20 | 0x140007526 |
| Umbral de inicio Y mantenimiento | `[rdi+0x114] >= word[[device+0x268]+0x1794]` | 0x1400073a1/0x14000748d/0x14000750c |
| nº contactos forzado en el informe | 2 (`byte [rdi+0xa] = 2`) | 0x140007489 |
| Campos de gesto en el informe | `word [rdi+0x1c] = 4`, `word [rdi+0x34] = 4`, tips/ids forzados (§12) | 0x1400074c8/0x1400074e5 |
| **Clamp del acumulador** | tope sup = `word[[device+0x268]+2]`; **si se pasa → reset a 100 (0x64)**; si baja de 0 → reset a **max−100** | 0x140007554-0x1400075a0 |
| Duración del gesto | mientras `[rdi+0x114] >= umbral` y nº contactos ≥ 2; si no → fin (estado 3) | 0x1400074a3-0x1400074ba |

**Interpretación**: el original NO inyecta muescas de rueda — inyecta un informe PTP de
2 contactos cuyas POSICIONES avanzan **20 unidades por informe**; Windows convierte
ese desplazamiento en scroll. A ~80 Hz del pad ⇒ **1600 u/s ≈ 51 mm/s de scroll**
continuo, con reset de posición al llegar a los topes (100 / max−100).

**⇒ v66**: ELAN_SCROLL_NOTCH=60 u/muesca (L1925) es la traducción a rueda de este
scroll continuo — el equivalente original sería **±20 u por informe** como paso de
scroll (el doble de fino que 60: el original manda 20 u por informe y el SO
acumula). Para igualar la "sensación" del original: reducir el notch efectivo a
~20-30 u o inyectar rueda con más frecuencia. El umbral de arranque del gesto está
en `[device+0x268]+0x1794` y el tope del recorrido en `[device+0x268]+2` (word) —
campos del sub-objeto de información del pad (pad info).

## 28. Clic derecho: quién decide la zona en cada SO (cierre del hilo) — NUEVO

- **Win10 + driver original**: el AsusPTPFilter **NO implementa zonas de clic** —
  pasa los bits de botón del pad tal cual. La lógica "clickpad" (pulsar en la franja
  inferior-derecha = clic derecho) la implementa **el stack PTP de Windows** (el
  design guide de Microsoft para clickpads: zona de botones inferior partida al 50%).
  Por eso no hay código de zonas en el binario original.
- **Win7 + driver custom v66**: no hay stack PTP de Windows que valga — v66 presenta
  un **ratón** a Windows (elan1200_rdesc.h: usage page 0x01/usage 0x02 = mouse, 80 L)
  y la zona es 100% suya: `RightZone=50%` (mitad derecha) + `ButtonBand=85%` (franja
  inferior) = **los valores estándar clickpad de Windows** ✓ bien elegidos. El "clic
  derecho muerto" NO era un problema de valores de zona sino de **obsolescencia de la
  posición del contacto** (§24/§25): 120 ms de ventana mataban la posición antes de la
  pulsación. Fix: conservar la última posición conocida para la consulta del botón.

## 29. ★★★★ Bloque COMPLETO de defaults de InteracciónContext en ninput.dll (0x1800036d3-0x18000380f) — NUEVO

La misma función de init que los HOLD (§17) fija TODOS los defaults de contexto de
interacción de Win10 — capturado instrucción a instrucción:

| Offset ctx | Valor | Interpretación |
|---|---|---|
| +0x1a0 | **200** | ms (familia tap/traducción — ¿tiempo umbral de tap?) |
| +0x1a8 | **450** | ms ← **¡la ventana de arrastre 450 aparece también en ninput!** (triple coincidencia con RATIO_16=450 del original y DragWindowMs=450 de v66) |
| +0x1ac..+0x1d0 | pares {1,−1, 1,−1, …} | inicialización de rangos de parámetros |
| +0x200/+0x210 | r14d / 1 | flags de contexto |
| +0x208 | **double 1.0** (0x3FF0000000000000) | **factor de escala de velocidad del cursor = 1,0** (CursorSpeed por defecto) |
| +0x284 / +0x288 / +0x28c / +0x290 | **4, 4, 4, 4** | umbrales de distancia (familia tap/hold) |
| +0x294 | **500** (0x1F4) | ventana hold/drag (ms) |
| +0x298 / +0x29c | **3, 3** | distancias de parada (X/Y) |
| +0x2a0 / +0x2a4 | **96, 96** (0x60) | delays de inicio y máximo del hold (ms) |
| +0x2a8.. | pares {1,−1,…} | segunda familia de parámetros |
| +0x2f0 / +0x300 | r14d / 1 | flags |

**Notas**: (1) la familia HOLD completa = {4,4,4,4,500,3,3,96,96} en +0x284..+0x2a4
(nueve valores — el "4×4/500/3,3/96,96" de sesiones previas era un subconjunto);
(2) el "def 96/96" del bloque de rueda = estos delays de hold, confirmado (§17);
(3) **double 1.0 en +0x208** es la evidencia en binario de que Win10 usa factor 1,0
por defecto (coherente con CursorSpeed=10 → factor 256=1,0×, §3.6 MOTOR_PTP).
(4) El mapeo exacto valor→enum HOLD_PARAMETER_* queda pendiente de confirmar vía los
IDs del setter (como se hizo con la rueda, §3.12) — los VALORES están capturados.

## 30. Defaults adicionales de ninput + getters de contexto (0x180003879-0x1800038d6, 0x180007de0) — NUEVO

- Tercer bloque de init de contexto (variantes por tipo de dispositivo):
  **+0x198 = 50**, **+0x184 = 560**, **+0x19c = 300**, **+0x1f0 = 300**;
  variantes del par +0x1a0/+0x1a8: **{17, ctx+0x188}** y **{170, ctx+0x188 × 10}**
  (la 2ª calcula ×10 — 0x1800038c3: `lea eax,[rcx+rcx*4]; add eax,eax`).
  ⇒ ninput tiene VARIOS contextos de interacción con defaults propios (probablemente
  PTP / legacy / touch); los valores base quedan capturados.
- **Getter confirmado**: `0x180007de0: mov eax,[rcx+0x2a0]; ret` = accessor del
  hold start delay ⇒ **+0x2a0 = THRESHOLD_START_DELAY (96 ms por defecto)** ✓
  (semántica corroborada por el uso, no solo por la posición en el init).

## 31. ★★ Parámetros CLÁSICOS de ratón de Windows en win32kbase (0x1c02492a0) — NUEVO

- **Defaults verificados en .data** (0x1c02492a0-0x1c02492b8):
  **MouseSpeed = 1** ("mejorar precisión del puntero" ACTIVADO por defecto),
  **MouseThreshold1 = 6**, **MouseThreshold2 = 10** — los valores clásicos de
  aceleración por tramos de Windows (los del algoritmo "2× al superar T1, 4× al
  superar T2"). Junto a ellos, una tabla de punteros a sub-estructuras
  (0x1c0249a50, 0x1c0254f40, …) del bloque de parámetros de ratón.
- **Nombres de registro localizados** (UTF-16, ¡en la sección **.rsrc**!):
  `MouseThreshold1` (0x29233c), `MouseThreshold2` (0x292364), `MouseSpeed` (0x29238c),
  `MouseHoverWidth/Height/Time` (0x292ba0-0x292bf4), `MouseSensitivity` (0x293810),
  `MouseTrails` (0x2938dc), **`SmoothMouseXCurve` (0x2938fc), `SmoothMouseYCurve`
  (0x293928)** — los nombres reales de registro de las curvas de §15.
- **Explica el callejón sin salida "0 xrefs LEA"**: estos nombres viven en .rsrc
  (tabla de recursos) y se cargan vía APIs de recursos, no con LEA rip-rel — por eso
  los barridos de xrefs en .text daban 0. Los default de MouseSensitivity/MouseHoverTime
  no están estáticos en .data (se inicializan en runtime).
- **⇒ v66 / rec4**: el modo clásico de Windows (sin "mejorar precisión") usa
  exactamente {MouseSpeed=1, T1=6, T2=10} — si el driver custom quiere emular el
  comportamiento "clásico" además del de curvas suaves (§15), estos son los valores.

## 32. Acceleration.Level — default y rango (win32kbase 0x1c00dbaae) — NUEVO

- **Default = 0** (si el valor de registro no existe: `xor ebx,ebx` en el camino
  0x1c001557b → return 0).
- **Clamp = 5** (0x1c00dbaae: `mov eax,5; cmp edi,eax; cmova edi,eax` — el valor
  leído se limita a **máximo 5**).
- ⇒ `HKLM\...\Windows\Acceleration.Level` (REG_DWORD): 0-5, por defecto 0. Nivel de
  aceleración del puntero ajustable por registro (nombres en .rsrc, §31).

## 33. Formato del informe ENTRANTE + modo clásico de aceleración (0x140009ff4, 0x1c02492a0) — NUEVO

- **Informe entrante del pad (parseado por el original, 0x140009ff4+)**: cabecera
  0x11 B + **n registros de contacto de 24 B (stride 0x18)**: `+0x11+i·0x18` = id/flags,
  `+0x12+i·0x18` = tip (byte, 0 = sin contacto), `+0x1d+i·0x18` = estado, `+0x28+i·0x18`
  = datos (copiados como qwords). nº de contactos en `byte [informe+0xa]`.
  Estados por contacto en cfg+0xc4[id] (dword) y cfg+0xb8[id] (byte; comparado con
  **0xfa=250** como marca). Los informes inyectados de salida usan registros de 34 B
  (§26/§27) ⇒ el original **transforma el formato** (raw 24 B/contacto → PTP 34 B).
- **Modo clásico de Windows (sin "mejorar precisión")** — valores verificados en
  .data de win32kbase (§31): **MouseSpeed=1, MouseThreshold1=6, MouseThreshold2=10**;
  algoritmo clásico (fuentes ESR/Cranness ya citadas en §15): si Δ > T1 → ganancia 2×,
  si Δ > T2 → ganancia 4× (por eje, con los umbrales 6 y 10 en unidades de movimiento
  de ratón). Acceleration.Level = 0 por defecto, clamp 0-5 (§32).

## 34. Ciclo de vida del contacto en el original — enum de estados + liberación por salto (0x140009e80) — NUEVO

- **Enum del byte de estado por contacto (cfg+0xb8[id])**: `0` = activo,
  **`0xfa` (250)** = liberado por salto tipo A (marca de informe **0x1fa = 506**),
  **`0xfc` (252)** = liberado por salto tipo B (marca **0x1fc = 508**),
  **`0xff` (255)** = libre/inicial (escrituras en 0x14000960a, 0x140009ec1/9ef5/9f99/9fcd,
  0x140009b59/9b98). **Dos mecanismos de liberación por distancia con dos umbrales
  distintos** (0x1400095c0: umbral ebx del bucle de contactos → 0x1fa/0xfa;
  0x140009e80: umbral word[pad_info+2] → 0x1fc/0xfc) — ambos por datos del informe.
  Estados de la máquina por contacto (cfg+0x90[id]): 0-2 activos, **3 = liberado** (§7).
- **Liberación por SALTO de posición (0x140009e80-0x140009ef5)**: si el movimiento del
  contacto supera un umbral derivado de `word[[pad_info]+2]` (imul + ajuste de signo)
  → el contacto se libera EN EL ACTO: `cfg+0x90[id] = 3`, `cfg+0x88--` (contador de
  activos), `informe_salida[+0x1c] = 0x1fc` (508), `cfg+0xb8[id] = 0xfc`.
- **⇒ Confirmación definitiva de §24**: la liberación de contactos del original es
  **100% guiada por los datos del informe** (tip=0 en el informe, o salto de posición
  por encima del umbral) — **no hay ningún timeout de obsolescencia**. El
  ELAN_CONTACT_STALE_MS=120 de v66 es un artefacto de su protocolo raw; para emular
  al original, la posición del contacto debe conservarse hasta que el informe diga
  tip=0 o se supere el umbral de salto. **Recomendación concreta de implementacion
  para v66**: añadir un "umbral de salto" (p. ej. >X unidades entre frames) que
  libere el contacto como hace el original, y usar la última posición conocida para
  la consulta del botón (fix H1).

## 35. Síntesis de tap del original — el botón es SIEMPRE izquierdo (0x140009d40) — NUEVO

- **Vía 1**: si el contacto está dentro del rect interior (A524) **y**
  `dist²(actual, touchdown) < cfg+0x64 × cfg+0x54c` = **MINIMETER[2] × escala =
  6 × 31 = 186 u²** (√186 ≈ 13,6 u ≈ 0,44 mm de movimiento máximo) →
  `informe_salida[+9] = 1`.
- **Vía 2**: si `word[[device+0x268]+0xcc] == 0xF (15)` (capacidad/modo del pad) y
  cfg+0x738 == 0 y `(reloj() − cfg+0x74c) < 500 ms` → `informe_salida[+9] = 1`.
- **`informe[+9] = 1` = bit de botón 1 = CLIC IZQUIERDO, siempre.** El original solo
  sintetiza taps como clic izquierdo; el clic derecho en Win10 lo genera el stack PTP
  de Windows a partir del botón físico del clickpad en la zona derecha (§28).
- Tras sintetizar: `cfg+0x90[id] = 0` (estado del contacto reseteado) y
  `cfg+0xb8[id] = 0` (marcador limpio).

## 36. Gesto de 3 dedos (gain ×7) — mecanismo completo (0x140008572-0x14000861f) — NUEVO

```c
// gates: nº contactos > 0; por contacto (informe, stride 0x18):
//   estado(cfg+0x90[id]) == 2 (activo)
//   modo(cfg+0x360[id]) ∈ {1,3}     (movimiento VERTICAL, §7)
//   cfg+0x5b0 < 50                  (primeros 50 informes de movimiento, §10)
// entonces:
//   cfg+0x404[id] += cfg+0x454[id] × cfg+0x28     // × RATIO_1 = 7
//   clamp sup: word[[pad_info]+2] − cfg+0x1d4[id]  // pad_h − touchdown
//   clamp inf: −cfg+0x1d4[id]
// al terminar el bucle: cfg+0x5c4 = 1 (flag de gain 3-dedos aplicado)
```

**Interpretación**: el "gain ×7 de 3 dedos" del original NO es un simple multiplicador
de velocidad del puntero: es un **acumulador de POSICIÓN suavizada que avanza 7× más
rápido** (pos += delta × 7), acotado al recorrido físico del pad (pad_h − touchdown),
activo solo con contactos verticales y solo durante los primeros 50 informes de
movimiento (~0,5 s). Es el modo de **arrastre/scroll rápido de 3 dedos** del ASUS.
**⇒ v66**: el equivalente sería multiplicar el delta de scroll (o la velocidad del
puntero) ×7 durante los primeros ~50 informes de un gesto de 3 dedos verticales —
v66 actual: el 3er dedo se IGNORA por completo (ElanGiveUpToFirstFinger, L3776) —
el original le da un uso: movimiento rápido vertical. Valor a imitar si se quiere
paridad de gestos (RATIO_1=7, umbral 50 informes, clamp al rango del pad).

## 37. ★★★★ RESPUESTA DEFINITIVA: el original NO modifica la velocidad del puntero (0x1400081c4-0x140008346) — NUEVO

El constructor del informe normal inyectado (tag 0x109, 544 B, §26) **copia los campos
de posición X/Y del informe entrante VERBATIM** (`mov eax,[rcx+3]→dest`, `mov eax,
[rcx+7]→dest`, 0x1400082f1-0x140008304) — solo parchea los bytes de estado (+0xb/+0xc:
flags de contacto, quirk cfg+0x8c, marca 0xfa, estado==3). Los acumuladores de
posición suavizada (cfg+0x400/0x404) son para la matemática INTERNA de gestos, no se
inyectan como posiciones.

**⇒ La velocidad del cursor en el portátil con el driver ASUS original = datos CRUDOS
de posición del pad × stack PTP de Windows × curvas de aceleración de Windows (§15).**
El AsusPTPFilter **no añade ninguna ganancia, suavizado ni límite de paso al puntero**.

**⇒ Para v66 (la "hiper-sensibilidad" del usuario, respuesta definitiva)**: el original
no hace NADA de lo que v66 añade (Sensitivity=65, EMA Smooth=40, clamp MaxStep=400 —
inventos de v66 necesarios en Win7 porque no hay stack PTP). Para igualar el tacto del
original: **Sensitivity=100 (gain 1,0 sobre los datos crudos)**, suavizado mínimo o
nulo, y dejar que la emulación de la curva de Windows (rec4, §15/§22) haga la
conformación de velocidad. El .reg recomendado ya incluye Sensitivity=100 ✓.

## 38. Interfaz hardware del pad ELAN1200 — registros y comandos (elan1200.h, elan1200.c L2815) — NUEVO

**Mapa de registros ELAN (I2C, dirección 0x15; alt 0x2C)**: HID_DESC=0x0001 (30 B),
REPORT_DESC=0x0002 (356 B), INPUT=0x0003, COMMAND=0x0005, DATA=0x0006; entrada máx
16 B (2 B long + id + payload). Informes: **TOUCH=0x04, MOUSE=0x01, FEATURE_0D=0x0D**.

**Comandos HIDI2C**: RESET=0x01, GET_REPORT=0x02, SET_REPORT=0x03, GET_IDLE=0x04,
SET_IDLE=0x05, GET_PROTOCOL=0x06, SET_PROTOCOL=0x07, SET_POWER=0x08; tipos
NONE=0/INPUT=1/OUTPUT=2/FEATURE=3; **POWER_ON=0x0000, POWER_SLEEP=0x0001**.

**Entrada en modo touchpad del pad (ElanEnterTouchpadMode, valores exactos)**:
- FEATURE 0x05 «switches» = **{0x03, 0x00}**; FEATURE 0x07 «button type» = **{0x00, 0x00}**
  (¡clickpad!); FEATURE 0x03 «mode» = **{0x03, 0x00}** (modo PTP/touchpad).
- Secuencia completa con delays 60/60 ms; en frío: SET_POWER SLEEP → 300 ms →
  SET_POWER ON → 400 ms → mode → 120 ms. (Referencia original Win10: hidi2c RESET +
  SET_POWER + re-init SpbCx, §21.)

**PCI/LPSS**: vendor 0x8086, device **0x9D61** (I2C1, 00:15.1 — el touchpad), alt 0x9D60;
LPSS privados: BASE=0x200, RESETS=0x204 (FUNC_IDMA=0x7), CAPS=0x2FC; SCL_HCNT=0x208.
**Otros defines v66**: ELAN_RECOVER_AFTER=50 lecturas fallidas, ELAN_READ_FAIL_STOP=3,
ELAN_TAP_SETTLE_MS=200 (sin tap justo tras muesca de rueda), ELAN_SCROLL_NOTCH=60.

## 39. ★★★ VALORES MEDIDOS REALES del pad del usuario (PCGRANDE-WIN7.txt, DebugView) — NUEVO

Datos de primera mano de la máquina del usuario (log de 546 líneas, v66 en modo legacy):

| Magnitud | Valor medido | Constante v66 | ¿Coincide? |
|---|---|---|---|
| **Frecuencia de informes** | **100 Hz exactos** (35 informes en 0,35 s, Δt=10 ms) | comentarios dicen ~70 Hz | **CORREGIDO: 100 Hz** |
| **Resolución del pad** | X hasta 3157 (de 3200), **Y hasta 2198 exacto** | ELAN_PAD_WIDTH=3200 / HEIGHT=2198 | ✓ EXACTO en Y |
| Espacio de coordenadas visto | X 542-3157, Y 356-2198 | — | pad 3200×2198 u ≈ 103×71 mm (31 u/mm) ✓ |
| Formato informe TOUCH | id=0x04, 16 B: `04 FL Xlo Xhi Ylo Yhi ...` | ELAN_REPORT_TOUCH=0x0004, 16 B | ✓ |
| Byte de flags | 0x03 (contacto 0, tip DOWN), **0x13 (contacto 1, tip DOWN)**, 0x01 (contacto 0, tip UP) | contact = Flags>>4, tip bit | ✓ |
| Formato informe MOUSE | id=0x01, 6 B: `01 00 X Y 00 00` | ELAN_REPORT_MOUSE=0x0001 | ✓ |
| **Identidad del pad** | **ELAN VID 04F3 PID 3045 ver 0011** (desc. HID: 30 B, 0x0100, informe desc 356 B @0x0002, input @0x0003 máx 16, cmd @0x0005, data @0x0006) | código cita PID 0xB05 | **CORREGIDO: PID real 3045** (04f3:3045) |
| I2C DesignWare | type 0x44570140 ver 0x3132312a, IC_CON 0x63, SCL HCNT 0x208 / LCNT 0x258, SDA hold 0x40, fifo 64 | ELAN_SCL_HCNT=0x208 | ✓ |
| LPSS | resets 0x204: 0→0x7 (FUNC_IDMA), caps 0x2fc=0x01, BAR0 0xef336000 (4 KB) | LPSS_PRIV_* | ✓ |
| Descriptor nativo | empieza `05 01 09 02 a1 01` = **RATÓN** (no PTP); el modo PTP se entra con FEATURE 0x03={03 00} (§38) | "expect 05 01 09 02 a1 01" | ✓ |
| Botón físico | `physical buttons 0x00 -> 0x01 (tip up)` — el pad tiene UN solo switch | §H1 de TABLA (botón único) | ✓ |

**⇒ Correcciones para v66**: (1) la frecuencia real del pad es **100 Hz** (los
cálculos de velocidad/curva deben usar 100 Hz, no 70); (2) el PID real del pad del
usuario es **0x3045** (no 0xB05 — revisar la detección si filtra por PID); (3) la
resolución 3200×2198 queda **confirmada por medición directa**.

## 40. Sesión real del usuario: frames de botón, tamaños de contacto y contadores (PCGRANDE) — NUEVO

- **Frame de botón completo (16 B, real)**: `10 00 04 FL Xlo Xhi Ylo Yhi ?? ?? B1 B2 W H 00 00`
  — ej. `10 00 04 03 1b 02 fc 07 15 37 01 00 1c 35 00 00`: byte0=0x10 (longitud?),
  byte1=0x00, byte2=0x04 (id TOUCH), byte3=flags (0x03 contacto0 / 0x13 contacto1),
  X=0x021b=283, Y=0x07fc=2044, bytes8-9 (0x3715), bytes10-11 = estado de botón
  (0x0000/0x0001/0x0101), **bytes12-13 = tamaño de contacto: W=0x1c=28, H=0x35=53**
  (¡confirma §25: Frame[12]/[13] = width/height!).
- **Tamaños de contacto medidos**: yema típica **28×53** (el comentario del código decía
  "15 a 50" — la yema real del usuario llega a 53 en altura en el borde) — **PalmSize=110
  está a ~2× de la yema real, bien puesto**.
- **Contadores de la sesión real** (v42/43-era): `reports=1500 touch=1500 injected=1067
  clicks=6 wheel=0 rclick=0` — **inyección 71% de los informes táctiles** (el resto
  filtrado por gates) y **rclick=0 en TODA la sesión** = el "clic derecho muerto" del
  usuario confirmado en datos reales.
- **Informe MOUSE crudo (6 B)**: `BB 00 XX YY 00 00` (BB = bits de botón: 0x01 izq,
  0x02 der; X/Y = deltas con signo) — ej. `02 01 2c 55 00 00`.

## 41. Recarga del driver, contadores finales y gate de frames (PCGRANDE L395-522) — NUEVO

- **Contadores finales de la sesión real**: `reports=5100 touch=5100 injected=3278
  clicks=31 wheel=38 rclick=7 finger=1` — **el clic derecho SÍ funcionó 7 veces** en la
  sesión tardía (y 0 en la temprana) — intermitente, coherente con el bug de
  obsolescencia de posición (§24/§25: depende de si el dedo está "vivo" al pulsar).
  **Rueda: 38 muescas** (el scroll 2-dedos funcionaba). Inyección global: 64%.
- **Recarga del driver (DriverUnload 112,58 s → DriverEntry 132,32 s, 20 s)**: el pad
  volvió solo — "already in D0", descriptor leído OK, y **"v38: pad already in
  touchpad mode, nothing written, resuming"** — **el pad CONSERVA el modo touchpad
  entre recargas del driver** (no hay que re-escribir los FEATURE de modo, §38).
- **Gate de vida del pad**: 30 lecturas → 29 frames distintos id 0x04 (0 mouse);
  frames a ~21 ms durante el gate (~48 Hz en el arranque) y 100 Hz en régimen (§39).
- **Lectura de modo al entrar**: `stored 0x03 on entry -> len 5: 05 00 03 03 00` y
  `stored 0x05 -> 05 00 05 00 00` — los FEATURE 0x03/0x05 leídos devuelven 5 B
  (long + id + datos).

## 42. ★★★★ GUÍA OFICIAL ELAN I2C TOUCHPAD (2012, Elan Microelectronics) + spec PTP Microsoft — NUEVO

Fuente: "Elan I2C Touch Pad Programming Guide" (Tom Lin, Elan, LKML 05/2012 —
Documentation/input/elantech_i2c.txt) + Microsoft "Windows Precision Touchpad
Collection" (learn.microsoft.com). **Valores oficiales de fábrica del pad:**

### Guía ELAN (documento oficial del fabricante del pad)
| Elemento | Valor oficial | ¿v66? |
|---|---|---|
| Protocolo | HID over I2C v0.91; I2C addr **0x15**; bus **400 kbit/s** | ✓ ELAN_I2C_ADDR=0x15 |
| Modos | ratón estándar + absoluto; **máx 5 dedos en absoluto** | ✓ |
| Comandos (reg 0x0005) | **0x0800 Wake/Enable, 0x0801 Sleep/Disable, 0x0100 Reset**; tras reset el pad escribe 0x0000 en input y afirma INT | HIDI2C SET_POWER ON/SLEEP (0x08, 0x0000/0x0001) |
| Regs extensión | 0x0100 versión protocolo (0x91), 0x0101 Module Unique ID, 0x0105 trazas X/Y, **0x0106/0x0107 = X/Y Abs Max (12 bits, ≤4095)**, **0x0108 = DPI X/Y**, **0x0300 = TP Driver Control (0x0000=ratón, 0x0001=absoluto)** | v66 hardcodea 3200×2198 — **los registros 0x0106/0x0107 dan los valores REALES leíbles** |
| **Tabla DPI oficial (reg 0x0108)** | **0x01=800, 0x02=810, 0x03=820, 0x04=830, 0x05=840, 0x06=850, 0x07=860, 0x08=870, 0x09=880, 0x0A=890 DPI** | **¡31 u/mm del driver = ajuste ~800 DPI del pad (800/25,4=31,5)!** |
| Paquete absoluto (28 B, ID 0x5d) | Byte2 = FT5..FT1 (bits de 5 dedos) + MB/RB/LB; por dedo (5 B): X high(nibble)\|Y high(nibble), X low, Y low, **MKY\|MKX (nibbles 4 bits = anchura del dedo)**, **H (8 bits = presión)**; byte28 = CRC-8 (0x00) | linaje de Frame[12]/[13] (W/H) de v66 ✓ |
| **★ Paquete final** | **"After all finger left the touchpad and button released, it will send the last packet to inform the host"** (ceros, FT=0, botones=0) | **¡la spec dice que el pad SIEMPRE envía el frame final!** — el "a veces no lo envía" de v66 (L3331) contradice la spec (¿fallo de polling en modo PTP?) |
| Descriptor referencia | ID 0x01 ratón 3 B (2 botones, X/Y ±127) + Feature vendor 0x0f/0xc5 (256 B) + ABS ID 0x5d (28 B); HID desc: 30 B, 0x0100, report desc 79 B, regs 0x0002/0x0003/0x0005/0x0006, VID 0x1267 PID 0x0001 | el pad del usuario: VID **0x04f3** PID **0x3045**, desc **356 B**, touch ID **0x04** (firmware más nuevo) |

### Spec Microsoft PTP (learn.microsoft.com) — valores obligatorios
- **Contact Count máximo (usage 0x0D/0x55): mínimo 3, máximo 5 contactos concurrentes.**
- **Button type (usage 0x0D/0x59): clickpad (deprimible) vs pressure-pad** — el pad
  del usuario declara clickpad (v66: buttonType {00 00} = clickpad ✓).
- **★★ "When a contact is being reported with the tip switch clear, the (X, Y)
  location being reported should be the same as the last position reported with the
  tip switch set."** — **LA SPEC PTP EXIGE conservar la última posición con tip=0** —
  el fix H1 de v66 (última posición conocida + liberación por datos) es CUMPLIMIENTO
  DE ESPECIFICACIÓN, no solo emulación del original (§24/§34).
- **Function Switch (usages 0x57 Surface Switch / 0x58 Button Switch)**: "Windows and
  Linux set both to 1 together with **Input Mode 3**" ⇒ los valores de v66
  **switches {03 00} = Surface+Button ON** y **mode {03 00} = Input Mode 3 (PTP)**
  quedan confirmados por especificación (fuente: VoodooI2C PR #82 + spec MS).

## 43. Enum oficial HOLD_PARAMETER (interactioncontext.h) + cierre del mapeo (mingw-w64) — NUEVO

```c
typedef enum HOLD_PARAMETER {          // interacción "press and hold" de Win8+
    HOLD_PARAMETER_MIN_CONTACT_COUNT     = 0,
    HOLD_PARAMETER_MAX_CONTACT_COUNT     = 1,
    HOLD_PARAMETER_THRESHOLD_RADIUS      = 2,
    HOLD_PARAMETER_THRESHOLD_START_DELAY = 3,
} HOLD_PARAMETER;
typedef enum INERTIA_PARAMETER {       // inercia (scroll/fling)
    INERTIA_PARAMETER_TRANSLATION_DECELERATION = 1,
    INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT = 2,
    INERTIA_PARAMETER_ROTATION_DECELERATION = 3,
    INERTIA_PARAMETER_EXPANSION_DECELERATION, INERTIA_PARAMETER_EXPANSION_EXPANSION, ...
} INERTIA_PARAMETER;
```

**Cierre del mapeo de §29**: la familia HOLD pública tiene 4 parámetros (recuentos de
contactos mínimo/máximo, radio umbral, delay de inicio). Los defaults internos
capturados {4,4,4,4,500,3,3,96,96} en +0x284..+0x2a4 incluyen esos campos más los del
contexto completo. **Corroborado por uso**: el getter 0x180007de0 devuelve [+0x2a0]
⇒ **THRESHOLD_START_DELAY = 96 ms por defecto** ✓. El resto de correspondencias
campo↔enum queda como valores capturados (el orden interno no es el del enum público).
El conversor de rueda 0x180011f60 confirma: **parámetros de rueda en himetric con
base 2540 (0x9EC) = 1 pulgada**, IDs 1/2/5/6 = cantidad de scroll de rueda.

## 44. ★★★★ Defaults de INERCIA del scroll de Win10 (ninput 0x1800075e3) — NUEVO

Bloque de inicialización verificado instrucción a instrucción (floats como patrones de
bits dword):

| Campo | Patrón | Valor |
|---|---|---|
| obj+0xc8 | 0x3CCCCCCD | **float 0,025** (deceleración de traslación) |
| obj+0xcc | 0x3F4CCCCD | **float 0,8** |
| obj+0xd0 | 0x43960000 | **float 300,0** |
| obj+0xd4 | 0x3F000000 | **float 0,5** |
| obj+0xd8 | 0x3DCCCCCD | **float 0,1** |
| obj+0xdc | 0x0003D090 | **250000** (himetric — desplazamiento de inercia) |

Y una tabla de doubles cercana (file 0x511a0-0x511d0): **{π/4 (0,7854), 0,85, 0,9,
0,95, 1,02}** — la serie de fling/thresholds. Confirma los valores §3.8 de
RE_INFORME_MOTOR_PTP.md (inercia 300/0,8/0,025/250000 himetric, fling 0,9) con dos
valores adicionales (0,5 y 0,1).
**⇒ v66**: la inercia del scroll del driver custom (InertiaOn=1, L2981) puede calibrarse
contra estos valores: deceleración 0,025, desplazamiento 250000 himetric (≈6,6 m de
recorrido virtual a 96 dpi... en la práctica el desplazamiento se consume con la
deceleración), umbral de fling 0,9.

## 45. "PTP_ALGO" = el objeto-algoritmo del original: {start, reset, set_param} (0x140006adc/6c40/6ca8) — NUEVO

- El string "PTP_ALGO" (.data 0x1400124f0) marca el FIN del clúster de callbacks que el
  init copia al device desde 0x1400124d8: **{FUN_140006adc, FUN_140006c40, FUN_140006ca8}**.
- **FUN_140006adc** = arranque del algoritmo (device→cfg→[cfg+0x100] = estado).
- **FUN_140006c40** = reset del algoritmo: **memset del estado a 0, tamaño 0x160 = 352 B**
  (0x140006c72: `mov r8d, 0x160`).
- **FUN_140006ca8** = set_param (copia un dword al estado).
- **⇒ Valor original capturado: el estado interno del algoritmo PTP del original =
  352 bytes.** El original estructura su algoritmo como un objeto con interfaz
  {start, reset, set_param} — útil como plantilla para organizar el driver custom.

## 46. Mapa CONSOLIDADO de defaults del contexto de interacción de Win10 (ninput 0x1800036d3-0x18000393c) — NUEVO

Todos los defaults capturados de la estructura de contexto (varias familias de init,
incluidas variantes por tipo de dispositivo):

| Campo | Valor | | Campo | Valor |
|---|---|---|---|---|
| +0x178 | **100** (0x64) | | +0x19c | 300 |
| +0x17c | 300 | | +0x1a0 | 200 / 17 / 170 (variantes) |
| +0x180 | **2300** (0x8FC) | | +0x1a8 | **450** / dinámico / ×10 (variantes) |
| +0x184 | 560 | | +0x1f0 | 300 |
| +0x188 | **20** (0x14) | | +0x1f4 | **200** (0xC8) |
| +0x18c | 300 | | +0x1f8 | 300 |
| +0x198 | 50 | | +0x1fc | **450** (qword 0x1C2) |
| +0x284/88/8c/90 | 4, 4, 4, 4 | | +0x294 | **500** |
| +0x298/+0x29c | 3, 3 | | +0x2a0/+0x2a4 | **96, 96** |
| +0x200/+0x210 | flag / 1 | | +0x208 | **double 1,0** (factor velocidad) |
| [r13+0x18] | **350** (0x15E) | | +0x37c/+0x378 | **96, 96** (otro contexto) |

**Lecturas**: el valor **450 ms aparece TRES veces** en el init (+0x1a8, +0x1fc, y la
ventana de arrastre del hold) = **la ventana temporal canónica de arrastre/hold de
Win10 es 450-500 ms**; los **96 ms** son el delay de inicio/máximo del hold en todos
los contextos; **double 1,0** = factor de velocidad por defecto; 2300 y 350 son
constantes de las familias de traslación/inercia (tap-and-hold prolongado / umbrales).

## 47. QA de consistencia: parche-v43 ↔ valores extraídos hoy — NUEVO

Revisado `parche-v43-ajustes.diff` (37 líneas añadidas, target elan1200_v42.c):
- **Fix del clic derecho YA implementado en v43**: "The click frame is a normal 0x04
  report and carries its own coordinates (X in bytes 4-5). If the contact already
  timed out (120 ms of silence) the zone must still see where the press landed" —
  **exactamente el fix H1 de §24/§25** (leer la posición del frame de botón en vez de
  depender del contacto "vivo"). ✓ Consistente.
- **ELAN_MOVE_DEADZONE = (ELAN_SCALE_X×3)/2** con comentario "MOVING_THRESHOLD del
  original (MINIMETER_0=15 × escala/10)" — **el deadzone de 1,5 mm del original ya
  está en v43** ✓ (coincide con §4-6: MIN0=15).
- TapMaxMs 200→250, DragStartMs 150→250 "(the original allows 450)" ✓ — mismos valores
  que §17/§27.
**⇒ El camino de implementación del usuario: parche-v43 (código) +
AJUSTES_V66_RECOMENDADOS.reg (registro, sin recompilar) + rec4 (curva) — todo
consistente entre sí y con los valores originales extraídos.**

## 48. Verificaciones finales: inyección v66 y uso del reloj en el original — NUEVO

- **ElanInjectMouse (v66)**: construye MOUSE_INPUT_DATA (Flags=MOUSE_MOVE_RELATIVE,
  LastX/LastY=deltas, ButtonData=delta de rueda) y llama al servicio de clase de ratón
  (mouclass) en DISPATCH_LEVEL — inyección estándar de Win7 ✓. **La curva de
  aceleración (rec4) se aplicaría exactamente aquí**, escalando LastX/LastY antes de
  inyectar (consistente con TABLA §H4).
- **El reloj A5C8 del original solo se usa en 2 sitios** (0x14000745e = timestamp de
  fin de gesto 2-dedos en cfg+0x74c; 0x140009da5 = ventana de tap de 500 ms) — **el
  original NO tiene presupuesto de tiempo por informe**; toda su lógica de timing es
  por movimiento/estado (selector 450/300/100 de §6) más la ventana de tap de 500 ms.

## 49. Read loop del original + lector del descriptor HID (0x1400019fc, 0x140006128) — NUEVO

- **FUN_1400019fc (0x1400019fc)**: el read loop del original — **asigna un buffer de
  EXACTAMENTE 16 bytes en NonPagedPool** (`mov edx, 0x10; mov ecx, 0x200; call
  ExAllocatePoolWithTag`) para los informes del pad ✓ (coincide con los frames reales de
  16 B medidos en §39-40 y con ELAN_INPUT_MAX=16 de v66).
- **FUN_140006128 (0x140006128)**: el lector de campos del HID descriptor del original —
  lectura de words con **whitelist de offsets válidos {5,6, 9,10,11,12, 14,15}** =
  exactamente los 4 campos críticos del descriptor HID de 30 B:
  wReportDescLength (off 4-5), wInputRegister (off 8-9), wMaxInputLength (off 10-11),
  wMaxOutputLength (off 14-15). El original valida SOLO esos campos ✓ — misma selección
  que v66 (L2815-2890 lee exactamente esos cuatro).
- El constructor de informes confirma el buffer de inyección: **r8d=0x220 = 544 B**
  (0x14000820e/0x14000833d) ✓ §26.

## 50. Cierre: v66 parsea el descriptor igual que el original (ElanBringUp L4689-4770) — NUEVO

Verificado en el fuente v66 (ElanBringUp): lee el HID descriptor (30 B, reg 0x0001),
valida [0..1]=0x1E00, y extrae **reportDescLength (off 4-5), reportDescRegister (off 6-7),
inputRegister (off 8-9), maxInput, cmd, data, VID/PID/ver** — exactamente los mismos
campos que el whitelist del original (FUN_140006128, §49) ✓. **La cadena de
inicialización del pad del driver custom ya es fiel a la del original en la interfaz
HIDI2C**; las diferencias restantes están en la capa de algoritmo (curva, palma,
tap/arrastre, scroll), que es donde apuntan las recomendaciones de este documento.

## 51. ★★★ QA final del .reg: los 9 valores activos son APLICABLES sin recompilar — NUEVO

Verificados uno a uno contra los rangos de ElanLoadParameters (v66 L2030-2291):

| Clave | Valor .reg | Rango cargador | ✓ |
|---|---|---|---|
| Sensitivity | 100 | 5-400 | ✓ |
| NaturalScroll | 0 | bool | ✓ |
| PalmHoldMs | 250 | 0-5000 | ✓ |
| TapMaxMs | 500 | 60-1000 | ✓ |
| DoubleTapMs | 500 | 100-1500 | ✓ |
| DoubleTapArea | 155 | 20-2000 | ✓ |
| TapHoldMs | 96 | 0-400 | ✓ |
| DragStartMove | 50 | 10-600 | ✓ |
| DragWindowMs | 450 | 100-1500 | ✓ |

**⇒ AJUSTES_V66_RECOMENDADOS.reg es 100% aplicable y seguro en el Win7 del usuario:
doble clic, aceptar, reiniciar — y el driver anuncia cada valor cargado en DebugView
(ElanLoadParameters).** Junto con el parche-v43 (código: fix del clic derecho +
deadzone 1,5 mm) completa el plan de implementación sin esperar a la v66 nueva.

## 52. PLAN DE IMPLEMENTACIÓN CONSOLIDADO (todo lo anterior, accionable) — NUEVO

**Orden recomendado para el usuario (Win7, sin esperar a v66 nueva):**

1. **HOY, sin recompilar**: aplicar `AJUSTES_V66_RECOMENDADOS.reg` (9 valores verificados
   §51) → DebugView mostrará "ElanLoadParameters" con cada valor → probar.
2. **Aplicar parche-v43** (`parche-v43-ajustes.diff` sobre el fuente v42, 37 líneas):
   fix del clic derecho (lee la posición del propio frame de botón = fix H1, ahora
   respaldado por la spec PTP §42) + deadzone 1,5 mm del original (§47) + ventanas
   250/450 ms. Recompilar con WDK y reemplazar el driver.
3. **Curva de aceleración (rec4)**: si con Sensitivity=100 el puntero sigue "raro",
   emular la curva de Windows (§15/§22: X={0,0,43,1,25,3,86,40}, Y={0,1,37,5,30,24,3,568},
   escalado 16.16, XP=mov×(60/96)×curva) en ElanInjectMouse (§48) — el original NO
   acelera (§37), Windows sí.
4. **Si algo falla al despertar** (§21/RE_INFORME_SUSPENSION.md): WakeWaitMs 3000→300-500.
5. **Lectura de registros del pad (§42, opcional)**: leer 0x0106/0x0107 (máximos X/Y
   reales, 12 bits) y 0x0108 (DPI, 800-890) en ElanBringUp en vez de hardcodear
   3200×2198 — mejora de fidelidad, no urgente (la medición real confirma 2198 ✓).

**Resumen de valores originales clave para v66** (todos en §1-51):
velocidad cruda 1:1 (§37); 100 Hz reales del pad (§39); deadzone 1,5 mm (§4-6/§47);
tap = izquierdo, <13,6 u, ventana 500 ms (§8/§35); tap-hold 96 ms, drag 450 ms
(§17/§27); doble tap 500 ms / 155 u (§8); palma 175 ms / 250 dips / 60 s / yema 28×53
(§18/§25/§40); scroll ±20 u/informe, 2 dedos (§27); curva X/Y Windows (§15/§22);
inercia {0,025·0,8·300·0,5·0,1·250000} (§44); 3-dedos ×7 (§36); última posición con
tip=0 obligatoria por spec (§42).

## 53. Parche EXACTO del scroll en v66 (ubicaciones de línea verificadas) — NUEVO

- **elan1200.c L1925**: `#define ELAN_SCROLL_NOTCH   60` — unidades de pad por muesca de
  rueda. **El original: ±20 u por informe con reset/clamp (§27) ⇒ muesca efectiva
  ~20-30 u. Cambio: 60 → 25.** No es configurable por registro (solo NaturalScroll lo
  es, L2044) — añadir `ScrollNotch` a ElanLoadParameters si se quiere ajustar sin
  recompilar (rango sugerido 10-200).
- **elan1200.c L4068-4092**: el bucle de scroll de 2 dedos — promedia Y de los 2
  contactos, acumula dy, dispara ±120 (WHEEL_DELTA) por cada ELAN_SCROLL_NOTCH unidades,
  sentido según NaturalScroll. La estructura es correcta y coincide con el modelo del
  original (promedio de 2 dedos + acumulador) ✓ — solo el umbral difiere.
- **Recomendación concreta**: con el pad midiendo 3200×2198 a 100 Hz (§39), el scroll
  del original a ±20 u/informe equivale a una muesca cada ~25-30 u de movimiento de
  dedo ⇒ **ELAN_SCROLL_NOTCH = 25** reproduce la sensibilidad del scroll del original.

## 54. ★★ El autor de v66 YA documentó los valores del original — consistencia total — NUEVO

Comentario en el fuente v66 (elan1200.c L3336-3350, verificado):
- "The real taps in the logs run 55 to 132 ms and move under thirty pad units, and
  the ones that were thrown away sat just outside the old window: a slow tap of
  297 ms and 55 units... All three are in the registry, see TapMinMs."
- "v49: a second tap only becomes a grab if it moves soon enough and far enough...
  **The original Asus driver asks 1.5 mm and 450 ms, and both are registry values
  now.**" (ELAN_DRAG_START_MOVE L3348 con comentario "3.5 mm: a soft click slides 1,5",
  ELAN_DRAG_WINDOW_MS 450 L3349)

**⇒ El autor de v66 conocía los valores originales de arrastre (1,5 mm / 450 ms) y los
expuso como claves de registro (DragStartMove, DragWindowMs) — precisamente las que
AJUSTES_V66_RECOMENDADOS.reg fija a 50 u (≈1,5 mm a 31,5 u/mm) y 450 ms. El RE de hoy
(§17/§27) confirma de forma independiente los mismos valores desde el binario del
original: RE, autor del driver custom y registro aplicado convergen.** También la
palma: L4795 "contact ever seen is 215, so PalmSize 110 is above every finger" —
medición propia del autor, coherente con la yema 28×53 medida por el usuario (§40).

## 55. El frame impar del pad: `52 40 02 00 80 00 00 00` al arranque/recarga (PCGRANDE L63-67, L517-520) — NUEVO

- 9 apariciones en toda la sesión, SIEMPRE en dos momentos: **arranque del read loop
  (t=28,02-28,06, 5×) y recarga del driver (t=135,21-135,24, 4×)** — nunca en régimen.
- v66 lo registra como "odd input frame len=16466 raw 52 40 02 00 80 00 00 00": los dos
  primeros bytes `52 40` interpretados como campo de longitud little-endian =
  0x4052 = 16466 (longitud imposible) — **el driver lo rechaza correctamente** (la
  spec ELAN §42 dice que todo informe empieza con campo de longitud de 2 bytes; este
  frame no cumple).
- **Interpretación**: artefacto de la transición de modo del pad (ratón→touchpad /
  reinicio del read loop) — el pad emite un frame suelto durante el cambio. En régimen
  (100 Hz, miles de frames) no aparece nunca. **v66 lo maneja bien**; no requiere
  cambios, pero conviene saber que existe (si algún día se quiere depurar, aparecerá
  justo tras "pad already in touchpad mode").
- Confirmación adicional del formato: los frames `raw 01 00 XX YY 00 00` (cientos) =
  **ID 0x01, botones 0x00, X, Y ±127, padding = EXACTAMENTE el formato de ratón de la
  guía oficial ELAN (§42)** ✓ — los datos reales del usuario siguen la spec del
  fabricante byte a byte.

## 56. Corrección a §21: v66 YA tiene WakeWaitMs 300 en reintentos (ElanRecover L2565-2640) — NUEVO

Verificado en el fuente (L2625): `Device->WakeWaitMs = (Device->RecoverTries == 1) ? 3000 : 300;`
— **el primer intento de recuperación espera 3000 ms, pero los reintentos ya usan
300 ms** (el autor de v66 ya aplicó la mejora). Además: tope de recuperación 15 intentos
(L2573), tope de reinicio de dispositivo 400 (L2606), ciclo PCI cada 4 intentos o en el
primero (L2627). **⇒ La recomendación §21 queda matizada**: solo el PRIMER despertar
usa 3000 ms (el original: PowerState 14/15 + 50 ms) — bajarlo a ~300-500 ms aceleraría
el primer resume, pero los reintentos ya están en 300 ms. El mensaje de "el bloque I2C
sigue apagado" (L2571-2581) documenta la limitación conocida del hardware (sin driver
para 8086:9d61 en Win7).

## 57. Spot-checks binarios finales (power state + ciclo de vida) — NUEVO

- **PowerState del original (§21 confirmado)**: `cmp dword [cfg+0xcc], 0xe / 0xf` en
  0x140009b68 y 0x140009d94 (y `cmp [rsi+8], 0xe` en 0x140004aaa) — el campo de estado de
  energía cfg+0xcc toma los valores 14/15 ✓.
- **Liberación por salto (§34 confirmado)**: `cmp byte [reg+reg+0xb8], 0xfa` en TRES
  sitios (0x1400082a4, 0x14000a063, 0x14000a0bf) — el estado 0xfa del ciclo de vida
  del contacto se comprueba en el procesado normal Y en dos rutas del emisor ✓.

## 58. ★★★★ Pipeline del puntero de v66 verificado línea a línea (ElanMovePointer L3640-3700) — NUEVO

- **L3662-3669**: `RemX += DeltaX × Sensitivity; outX = RemX / 100` ⇒ **Sensitivity=100
  produce outX = DeltaX EXACTO (ganancia 1,0, movimiento VERBATIM)** — la recomendación
  §37 del .reg (Sensitivity=100) queda VERIFICADA EN CÓDIGO: el driver custom pasa el
  movimiento crudo igual que el driver original (§37).
- **★ El autor de v66 asumió 70 Hz** (comentario L3672-3676: "The pad reports about seventy
  times a second") — **pero la medición real del usuario (§39) demuestra 100 Hz exactos**.
  Consecuencia: las constantes de tiempo del suavido exponencial (L3693-3700,
  `FiltX += ((outX×16)−FiltX)×(100−Smooth)/100`) quedan ~30% aceleradas respecto al
  diseño del autor. **⇒ Consecuencia práctica extra: bajar Smooth (p.ej. 40→20-25) o
  poner Smooth=0 acerca aún más el comportamiento al del original** (que no suaviza el
  movimiento de 1 dedo, §37) — ampliación de la recomendación §37/rec4.
- El freno de temblor (L3658-3662: pasos de |Δ|≤2 retenidos en el resto) = el mismo
  principio del filtro de bandas del original (§23) ✓.
- El clamp MaxStep (L3679-3682) con default 400 a 100 Hz = 40.000 u/s de techo — no
  limita un swipe normal ✓.

## 59. ★★★★★ RAÍZ UNIFICADA de "clic derecho muerto + drag muerto + taps perdidos" — VERIFICADA EN CÓDIGO — NUEVO

**El mecanismo completo (todas las líneas verificadas hoy en el fuente v66):**

1. **El pad no siempre envía el frame de tip-up** (comentario del propio v66 L3331:
   "The pad does not always send a last frame with the tip up: it just stops talking
   about that contact"; log del usuario §40/§41: a veces SÍ lo envía — flags 0x01 — y a
   veces no).
2. **v66 SOLO evalúa el tap en la rama `if (!tip)`** (ElanHandleTouch L4101 → L4179):
   es la ÚNICA ruta que calcula duración, decide tap, dispara el clic (ElanQueueClick
   L4219) y fija LastTapMs. **NO EXISTE ningún manejo de levantamiento por silencio**:
   ElanContactLive (L3507-3518) solo se usa para decidir "vivo" en gestos/zonas, y el
   DPC de polling (ElanPollDpc L4539-4603, cada 10 ms) solo libera clicks retenidos
   (ElanServicePendingTap) y sirve inercia — **nadie evalúa el tap cuando el contacto
   muere por stale (120 ms de silencio)**.
3. **⇒ Cuando falta el frame de tip-up: el tap NUNCA se evalúa** → no hay clic (menos
   clics de los reales), LastTapMs=0 → **DragCandidate jamás se activa** (L4341-4354:
   exige LastTapMs≠0 + ventana DoubleTapMs + área DoubleTapArea) → **drag muerto**.
4. **Clic derecho (botón físico)**: ElanHandleButtons L3430-3441 decide la zona con
   ElanContactLive — si el dedo ya murió por stale, x=-1 → izquierdo (fix YA en
   parche-v43: lee la X del propio frame de botón); si el contacto está "vivo" pero con
   posición obsoleta (>120 ms sin frames), la zona se calcula con la posición VIEJA →
   clic derecho falla de forma intermitente (§24).

**⇒ PLAN DE FIX DEFINITIVO (completa al parche-v43):**
- **A. (nuevo, el que falta) Levantamiento por silencio en ElanPollDpc** (L4553-4557,
  junto a ElanServicePendingTap): si `FingerDown && !live0 && !live1` (contacto muerto
  por stale), ejecutar la MISMA evaluación de tap/clic/liberación de drag que la rama
  `!tip` (L4179-4230) — con la duración medida hasta el ÚLTIMO frame recibido (no hasta
  "ahora", para no inflar la duración con los 120 ms de silencio).
- **B. parche-v43 ya arregla la zona del clic derecho** (lee X del frame de botón) ✓.
- **C. Con A, LastTapMs vuelve a fijarse → el arrastre resucita** (DragCandidate vuelve
  a activarse en L4348).
- **Nota de spec (§42)**: la guía oficial ELAN dice que el pad DEBE enviar el frame
  final — este firmware a veces no lo hace (confirmado en los datos del usuario §41);
  el fix A hace al driver inmune a esa ausencia, y si el frame llega, el camino normal
  (`!tip`) sigue funcionando igual.

## 60. Nota de implementación del fix A (§59): tiempos disponibles — NUEVO

- El DPC ya llama `ElanServicePendingTap(device, now)` en **L4594** — el fix A se inserta
  exactamente ahí: si `device->FingerDown` y ambos contactos están muertos por stale
  (usar ElanContactLive con el now del DPC), evaluar el tap con:
  - **duración = ContactsMs[0|1] − TouchDownMs** (¡el último frame REAL del pad, no el
    "ahora" del DPC! — ContactsMs se actualiza en cada frame recibido, L3893),
  - el resto de condiciones idénticas a L4182-4194 (TapOnlyOne, TapMinMs/TapMaxMs,
    TouchMoved≤TapMaxMove, HeldButtons==0, !liveOther, asentamiento de rueda).
- Con esto el clic sale con la duración REAL del dedo (sin los +120 ms del stale) y
  LastTapMs queda fijado → el arrastre (L4348) vuelve a funcionar.

## 61. Los contadores del usuario explicados por §59 (cierre del círculo con PCGRANDE) — NUEVO

- **Sesión temprana: clicks=6, wheel=0, rclick=0** — algunos taps SÍ funcionaron (el pad
  envió el frame tip-up en esas ocasiones, §41: flags 0x01 presente en el log) y los
  demás se perdieron por el mecanismo §59 (sin frame final → tap nunca evaluado).
  rclick=0 total: el bug de zona con posición obsoleta (§24/§59.4) afectaba a TODOS
  los intentos de la sesión temprana.
- **Sesión tardía: clicks=31, wheel=38, rclick=7** — el clic derecho era INTERMITENTE
  (7 de los intentos): funcionaba cuando el contacto seguía "vivo" con posición
  FRESCO (<120 ms desde el último frame) y fallaba cuando la posición estaba obsoleta
  o el contacto ya había muerto por stale. wheel=38: el scroll de 2 dedos iba bien
  (su ruta SÍ usa el frame con los 2 contactos presentes, sin depender del stale).
- **⇒ Los datos reales del usuario son EXACTAMENTE los que predice la raíz §59** — no
  hay ningún síntoma sin explicar: clic izquierdo intermitente, derecho
  intermitente/temprano-nulo, drag muerto (LastTapMs perdido al faltar el frame final).

## 62. Precisión final: qué del arrastre ya es inmune al stale y qué no — NUEVO

- **La LIBERACIÓN del arrastre YA se juzga por reloj** (L3998-4007: "The drag ends when no
  contact is left, judged by the clock and not by the last frame the pad sent about it"
  — Dragging && DragFingerSeen && !live0 && !live1 → suelta el botón) ✓ — el autor ya
  hizo esto bien.
- **Lo que muere es el INICIO**: DragCandidate=TRUE exige LastTapMs≠0 (L4341) y
  LastTapMs solo se fija al evaluarse un tap en la rama !tip (L4219) — que no se ejecuta
  si falta el frame final (§59). **⇒ El fix A de §59-60 es exactamente lo que falta**:
  al evaluar el tap por stale, LastTapMs se fija y el arrastre entero funciona (inicio
  por LastTapMs, desarrollo por frames, liberación por reloj — las tres cubiertas).

## 63. ElanFastWake v66 — tiempos del despertar rápido (L3028-3090) — NUEVO

Unmap→map→**espera al controlador en pasos de 5 ms, hasta 3000 ms** (comentario del
autor: "the window that matters is the one after PnP restart, and it is only a few
milliseconds wide")→EnterTouchpadMode(1)→reanuda polling cada 10 ms. Es la ruta
rápida de resume — coherente con §56 (WakeWaitMs 3000 solo en el primer intento).
