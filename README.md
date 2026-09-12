# Redragon Harrow Pro (G808-PRO) en Linux — solución completa

Soporte para el mando **Redragon Harrow Pro G808-PRO** en Arch/CachyOS/SteamOS.

Este chip ShanWan se re-enumera solo entre **dos identidades USB**:

| Identidad | Cómo lo ve Linux | Solución |
|---|---|---|
| `0283:0001` **"Controller"** (interfaz XInput 0xFF/0x5D/0x01) | Teclado + ratón basura | **PRINCIPAL:** forzar el driver del kernel `xpad` → gamepad Xbox 360 nativo |
| `2563:0575` "ShanWan ZD-V+ Wired Gaming Controller" | Gamepad HID roto ("HORI CO.,LTD. Gamepad") | **RESERVA:** mapper que lee el USB crudo y expone un gamepad virtual vía uinput |

## Uso

```bash
# Solución principal (xpad). Instala regla udev + script y la activa ya.
sudo bash install-xpad.sh

# Si el mando está en modo 2563:0575 y no aparece como gamepad:
sudo bash install-mapper.sh
```

Verificación rápida:

```bash
grep -A6 'X-Box pad' /proc/bus/input/devices
evtest          # escoje el dispositivo Xbox/gamepad y prueba
```

## Instalación manual (si quieres hacerlo a mano)

Es solo hacer que `xpad` mire este dispositivo:

```bash
sudo modprobe xpad
echo "0283 0001" | sudo tee /sys/bus/usb/drivers/xpad/new_id
```

El gamepad aparece como **"Generic X-Box pad"** (`js0`/`eventN`) con sticks, D-pad, gatillos analógicos y vibración.

Para que sobreviva reinicios/reconexiones se usa la regla udev
`udev/85-xpad-redragon-harrow.rules` → `RUN+="/usr/local/bin/xpad-0283-add.sh"`.

## Modo de reserva (2563:0575)

Adaptación de https://github.com/knifesk/reddragon-harrow-pro-steamos (MIT):

- El source original asumía un dongle con endpoint IN `0x81` y dos interfaces.
- Para el mando **cableado** G808-PRO, el endpoint IN es `0x82` de una sola interfaz.
  Cambios: `--in-ep=0x82`, `--no-secondary` (interfaz secundaria opcional,
  endpoint configurable vía `--in-ep=`/`--secondary-ep=`).

```bash
sudo bash install-mapper.sh
# servicio: systemd/redragon-harrow.service (supervisor + mapper + rumble)
```

### Calibrar el formato de datos (solo si el modo de reserva responde raro)

Esto escribe a `/tmp/redragon-harrow-capture.txt` una captura cruda de 30 s:

```bash
sudo bash tools/capture.sh
# mientras corre, mueve palitos/botones despacio
```

## Cómo funciona el modo xpad

El mando en modo `0283:0001` presenta una interfaz con la firma **XInput**
(clase `0xFF`, subclase `0x5D`/93, protocolo `0x01`) y dos endpoints interrupt
(IN 32 B / OUT 32 B). `xpad` acepta cualquier dispositivo así y lo trata como
Xbox 360; solo le falta que se lo asignen (su tabla no incluye el VID `0x0283`),
por eso se usa `new_id`.

## Referencias

- Notas de protocolo de la versión original: `docs/protocol-notes.md`
- Proyecto original (dongle): <https://github.com/knifesk/reddragon-harrow-pro-steamos>

## Licencia

MIT. Crédito al proyecto original por el mapper y las notas de protocolo.