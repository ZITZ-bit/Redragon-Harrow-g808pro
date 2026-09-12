#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "Ejecuta con sudo:  sudo bash /tmp/opencode/capture.sh" >&2
  exit 1
fi

# Localiza el mapper en este repo (funciona aunque esté clonado en otro sitio)
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
mapper="${script_dir}/../build/redragon_harrow_mapper"

dev=$(lsusb -d 2563:0575 | awk '{gsub(":", "", $4); print "/dev/bus/usb/" $2 "/" $4}' | head -n1)
if [[ -z "${dev}" ]]; then
  echo "El mando no aparece como 2563:0575 (modo ShanWan HID)."
  echo "Si aparece como 0283:0001 usa el modo xpad (install-xpad.sh)." >&2
  exit 1
fi

out="/tmp/redragon-harrow-capture.txt"
: > "${out}"

echo "MANDO ENCONTRADO: ${dev}"
echo
echo "Captura = 30 segundos. Mueve despacio y en orden:"
echo "  palitos (círculos), D-pad 4 direcciones, A B X Y, LB RB LT RT, L3 R3, Select Start Home"
echo
echo "No pulses Ctrl+C; para solo a los 30 s. Salida -> ${out}"

timeout 30 "${mapper}" --dump --in-ep=0x82 --no-secondary "${dev}" > "${out}" 2>&1 || true

echo
echo "CAPTURA TERMINADA: ${out}"
ls -la "${out}"