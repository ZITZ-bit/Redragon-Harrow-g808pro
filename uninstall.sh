#!/usr/bin/env bash
set -euo pipefail

# Desinstala ambas soluciones.
# Uso:  sudo bash uninstall.sh

if [[ "${EUID}" -ne 0 ]]; then
  echo "Ejecuta con sudo:  sudo bash uninstall.sh" >&2
  exit 1
fi

echo "Desinstalando modo xpad (0283:0001)..."
rm -f /etc/udev/rules.d/85-xpad-redragon-harrow.rules
rm -f /usr/local/bin/xpad-0283-add.sh

echo "Desinstalando mapper (2563:0575)..."
systemctl disable --now redragon-harrow.service 2>/dev/null || true
rm -f /etc/systemd/system/redragon-harrow.service
rm -f /etc/udev/rules.d/80-redragon-harrow.rules
rm -rf /opt/redragon-harrow

udevadm control --reload-rules
systemctl daemon-reload

echo "Listo. Reinicia el mando (desconecta/y conecta) para volver al estado original."