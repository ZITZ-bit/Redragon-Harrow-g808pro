# Technical Notes

These notes capture the investigation behind `redragon_harrow_mapper`.

## Device

Linux Android-mode identity:

```text
2563:0575 ShenZhen ShanWan Technology Co., Ltd. ZD-V+ Wired Gaming Controller
```

Observed string descriptor:

```text
Android Gamepad
```

Windows behavior:

- The dongle initially appears like the Android/ShanWan HID device.
- Windows performs normal HID setup traffic.
- The dongle then re-enumerates as:

```text
045e:028e Xbox 360 Controller
```

The capture did not show an obvious vendor-specific command that Linux could
replay to force Xbox mode. Attempts to reproduce the switch with SET_IDLE,
descriptor reads, interrupt URBs, string descriptor reads, endpoint halt/reset,
and configuration reset did not reliably switch the device.

## Linux Strategy

The final approach is:

1. Claim both physical HID interfaces with usbfs.
2. Read `ep81` for gamepad state.
3. Drain `ep83`.
4. Create one `uinput` virtual gamepad per dongle.
5. Expose stable Linux input events that Steam understands.

The physical HID interfaces are claimed so Steam/GNOME do not consume the raw
Android-mode device directly.

## Report Shape

Neutral report:

```text
00 00 0f 80 80 80 80 00 00
```

Meaning:

```text
buttons = little-endian uint16 from bytes 0..1
hat     = byte2 & 0x0f
lx      = byte3, center 128
ly      = byte4, center 128
rx      = byte5, center 128
ry      = byte6, center 128
lt      = byte7, 0..255
rt      = byte8, 0..255
```

The stick bytes are converted from unsigned 8-bit to signed Linux abs range:

```text
axis = value * 257 - 32768
```

## Button Bits

Known mapping:

```text
b0  A
b1  B
b2  ignored system bit
b3  Y
b4  X
b5  ignored system bit
b6  LB
b7  RB
b8  LT pressed bit, ignored because LT is byte7 analog
b9  RT pressed bit, ignored because RT is byte8 analog
b10 Select
b11 Start
b12 Home/Xbox
b13 L3
b14 R3
```

## Steam/GNOME Interaction

Several bad states were seen while iterating:

- Advertising or emitting the wrong button order caused Select/Start/L3/R3 to
  shift in Steam.
- `BTN_MODE` must be advertised so SDL/Steam keeps the expected gamepad button
  order.
- Home is now emitted as `BTN_MODE` and works with Steam.
- Earlier hangs were mostly caused by stale endpoint handling, raw Select
  release delay, and a too-large `ep81` read timeout.

Important final details:

- `ep81` read timeout is 20 ms.
- `ep83` is drained even in normal mode.
- `EPROTO`/`EPIPE` on `ep81` or `ep83` triggers `USBDEVFS_CLEAR_HALT` and the
  mapper continues.
- Select has a virtual hold cap of 180 ms.
- The mapper emits uinput events only when mapped state changes.
- With `--rumble`, Linux `FF_RUMBLE` effects are forwarded to `ep02` as
  `00 08 00 SS WW 00 00 00`, matching Windows/XInput-mode captures.
- Steam's identify-controller ping was observed sending `32767` as the motor
  magnitude, so the mapper scales `0x0000..0x7fff` to `0x00..0xff` and
  saturates anything larger to `0xff`.
- The virtual uinput identity uses VID:PID `feed:5750` and version `0105`.
  It intentionally differs from the physical `2563:0575` dongle because Steam
  maps that physical ID to "Retro-bit Controller" through its controller
  database.

## Hotplug

`scripts/redragon-harrow-supervisor` is a persistent supervisor. It polls
`lsusb -d 2563:0575` once per second and manages mapper children by
`/dev/bus/usb/BBB/DDD` path.

This is intentionally simple and robust:

- It works if no dongle is present at service start.
- It starts new mappers when dongles appear.
- It stops children when dongles disappear.
- It supports multiple identical dongles.

The included udev rule does not run the mapper directly; it only asks systemd
to start the supervisor service when a dongle appears.

## Manual Debug Commands

Build:

```bash
make
```

Run all connected dongles under the supervisor:

```bash
sudo ./scripts/redragon-harrow-supervisor --rumble
```

Run with mapped button logs:

```bash
sudo ./scripts/redragon-harrow-supervisor --debug --rumble
```

Dump raw USB reports from `ep81` and `ep83`:

```bash
sudo ./scripts/redragon-harrow-supervisor --dump
```

Run one explicit device:

```bash
sudo ./build/redragon_harrow_mapper --debug --rumble /dev/bus/usb/001/023
```

If the mapper prints:

```text
read ep81 got Protocol error; clearing halt and continuing
```

it is clearing a halted endpoint and continuing. Occasional messages are
tolerated. Constant messages usually mean the dongle is in a bad state, the
controller is not paired, or another process is fighting for the USB interface.
