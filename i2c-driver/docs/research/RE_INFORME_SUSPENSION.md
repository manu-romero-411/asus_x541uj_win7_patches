# RE — Soporte de suspensión (S3): driver original vs driver v66

Fecha: 2026-12-22. Sesión: lote3 v66 (repo asus_x541uj_win7_patches) + RE de AsusPTPFilter_x64.sys.
Registros de tiempo: RE_TIEMPO_SUSPEND.log (21:42:35→) y RE_TIEMPO_MOTOR2.log (21:22:21→, reloj 2).

## 1. Síntoma

El driver (elan1200 v66) deja de funcionar al suspender la máquina: tras reanudar, el puntero no se mueve. El código del propio driver lo admite en su veredicto (elan1200.c L2573-2582):

> "el bloque I2C sigue apagado: sus registros leen 0 y ningun ciclo de PCI lo enciende. Windows no tiene driver para 8086:9d61, asi que al reanudar nadie le pide que se encienda. **Un apagado completo lo arregla**; el driver arranca solo en cuanto el bloque contesta."

## 2. Arquitectura de energía del stack

```
[elan1200.sys]  lector del pad (polling 10 ms, toma BAR0 por dirección PCI)
      |
[elanown.sys]   dueño mínimo de 8086:9D61 (solo para ser power policy owner)
      |
[pci.sys + acpi.sys]  config space + _PS0/_PS3 del bloque LPSS I2C
```

- **8086:9D61** = Intel LPSS I2C (DesignWare) en 00:15.1. En Win7 **no existe driver para él** (Intel Serial IO solo existe para Win8/10).
- Sin function driver, el dispositivo **no tiene power policy owner**: al reanudar de S3 nadie le manda D0, el recurso ACPI se queda apagado y el bloque queda en **D3hot con Memory Space decode off** (config space responde; MMIO lee todo ceros = la firma exacta de los logs 37/39).
- Evidencia de log (comentario v57/v60): tras un restart de PnP el bloque despierta **~100 ms y vuelve a caer** — el "platform" lo apaga otra vez si nada lo mantiene en D0.

## 3. Cómo lo resuelve el driver ORIGINAL (RE de AsusPTPFilter_x64.sys)

El original (Win10) no sufre el problema porque su stack de abajo SÍ tiene gestión de energía (iaLPSS2 = function driver de 8086:9D60-65 con _PS0/_PS3 + re-init en D0). Encima, el filtro ELAN hace su parte — **RE con minighidra (base 0x140000000, .text 0x140001000)**:

| Hallazgo | Dirección | Significado |
|---|---|---|
| Import PoStartNextPowerIrp | IAT 0x1400162f0 | power IRPs passthrough legacy |
| `\\Callback\\PowerState` (UTF-16) | VA 0x140010ca0 | objeto de callback de estado de energía |
| ExCreateCallback + ExRegisterCallback | IAT 0x1400162d0/0x162d8, wrapper 0x14000fb58 | registro al callback de energía |
| **Callback registrado** | **0x14000f768** | handler de transiciones de energía |
| Strings IRP_MN_SET_POWER / QUERY_POWER / WAIT_WAKE / POWER_SEQUENCE | .rdata 0x14000fdd0-0x101f0 | dispatcher PnP/POWER con logging |

**Callback 0x14000f768 decodificado:**
- `cmp rdx, 4` — solo actúa para **PowerSystemSleeping3 = 4** (S3); demás estados → `ret` silencioso.
- **Entrada a S3** (Arg2==0): marca flags de sueño (`[ctx+0x2f3e0]=1`, `[ctx+0x1f60]=1`, `[ctx+0x2e2f4]=0` = streaming apagado) y envía **evento 14** a la máquina de estados (0x14000cb1c) → parada limpia.
- **Reanudación** (Arg2!=0, y `[ctx+0x2f3e0]==1`): limpia flags, invoca hook de resume `[dev+0x2f318]` si existe, envía **evento 15** a la máquina de estados (re-init) y espera **50 ms** (`KeDelay 0x32`).
- Ruta alterna 0x14000f348: devuelve **STATUS_DEVICE_NOT_CONNECTED (0xC0000016)** si el flag "caído" está puesto — el I/O se rechaza mientras dure el estado.

