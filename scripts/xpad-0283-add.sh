#!/bin/bash
# Fuerza al driver xpad del kernel a atender el mando Redragon Harrow Pro G808-PRO
# cuando aparece como 0283:0001 (modo con interfaz XInput 0xFF/0x5D/0x01).
/sbin/modprobe xpad 2>/dev/null || true
sleep 0.2
echo "0283 0001" > /sys/bus/usb/drivers/xpad/new_id 2>/dev/null || true