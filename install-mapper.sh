#!/usr/bin/env bash
set -euo pipefail

# Instala la solución de RESERVA: gamepad virtual vía uinput (mapper)
# (se activa cuando el mando aparece como 2563:0575, modo ShanWan HID)
#
# Uso:  sudo bash install-mapper.sh

if [[ "${EUID}" -ne 0 ]]; then
  echo "Ejecuta con sudo:  sudo bash install-mapper.sh" >&2
  exit 1
fi

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
install_root="/opt/redragon-harrow"
mapper="${script_dir}/build/redragon_harrow_mapper"

echo "1) compilando el mapper si hace falta..."
if [[ ! -x "${mapper}" ]]; then
  if ! command -v gcc >/dev/null 2>&1; then
    echo "Error: no hay gcc y no existe binario pre-compilado (build/redragon_harrow_mapper)" >&2
    exit 1
  fi
  install -d -m 0755 "${script_dir}/build"
  gcc -Wall -Wextra -O2 -o "${mapper}" "${script_dir}/src/redragon_harrow_mapper.c"
fi

echo "2) instalando archivos en ${install_root}..."
install -d -m 0755 "${install_root}"
install -d -m 0755 "${install_root}/bin"
install -d -m 0755 "${install_root}/docs"
install -m 0755 "${mapper}" "${install_root}/bin/redragon_harrow_mapper"
install -m 0755 "${script_dir}/scripts/redragon-harrow-supervisor" "${install_root}/bin/redragon-harrow-supervisor"
install -m 0644 "${script_dir}/docs/protocol-notes.md" "${install_root}/docs/"
install -m 0644 "${script_dir}/README.md" "${install_root}/README.md" 2>/dev/null || true

echo "3) instalando servicio systemd y regla udev..."
install -m 0644 "${script_dir}/systemd/redragon-harrow.service" /etc/systemd/system/redragon-harrow.service
install -m 0644 "${script_dir}/udev/80-redragon-harrow.rules" /etc/udev/rules.d/80-redragon-harrow.rules
systemctl daemon-reload
udevadm control --reload-rules

echo "4) arrancando el servicio..."
systemctl enable --now redragon-harrow.service || true
sleep 2

systemctl is-active redragon-harrow.service
echo
echo "Verifica:"
echo "  journalctl -u redragon-harrow.service -f"
echo "  grep -A6 'Redragon Harrow Pro' /proc/bus/input/devices"
echo "  evtest"