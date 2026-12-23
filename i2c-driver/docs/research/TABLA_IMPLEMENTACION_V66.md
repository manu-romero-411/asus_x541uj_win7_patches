# TABLA DE IMPLEMENTACIÓN — valores originales → driver custom v66 (elan1200.c)

Fuente original: AsusPTPFilter 11.0.0.14 (RE binaria, `VALORES_ORIGINALES_COMPLETOS.md`)
+ motor PTP Win10 (`RE_INFORME_MOTOR_PTP.md`). Destino: `elan1200.c` v66 (repo
asus_x541uj_win7_patches, 5158 L) — defaults en **ElanSetDefaults L2956-2985**,
carga de registro en **ElanLoadParameters L1987-2290** (HKLM\SYSTEM\CurrentControlSet\
Services\elan1200\Parameters). Reloj 5 (RE_TIEMPO_VALORES.log), 23/12.

## A. Velocidad / puntero (la misión "igualar el pad")

| Valor original | Fuente | v66 actual (L) | Propuesta | Dónde tocar |
|---|---|---|---|---|
| Movimiento 1-dedo SIN aceleración; velocidad = motor Windows | §10 VALORES_ORIG (binario: informe crudo) | Sensitivity=65 (L2961) ⇒ 0,65× | **Sensitivity=100** (1,0×) | L2961 + registro (rango 5-400) |
| CursorSpeed=10 → factor 256=1,0× (fórmula 8v/32(v−2)/64(v−6)) | §3.6 MOTOR_PTP | — (no existe) | Documentar en LEEME; el usuario ajusta 5-400 | — |
| **Curva aceleración X** {0, 0.43, 1.25, 3.86, 40.0} 16.16 | §15 VALORES_ORIG + win32kbase 0x24da00 | gain plano | **Implementar curva por tramos** (rec4) | ElanMovePointer L3652 (pipeline Δ·Sens/100 → aplicar ganancia de curva según velocidad instantánea) |
| **Curva aceleración Y** {0, 1.37, 5.30, 24.3, 568} 16.16 | §15 VALORES_ORIG (registro HKCU\Control Panel\Mouse) | — | idem, ambos ejes | idem |
| Escalado interno SO: Win10 = mov×(96/120)×curva (XP: ×(60/96)) | §15 (Mark Cranness) | — | aplicar factor según SO anfitrión | idem |
| Rampa de inicio: suavizado MIN5 = Δ·12,4 en los primeros 10 informes de contacto | §2/§9 VALORES_ORIG (0x140008f57) | Smooth=40 (L2962, gate \|Δ\|>2) | **Rampa de arrastre suave** opcional (nuevos parámetros RampMs/RampGain) | ElanMovePointer |

## B. Toque / tap

| Valor original | Fuente | v66 actual (L) | Propuesta | Dónde tocar |
|---|---|---|---|---|
| Deadzone movimiento 1,5 mm (MIN0·escala/10 = 46 u) | §1/§7 VALORES_ORIG (0x140009BA0) | gate \|Δ\|>2 + DragStartMove=110 | **ELAN_MOVE_DEADZONE ≈ 46 u** (ya en parche-v43) | L3348 + gate en ElanMovePointer |
| Tap por movimiento: dist² < MIN2·escala = 186 u² ⇒ **√186 ≈ 13,6 u ≈ 0,44 mm** | §8 VALORES_ORIG (0x140009d71) | TapMaxMove=55 u (L2979) | **TapMaxMove ≈ 30-55 u** (v66 dentro de rango, fino) | L2979 |
| Ventana tap Win10: 500 ms (clamps 270..500); toque original: umbral 500 ms en 2ª vía | §8 (0x140009db0) + §3.6 MOTOR_PTP | TapMaxMs=320 (L2978) | **TapMaxMs=500** (rango loader 60-1000 ✓) | L2978 + registro |
| Hold tap-and-drag Win10: **500 ms ventana, 96 ms delay inicio, 96 ms delay máx, 4 dist, 3 stop** | §17 VALORES_ORIG (ninput 0x18000377d) | TapHoldMs=150 (L2976), DragWindowMs=450 (L2968) | **TapHoldMs ≈ 96-150**, DragWindowMs=450 (≈500 Win10 ✓ triple coincidencia) | L2968/2976 |
| Doble-tap: DtapTime=50→500 ms, DtapDist=50→~5 mm (Win10) | §3.10 MOTOR_PTP | DoubleTapMs=600 (L2971), DoubleTapArea=300 u=9,7 mm (L2972) | **DoubleTapMs=500**, **DoubleTapArea≈155 u** (5 mm) | L2971-72 |
| Supresión de tap en bordes: zona cuadrada margen 5 mm (155 u) + TAPPING_DEFLATE 10%/borde | §1/§8 VALORES_ORIG | TopGuard=15 (L2970), ButtonBand=85 (L2975) | **Zona de supresión de toques en bordes ≈ 5 mm** (nuevo EdgeTapGuard?) | L2970 + tap handler |
| 1er contacto tras arrancar: el original ignora movimiento hasta el 2º contacto (cfg+0x8c≥2) | §7 VALORES_ORIG | — | Quirk "first touch" (opcional, ElanFastWake ya existe) | — |

