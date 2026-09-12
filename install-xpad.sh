#!/usr/bin/env bash
set -euo pipefail

# Instala la solución PRINCIPAL: mando detectado como Xbox 360 nativo vía el driver xpad
# (se activa cuando el mando aparece como 0283:0001)
#
# Uso:  sudo bash install-xpad.sh

if [[ "${EUID}" -ne 0 ]]; then
  echo "Ejecuta con sudo:  sudo bash install-xpad.sh" >&2
  exit 1
fi

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

echo "1) instalando script de arranque del driver xpad..."
install -m 0755 "${script_dir}/scripts/xpad-0283-add.sh" /usr/local/bin/xpad-0283-add.sh

echo "2) instalando regla udev..."
install -m 0644 "${script_dir}/udev/85-xpad-redragon-harrow.rules" /etc/udev/rules.d/85-xpad-redragon-harrow.rules
udevadm control --reload-rules

echo "3) aplicando al mando conectado ahora..."
/usr/local/bin/xpad-0283-add.sh || true
sleep 1

echo "4) estado:"
if grep -q "X-Box pad\|Xbox" /proc/bus/input/devices; then
  echo "   OK -> el mando ya es un gamepad nativo:"
  grep -B1 -A6 "X-Box pad\|Xbox" /proc/bus/input/devices
else
  echo "   El gamepad no aparece en /proc/bus/input/devices."
  echo "   Si el mando se muestra como 2563:0575, usa el modo de reserva:"
  echo "   sudo bash install-mapper.sh"
fi