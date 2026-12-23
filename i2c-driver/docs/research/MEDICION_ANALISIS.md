# MEDICION_ANALISIS — estado bueno del ELAN1200 en Linux (2026-12-22)
Fuente: medir-panel.txt + diag.txt (usuario, Debian 13, kernel 7.1.8, ASUS X541UJ "pcgrande-old").

## 1. Estado bueno confirmado (features, vía hidraw correcto)
| Feature | Valor (working state) | Lectura v17 (driver crudo) | Veredicto |
|---|---|---|---|
| 0x02 | **0x05** | — | input-mode = 5 en estado bueno |
| 0x03 (modo) | **0x03** (y sigue 3 tras usar el dedo) | escribió 03 00 → leyó 03 03 00 | **el modo bueno = 3, igual que el que v17 lograba** |
| 0x05 | **0x03** | ff (basura) → "no existe" | **SÍ existe** — el bug era de lectura del driver crudo |
| 0x07 | **0x00** | ff (basura) → "no existe" | **SÍ existe** — ídem |
| 0x06 | 64 bytes de datos (blob) | canal fabricante | legible con tamaño 65 |
| 0x0B | EINVAL a 8 bytes | "128 bytes" | necesita tamaño exacto (probar 129 en v3) |
| 0x0C | EINVAL a 8 bytes | "650 bytes" | ídem (probar 651) |

### RESPUESTA A LA PREGUNTA DEL LEEME
> "Si en Linux el modo está en 3 y aún así manda 0x04, el problema es el orden
> o el momento de las órdenes."

**CONFIRMADO: el modo está en 3 y el panel manda 0x04 a 120 Hz (965 informes/8 s).**
→ El fallo de v17 NO es el valor del modo: es el **orden/timing de las órdenes**
(o el manejo de longitud de los frames) del driver crudo. Ver §4.

## 2. Informe 0x04 — 14 bytes totales (id + 13), ~120 Hz
20 muestras con un dedo. Estructura de datos:
- bytes 2-3 (LE16): estáticos 13 muestras y luego descienden (0x07cb→0x0786) — **X**.
- bytes 4-5 (LE16): estáticos y luego ascienden (0x03ae→0x0424) — **Y**.
- bytes 6-7 (LE16): **+0x46 exacto por muestra, monotónico** (0x2830→0x2d26) —
  casi con seguridad un **contador/timestamp de escaneo** (no coordenada).
- bytes 8-9: constantes `01 00` durante todo el dedo — **tracking id = 1** (un contacto).
- bytes 10-11 (LE16): varían lento (0x4413-0x451c) — presión/ancho.
- bytes 12-13: `00 00` — reservado/padding.
- byte 1: `03` constante — flags (tip+botón) o recuento; el descriptor lo dirá.

Hipótesis alternativa: formato compacto de 3 contactos × 4 bytes (el `03` del byte 1
= recuento). El **descriptor de informe** (v3) lo resuelve sin adivinar.

## 3. Hechos dmesg/diag (Windows los necesita)
- Ruta del pad: **PCI 0000:00:15.1 → i2c_designware.1 → i2c-2 → i2c-ELAN1200:00**
  (slave HID "0018:04F3:3045"). i2c-1 = otro DesignWare (00:15.0, vacío).
- **I2C HID v1.00** (bcdVersion del descriptor = 1.0). Driver Linux = i2c_hid_acpi +
  hid-multitouch (nodos "Mouse" REL + "Touchpad" ABS_MT).
- Nodos evdev: Mouse = REL X/Y/wheel + BTN_LEFT/RIGHT; Touchpad = ABS_X/Y +
  ABS_MT_POSITION_X/Y + TRACKING_ID + WIDTH_MINOR + TOOL_TYPE.
- Warnings "incorrect report (2 vs 11/12 expected)" = respuestas cortas durante el
  sondeo con tamaños erróneos (0x0B/0x0C); no son fallos del panel.
- i2c_dev cargado → /dev/i2c-2 accesible para crudo.

## 4. Checklist para el driver elan1200 v19 (ruta RAW)
1. **Longitudes**: aceptar frames de entrada de 14 bytes (id 0x04 + 13) — v18 ya tiene
   el string "odd input frame len=%u": NO descartarlos como raros. El "0 de 60 lecturas"
   de v17 olió a frames descartados por longitud/timing.
2. **Orden de arranque** (el de i2c-hid, que funciona):
   leer descriptor HID (26B) → leer descriptor de informe → **SET_POWER ON → RESET →
   SET_POWER ON** → (esperar estabilización ~100 ms) → feature 0x03=3 si se desea modo
   touchpad → leer registro de entrada. Hacer el SET del modo ANTES del flujo, no después
   de haber leído frames.
3. **Tamaños de feature**: Get_Report exige el tamaño exacto del reporte (0x05/0x07 = 2 B,
   0x03 = 2 B, 0x06 = 65 B, 0x0B = 129?, 0x0C = 651?) — los `ff` de v17 = pedir 8 B a
   reportes de otro tamaño. El descriptor da los tamaños exactos.
4. **Reset entre modo y flujo**: si tras poner 0x03=3 el panel no manda nada, hacer
   RESET+SET_POWER ON DESPUÉS del SET del modo (orden de i2c-hid hid-multitouch no
   escribe features — el panel arranca ya en modo 3 por defecto tras reset).
   ⇒ PRUEBA CLAVE en v19: tras reset puro (sin escribir modo), ¿salen 0x04? Si sí,
   el "modo 3" es el ESTADO POR DEFECTO y las escrituras de v17 estorbaban.
5. El modo 3 persiste hasta perder corriente (v17) — no hace falta reescribirlo.

## 5. Implicaciones para RUTA_I2C_N15 (stack inbox)
- hidi2c hará exactamente lo que i2c_hid: descriptor + power/reset + leer 0x04.
  No hay nada "de fabricante" imprescindible para el flujo básico: **el panel arranca
  solo en modo 3 tras reset** (hipótesis §4.4) → hidi2c+SpbCx debería dar ratón/touchpad.
- El descriptor de informe (v3) define lo que Windows verá como HID → decide si el
  touchpad sale como "HID-compliant mouse" o como touchpad multitacto.
- El informe 0x04 (14 B) viajará intacto por hidi2c → el parseo lo hace hidclass/hidparse.

## 6. Siguiente medición
**medir-panel-v3.zip** (entregado): vuelca y descifra el descriptor de informe +
lee features con tamaños 16/65/129/651. Con ese output se cierra el diseño del driver.