## C. Drag / arrastre

| Valor original | Fuente | v66 actual (L) | Propuesta | Dónde tocar |
|---|---|---|---|---|
| Ventana de arrastre RATIO_16 = **450 ms** (deformación temporal) | §4/§6 VALORES_ORIG | DragWindowMs=450 ✓ | mantener | L2968 |
| DragStartMove: "el original Asus pide 1,5 mm y 450 ms" (cita L3345-48 v66) | Anexo v66 (AJUSTES) | DragStartMove=110 u=3,5 mm (L2969) | **DragStartMove ≈ 50 u** (1,5 mm ≈ 46 u) | L2969 |
| DragStartMove documentado "3.5 mm: a soft click slides 1,5" | L3348 v66 | — | actualizar comentario a 1,5 mm tras el cambio | L3348 |

## D. Palma / bordes

| Valor original | Fuente | v66 actual (L) | Propuesta | Dónde tocar |
|---|---|---|---|---|
| **DelayZonePalmRejectionThresholdMS = 175 ms** | §18 VALORES_ORIG (win32kbase 0x1c006cf6e) | PalmHoldMs=1200 (L2966) | **PalmHoldMs ≈ 175-250 ms** (¡hoy 7× más agresivo!) | L2966 + registro (rango ≤5000) |
| **DelayZonePalmRejectionExtensionSizeDips = 250 dips** (≈2,6 mm) | §18 (0x1c006cf8d) | PalmSize=110 u (L2973) | **PalmSize ≈ 80-110 u** (3,5 mm… 250 dips ≈ 66 u a 31 u/mm → ajustar a ~66-110) | L2973 |
| RejectionEnabled=1, DisableTimeThreshold=60000 | §18 | PalmBreak=300 (L2967) | PalmBreak coherente; documentar | L2967 |
| Rechazo palm por tamaño: FLAG_5+MIN8 (10) | §1/§2 VALORES_ORIG | PalmSize=110 ✓ concepto | mantener | L2973 |
| SPEEDUPAREA: reflejo de bordes (rect deflactado RATIO_2..5 = 5,5,12,0%) | §2/§5 VALORES_ORIG | TopGuard=15 (L2970) | **Nuevo: EdgeAccel/Warp** (opcional, solo si se quiere el "salto de borde" ASUS) | tap/move handler |
| Margen borde derecho 150 u (4,8 mm) | §9 (0x140009c7c) | RightZone=50% (L2974) | mantener (RightZone=50% = Win10 ✓) | L2974 |

## E. Scroll

| Valor original | Fuente | v66 actual (L) | Propuesta | Dónde tocar |
|---|---|---|---|---|
| Scroll por app: píxel (1) vs detente 40/120 según manifiesto/LegacyBehavior | §3.11 MOTOR_PTP | ELAN_SCROLL_NOTCH=60 u (L1925) | mantener 60 u (decisión documentada); el paso fijo no es igualable por-app | L1925/L4070 |
| ScrollDirection=0 (clásico) | §3.10 MOTOR_PTP | NaturalScroll=1 (L2960) | **NaturalScroll=0** | L2960 |
| Scroll 2-dedos: el original inyecta informes PTP con códigos 0x1401/02/03/07 (34 B tag 0x102) — NO son comandos al pad (§26) | §14/§26 VALORES_ORIG (0x14000774c) | — (v66 sintetiza rueda) | v66 ya hace lo mismo (ElanInjectMouse→rueda); no hacen falta comandos hw | scroll handler |
| Inercia scroll 300/0.8/0.025/250000 himetric, fling 0.9 | §3.8 MOTOR_PTP | InertiaOn=1 (L2981) | mantener; ajustar constantes de inercia si hace falta | L2981 |