**Patrón original = (1) callback explícito de estado de energía, (2) teardown ordenado en S3, (3) re-init + espera corta en resume, (4) stack de abajo con dueño de energía real (iaLPSS2).**

## 4. Diagnóstico de v66: por qué falla al reanudar

La pieza "stack de abajo con dueño" la aporta **elanown.sys** (v65): reclama 8086:9D61 sin tocar un registro, para ser power policy owner ("nunca pide D1/D2/D3, así que nadie ejecuta _PS3 mientras la máquina está despierta"). El diseño es correcto EN TEORÍA. Los puntos de fallo REALES, por orden de probabilidad:

1. **elanown no está vinculado (lo más probable).** Se instala con pnputil y SetupAPI exige firma de paquete → error 28 (el propio comentario v61 lo documenta). Sin el owner, el comportamiento es exactamente el del síntoma. **PRUEBA: batería 7-estado-dueno.bat / DebugView buscando "ELAN1200OWN: the device is ours" / sin marca amarilla en 8086:9D61.**
2. **elanown nunca pide D0 activamente.** Es passthrough puro (`OwnDispatchPower` solo loguea y pasa el IRP). En el modelo legacy, si el power policy owner no solicita el D0 del dispositivo (PoRequestPowerIrp / manejo de IRP_MN_SET_POWER(Device) con PoSetPowerState), el gestor de energía puede no enviarlo al reanudar → el bloque se queda en D3hot. Falta además **DO_POWER_PAGABLE** en el FDO y cualquier PoSetPowerState.
3. **El recovery de elan1200 se rinde a los 15 intentos** (L2573: `if (RecoverTries >= 15) { veredicto; return; }`). El hilo de settings (ElanConfigThread, 2 s) sigue invocando ElanRecover porque `restart_polling` deja Started=TRUE y PollHold=TRUE, pero con RecoverTries ≥15 congelado **sale inmediatamente sin intentar nada** (el contador solo se resetea con una lectura exitosa, que no llega con el polling retenido). Síntoma = "deja de funcionar" permanente hasta apagado/recarga.

Nota sobre el "ciclo PCI": dwi2c.c contiene ElanPciPowerOn (L239, PMCSR→D0) y ElanPciKick (D3hot→D0 + mem decode on, L294/356) — pero son **a nivel PCI**: escriben PMCSR del function, NO ejecutan el _PS0 ACPI ni el recurso de energía detrás del bloque. Por eso el veredicto del driver dice "ningun ciclo de PCI lo enciende": falta el D0 del **stack ACPI**, que solo llega por IRP de energía (o restart de PnP).
4. **Detección de resume heurística.** elan1200 no tiene callback de energía (ElanPower = pass-through total, L~2485): detecta el resume por **salto de reloj de pared > 1500 ms en el PollDpc** (v59). Si el PollHold ya estaba activo o el timer no está armado (p.ej. después de un recovery previo fallido), **el detector no llega a ejecutarse nunca**.
5. **El truco de ElanRestartControllerDevice** (invalidez del estado del dispositivo → PnP re-evalúa → power-on) está bien pensado y ahora con elanown instalado el restart debería "pegar"; pero los logs históricos (37/39) muestran que el bloque muere a los 100 ms tras el restart si el owner no está — círculo con el punto 1.

## 5. Recomendaciones (prioridad)

1. **Comprobar que elanown está instalado y vinculado** (7-estado-dueno.bat). Sin esto, nada más funciona.
2. **elanown: gestionar la energía de dispositivo de verdad**: poner DO_POWER_PAGABLE en el FDO; manejar IRP_MN_SET_POWER(Device) con PoSetPowerState; en IRP_MN_SET_POWER(SystemWorking) (tras pasarlo abajo) **solicitar explícitamente D0** (PoRequestPowerIrp a sí mismo / verificación de que el BAR responde; si no → ciclo D3hot→D0 por config space PCI como ElanPciKick).
3. **elan1200: registrar su propio callback `\Callback\PowerState`** (imitando al original: ExCreateCallback + ExRegisterCallback, handler = parada limpia en S3 / ElanRecover inmediato en resume) — sustituir la heurística del reloj de pared como único disparador.
4. **Quitar el tope de 15 intentos** del veredicto: seguir reintentando a baja cadencia (p.ej. cada 2 s) indefinidamente, y reintentar en cada evento de energía.
5. **Fallback manual**: IOCTL/valor de registro que dispare ElanRecover (mejor que el apagado completo que hoy recomienda el propio driver).
6. Réplica del "evento 14/15" original: en S3, detener polling + cancelar timers de forma ordenada (hoy ElanPower ni se entera); en resume, tras el re-init, esperar ~50 ms como el original antes de leer.

