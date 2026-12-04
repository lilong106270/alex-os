# O30 design notes — Bluetooth (USB HCI)

Scope (user route, 2026-10-23): Bluetooth over a USB dongle — HCI command/
event transport on the existing xHCI stack, device inquiry (scan), a
device list, and a Settings Bluetooth page. No fake radios: if no dongle
is present the page says so; if a scan finds nothing it says 0 devices.

## Transport (on xhci_hid3's controller, NOT a second stack)

A BT dongle enumerates as USB class E0/01/01 (Wireless/RF/Bluetooth).
HCI USB transport:
- HCI commands: EP0 class control transfer, bmRequestType 0x20,
  bRequest 0, wValue 0, wIndex 0, data = command packet
  (opcode u16 LE, param len u8, params). xhci_hid3_control() already does
  EP0 control transfers with caller bmRequestType — reusable as-is.
- HCI events: interrupt IN endpoint (usually EP1 IN, 16B, interval 1).
  Needs a generic interrupt-IN transfer on an arbitrary slot/EP — the
  HID path has xhci_hid3_configure_boot/submit for boot devices; add a
  small generic variant for the BT slot (poll from the shell thread,
  next to xhci_hid3_poll()).
- ACL data: bulk pair — present in the driver model (xhci_hid3_add_bulk)
  but O30 stops at inquiry results (names/RSSI optional); no pairing,
  no profiles. Boundary stated in the report.

Slot claiming: usb_enum already walks ports and classifies interfaces
(usb_enum_run_port gives iface_info). The BT module hooks enumeration:
if class E0 subclass 01 protocol 01 → SET_CONFIGURATION, record slot +
endpoint addresses from the config descriptor (parse via usb_desc
helpers like the MSC path does).

## HCI layer (new src/bt.c/h)

State: present, bd_addr[6], version, scanning, results[8] {addr, cod,
rssi, name?}. Commands used:
- HCI_Reset (0x0C03) → Command Complete event
- Read_BD_ADDR (0x1009)
- Read_Local_Version_Information (0x1001)
- Set_Event_Mask (0x0C01): enable inquiry result / inquiry complete /
  command complete / status
- HCI_Inquiry (0x0401): LAP 0x9E8B33, len param small (3 = 3.84s),
  num responses 0 (unlimited) → Inquiry Result events (parse BD_ADDR,
  CoD, clock offset; RSSI variant 0x22 if the controller reports it)
  → Inquiry Complete ends the scan.
Events are parsed from the interrupt endpoint stream: header
(code u8, len u8) then payload; a tiny FIFO since one transfer = one
event for QEMU's dongle.

Serial evidence: "[BT] dongle ok addr=XX:XX:XX:XX:XX:XX",
"[BT] inquiry done n=..", per device "[BT] dev <addr> cod=......".

## Settings page (index 12, appended — no existing index moves)

Sidebar is full: 12 items x 29px pitch ends at ry 354 of a 358 bound.
Adding page 13 requires: Settings window height 400 -> 432 and the
sidebar hit bound 358 -> 390. All existing item coordinates unchanged
(same origin, same pitch), so o13d/o21/o23/o24/o26/o28 clicks are
unaffected; only the window bottom edge moves (610 < taskbar).

Bluetooth page content:
- Status row: "蓝牙 Bluetooth: <dongle addr>" / "未检测到适配器 (no adapter)"
- Scan button: starts HCI_Inquiry; while scanning shows "扫描中..."
- Result rows: address + CoD (+ name if a remote name request is done —
  skip names in O30; address+CoD is honest data)
Log lines "bt page", "bt scan" via wm_log for the acceptance test.

## QEMU acceptance (tools/qemu_o30_test.py)

Add "-device usb-bt-dongle" (bus xhci.0). QEMU's dongle is a real HCI:
Reset/BD_ADDR work; its BD_ADDR is 52:54:00:12:34:56-ish (check at
runtime, assert the "[BT] dongle ok addr=" prefix + hex shape, not the
exact value). Inquiry on QEMU's virtual piconet finds 0 devices —
the check is that the scan completes (Inquiry Complete) and the page
renders "0 个设备" honestly.
Checks: BOOT_READY, BT_DONGLE (serial addr line), SETTINGS_OPEN,
BT_PAGE (sidebar idx 12 -> "settings page 12"), BT_SCAN (log + done),
STORAGE_PASS, POWEROFF.

## Boundaries (state in the report)
- BR/EDR HCI only up to inquiry results; no pairing/bonding, no ACL
  connections, no LE advertising/scan, no profiles (A2DP/HID-over-GATT).
- One dongle, the first E0/01/01 device found.
- Remote name requests not done; list shows address + device class.