## F. Suspensión (referencia)

| Valor original | Fuente | v66 actual | Propuesta | Dónde tocar |
|---|---|---|---|---|
| Callback \Callback\PowerState → evento 14 (S3) / 15 (resume) + 50 ms | RE_INFORME_SUSPENSION | resume heurístico gap>1500 ms | D0 explícito en elanown + callback propio (recs §5 informe) | elanown.c + ElanPollDpc |
| hidi2c RESET(0x01)+SET_POWER(0x08) + re-init SpbCx al despertar | RE_INFORME_SUSPENSION §6 | ElanRecover tope 15 (L2565) | RESET+power en resume; quitar tope 15 | ElanRecover L2565 |

## G. Defaults v66 NO documentados hasta ahora (descubiertos en el fuente, L2956-2985)

PalmBreak=300 · TopGuard=15 · PalmSize=110 · ButtonBand=85 · TapHoldMs=150 ·
TypingGuardMs=200 · PairSpread=50 · Diagnose=0 — añadidos al Anexo v66.

## Resumen de cambios de mayor impacto (top 6)

1. **Sensitivity 65→100** (hoy corre a 0,65×) — L2961
2. **NaturalScroll 1→0** — L2960
3. **PalmHoldMs 1200→~175-250** (valor original Win10 capturado: 175 ms) — L2966
4. **Curva de aceleración X+Y** {0,0.43,1.25,3.86,40} / {0,1.37,5.30,24.3,568} — ElanMovePointer
5. **TapMaxMs 320→500, DoubleTapMs 600→500, DoubleTapArea 300→~155** — L2971-78
6. **DragStartMove 110→~50 u** — L2969

Todos son ajustables por registro sin recompilar (ElanLoadParameters L1987-2290),
así que el usuario puede probarlos en caliente en el Win7.

## H. Revisión del código v66 a la luz de los valores originales (23/12)

### H1. Causa raíz del "clic derecho muerto" (confirmada en código)
`ElanHandleButtons` (L3352-3505) decide el botón derecho con:
`y*100/2198 >= ButtonBand(85%) && x*100/3200 >= RightZone(50%)` **sobre la posición
del contacto VIVO en el momento de pulsar**. `ElanContactLive` (L3510) exige frame
hace < **ELAN_CONTACT_STALE_MS = 120 ms** (L3334) — si el contacto se calla 120 ms
(el pad no reenvía frames si el dedo está quieto), `x=-1` y **la pulsación se
clasifica como IZQUIERDA**. El original (§7 VALORES_ORIG) mantiene la posición del
contacto hasta el levantamiento (touchdown+actual siempre disponibles).
**Arreglo propuesto**: al pulsar, si no hay contacto vivo, usar la ÚLTIMA posición
conocida del contacto (no descartarla), o ampliar la ventana de obsolescencia solo
para la consulta de posición del botón (p. ej. 300-500 ms). Valores originales de
referencia: el umbral de "contacto vivo" del original son sus propias bandas de
timing (100/300/450 ms, §6) — **120 ms es más estricto que cualquiera de ellas**.

### H2. Tap→drag ya alineado con Win10 (verificado)
`ElanServicePendingTap` (L3619): el clic del tap se retiene **TapHoldMs=150 ms** y se
descarta si el tap se convierte en arrastre — exactamente la semántica del HOLD de
Win10 (§17: delay inicio 96 ms, máx 96 ms, ventana 500 ms). v66 está en rango;
opcional TapHoldMs→96 para clavar el valor original.

### H3. Datos reales del usuario embebidos en los comentarios (L3336-3348)
- Toques reales en logs: **55-132 ms, <30 u**; descartados: uno lento de **297 ms y
  55 u** ⇒ ventana TapMinMs=45/TapMaxMs=320 ✓ (el original pide √186≈13,6 u de
  movimiento y 500 ms de ventana: subir TapMaxMs→500 capturaría también los lentos).