## 6. Conclusión

El original sobrevive a S3 porque (a) su stack inferior tiene dueño de energía real (iaLPSS2) y (b) el filtro suscribe `\Callback\PowerState` y hace teardown/re-init explícitos (eventos 14/15 + 50 ms). v66 replica (b) de forma heurística (salto de reloj) y (a) con elanown — pero **si elanown no está vinculado o no pide D0, el bloque LPSS muere en S3** y el recovery se rinde a los 15 intentos: el pad queda muerto hasta apagado completo. Los arreglos 1-4 de arriba cierran la brecha.

## 7. Anexo RE (reloj 3): hidi2c.sys y el dispatcher del original (22/12 noche)

**hidi2c.sys (Win10, 62 976 B, imgbase 0x1c0000000) — RE con minighidra:**
- KMDF minidriver sobre SpbCx (`\Device\RESOURCE_HUB\`), ETW Microsoft-Windows-SPB-HIDI2C.
- Comandos HIDI2C: **RESET=0x01, SET_POWER=0x08** (opcodes idénticos a los usa elan1200: HIDI2C_CMD_RESET/SET_POWER en elan1200.h L88-95).
- Secuencia: "Reset Command sent to HIDI2C device" → "Power Command (opcode:%2)" → fallos: "The device failed the SET_POWER command" / "the RESET command".
- **Depende de un DSM ACPI** ("A required ACPI DSM was either missing or incorrectly defined") — en el stack Win10 lo aporta la plataforma (Intel Serial IO); **en Win7 ese DSM/owner es exactamente lo que falta** (ver §4).
- Flag registro **DoNotWaitForResetResponse** (xrefs 0x1c000786f/0x7ab9) — el reset puede ser async.
- IOCTL_HID_DEVICERESET_NOTIFICATION / SEND_IDLE_NOTIFICATION_REQUEST = notificaciones de reset/idle hacia HIDClass.

**AsusPTPFilter — dispatcher de eventos 0x14000cb1c (complementa §3):**
- Construye un registro de evento (code=r8d → 14=entrada S3, 15=resume; estado word [ctx+0x12d4]; args r9) y lo entrega a la máquina de estados del dispositivo (callback [ctx+0x40] / worker [rbp+0x58]).
- Confirma el patrón: **parada ordenada por evento en S3, re-init por evento en resume** (con la espera de 50 ms ya documentada en §3).

**Dispatchers PnP/POWER del original (complemento):**
- Función-nombres PnP 0x14000ed40 (switch sobre el minor → strings IRP_MN_*) y logger POWER 0x14000fa31 (switch: 0=WAIT_WAKE, 1=POWER_SEQUENCE, 2=SET_POWER, 3=QUERY_POWER → ETW). El dispatcher **loguea y reenvía** (PoStartNextPowerIrp + passthrough) — sin política propia de D-states: la energía real la lleva el stack inferior.
- DriverEntry 0x14000c48c: rellena MajorFunction[0..27] con handler por defecto (0x14000c004) y sobrescribe CREATE/CLOSE/READ/WRITE; registro de callback \Callback\PowerState vía wrapper 0x14000fb58.

**elanown.inf (v65)**: clase System, "ELAN1200 power keeper", instalación `pnputil -i -a elanown.inf` + reboot. Sin [PnPCapabilities] → **recomendación**: añadir `HKR,,PnPCapabilities,0x10001,0x18` para que el gestor de energía no pueda apagar/idle el dispositivo (a verificar en la máquina).

**v66 — POWER_SLEEP/ON (comprobación final):** elan1200 usa HIDI2C_POWER_SLEEP(1)/ON(0) en el bring-up (gate v27/v39: "soft reset" = SLEEP 250 ms → ON 200 ms, L4878-4887) y en el mode-fix; **pero NO manda nada al pad al entrar en S3** (ElanPower = passthrough). En resume, el recovery manda SET_POWER(ON) (L2663/2781). Añadir SET_POWER(SLEEP) en la entrada a S3 y SET_POWER(ON) al despertar (patrón evento 14/15 del original) sería la mejora natural.

**ElanPciKick — secuencia exacta (dwi2c.c L294-380, verificada):** lee CMD/BARs → busca capability PM (ID 0x01) → **mem decode OFF** (cmd & ~0x6, 1 ms) → **PMCSR=D3hot** (|3) → **DwSleepMs(1200)** ("the platform has to really switch the block off... give it a second and a bit") → **mem decode ON** (|6, 1 ms) → **PMCSR=D0** (& ~3) → 100 ms → re-probe tamaño BAR ("if nonsense, the block is not answering"). Todo se restaura como estaba. Nota: pone la FUNCIÓN PCI en D0, pero el recurso ACPI detrás solo lo enciende acpi.sys (_PS0) cuando el stack manda el IRP de energía — de ahí el veredicto "ningun ciclo de PCI lo enciende" sin el owner.

**Callbacks WDF del original (sección .data 0x1400125f0-0x12628, 8 punteros):** struct de callbacks PnP/power con **stub compartido 0x140007ed8 (nop)** en los slots de D0Exit/Post/Flush; 0x140007804 = preparación (lee DoNotWaitForResetResponse + abre target); **0x140007c50 = (re)carga de descriptor/config** (limpia flags de estado [ctx+0x5b0]/[ctx+0x1c4], copia 0x80 B del descriptor) en prepare/D0-entry. El D0Exit es nop: la parada real la manda el callback \Callback\PowerState (evento 14) — coherente con §3.

**hidclass.sys (Win10) — gestión de energía (reloj 4):** usa **PoFx** (Power Framework): PoFxRegisterDevice/PoFxActivateComponent/PoFxUnregisterDevice + contadores de referencia por motivo (IO / ResetIdleTimer / client request) y PoSetPowerState. IOCTL_HID_DEVICERESET_NOTIFICATION con cancel-routine notifica resets a los drivers superiores. **PoFx no existe en Win7** (llegó en Win8) — otra razón por la que el stack Win7 necesita el baile manual de elanown+recovery.

---

## Addendum 23/12 (RELOJ 5) — valores de suspensión originales comparados

- **Original AsusPTPFilter**: se re-inicializa por `\Callback\PowerState` → evento 14
  (S3) / 15 (resume) + **50 ms** (FUN_1400055ac restaura cfg+0x5b8=1, cfg+0x88=1…);
  **NO maneja IOCTL_HID_DEVICERESET_NOTIFICATION (0x2B01C0)** — verificado: sin string
  ni imm32 en el binario. Sus IRPs de power: WAIT_WAKE/POWER_SEQUENCE/SET_POWER/
  QUERY_POWER/DEVICE_USAGE_NOTIFICATION (strings 0x140010f80-0x140010f00).
- **hidclass Win10**: PoFx runtime-PM (PoFxIdleComponent/SetDeviceIdleTimeout/
  CompleteDevicePowerNotRequired) y **SÍ emite DEVICERESET_NOTIFICATION** a sus
  clientes ("Received IOCTL_HID_DEVICERESET_NOTIFICATION with a cancel routine."
  0x21c40; "DeviceResetNotificationFailed" 0x237d3).
- **v66 (código real, elan1200.c)**: ElanRecover L2565 — escalera: reinicio PnP
  (ResumeRestart=1, ≤400 intentos) → ElanFastWake (L3028) → PCI kick (1º y cada 4) →
  unmap/map → ControllerInit → 50 ms stall → ProbeAddresses → HIDI2C SET_POWER ON +
  60 ms → EnterTouchpadMode(1) → BusRecovery. WakeWaitMs = **3000 (1ª)/300 (resto)**.
  Comentario L2401 del propio v66: "when the machine wakes up nobody sends it a D0
  and the ACPI power resource behind it stays off" — **coincide con esta RE**.
  Tope RecoverTries=15 con mensaje de veredicto. Recomendación: primer WakeWaitMs
  3000→~300-500 ms (el original re-inicializa en 50 ms) y subir el tope de intentos.