- Cita del original en L3345: "The original Asus driver asks 1.5 mm and 450 ms".

### H4. Dónde insertar la curva de aceleración (ElanMovePointer, L3647-3712)
Pipeline actual: gate |Δ|>2 → Rem += Δ×Sensitivity(65) → out=Rem/100 (resto) →
clamp ±MaxStep(400) → EMA Smooth=40 (alpha 60%) → TapAcc (restaura puntero en tap) →
ElanInjectMouse. **La curva X/Y (§15) se inserta sustituyendo el gain plano**:
velocidad instantánea v = |Δ|×fps/(31 u/mm × 25,4) [pulgadas/s] → ganancia =
interp(X→Y en v)/v → out = Δ×Sensitivity/100×ganancia_curva, antes del clamp.
Hace falta calibración de unidades en la máquina real (fps real del pad ≈70-100 Hz).

## I. Ubicaciones EXACTAS de parche en el fuente v66 (verificadas 23/12)

| Qué | Dónde | Cambio |
|---|---|---|
| Scroll (muesca) | elan1200.c **L1925** `#define ELAN_SCROLL_NOTCH 60` | **60 → 25** (original: ±20 u/informe, §27) — opcional: clave de registro ScrollNotch (L2030+) |
| Scroll (bucle) | elan1200.c **L4068-4092** | estructura correcta ✓ no tocar |
| Clic derecho (fix H1) | elan1200.c **L1832-1844** (en parche-v43) | leer X del frame de botón — ya en v43 ✓ |
| Deadzone 1,5 mm | elan1200.c **L1953-1977** (en parche-v43) | ELAN_MOVE_DEADZONE=(ELAN_SCALE_X×3)/2 — ya en v43 ✓ |
| Drag start | elan1200.c **L3348** ELAN_DRAG_START_MOVE 110 + L2969 default | default 110 → **50** (1,5 mm) — o aplicar .reg (DragStartMove=50) sin recompilar ✓ |
| Drag window | elan1200.c **L3349** ELAN_DRAG_WINDOW_MS 450 + default L2970 | ya 450 ✓ — .reg DragWindowMs=450 |
| Palm hold | elan1200.c **L2966** default 1200 + L2119 rango | .reg PalmHoldMs=250 ✓ |
| Palm size check | elan1200.c **L3810-3814** | correcto (ContactWidth/Height≥110 vs yema 28×53 ✓) no tocar |
| Stale (caña del clic derecho) | elan1200.c **L3334** ELAN_CONTACT_STALE_MS 120 + L3517 | con v43 el clic derecho ya no depende de esto; opcional: eliminarlo para gestos (§42: el pad SIEMPRE envía frame final) |
| Tap | elan1200.c **L2229-2263** (registro) + defaults L2956-2985 | .reg: TapMaxMs=500, TapHoldMs=96, DoubleTapMs=500, DoubleTapArea=155 ✓ |
| Inyección ratón (curva) | elan1200.c **ElanInjectMouseEx** (~L1990) | aplicar curva X/Y (§15/§22) a LastX/LastY si se implementa rec4 |

**Consistencia verificada (§54)**: el comentario del propio autor en L3344-3348 ya cita
"original Asus driver asks 1.5 mm and 450 ms" — los valores del .reg son los mismos que
el autor documentó del original.

## J. FIX UNIFICADO "clic derecho muerto + drag muerto" (§59, verificado en código)

| Qué | Dónde | Cambio |
|---|---|---|
| **Levantamiento por silencio** (el fix que FALTA) | ElanPollDpc **L4553-4557** (junto a ElanServicePendingTap) | si FingerDown && !live0 && !live1 → ejecutar la evaluación de tap de la rama `!tip` (L4179-4230) con duración hasta el ÚLTIMO frame, no hasta "ahora" |
| Zona del clic derecho | ElanHandleButtons **L3430-3441** | YA en parche-v43 (lee X del frame de botón) ✓ |
| Entrada al arrastre | **L4341-4354** (DragCandidate=TRUE) | sin cambios — resucita solo cuando el tap se evalúa (LastTapMs vuelve a fijarse) |
| Referencia spec | §42: la guía ELAN dice que el pad DEBE enviar el frame final | este firmware a veces no (§41) — el fix A cubre ambos casos |
