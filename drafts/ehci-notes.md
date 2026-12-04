# O29 design notes — EHCI driver + USB speed display

Scope (user route, 2026-10-23): EHCI (USB 2.0 host) driver so LongOS is no
longer xHCI-only, plus device speed identification/display for xHCI ports.
Settings/System display reads real hardware state; nothing faked.

## EHCI driver (new src/ehci.c/h, build.py add 'ehci.c')

Registration: same pattern as other PCI drivers — driver_t probe matches
PCI class 0x0C / subclass 0x03 / prog-if 0x20 (xHCI probes 0x30, no clash).
Register in kernel.c line 91 chain next to xhci_driver.

Init sequence:
1. BAR: USBBASE (PCI 0x10) MMIO; PCI command MEM|BME on.
2. Caps: CAPLENGTH (op regs offset), HCIVERSION, HCSPARAMS (N_PORTS),
   HCCPARAMS (EECP pointer, 64-bit addr cap, programmable frame list).
3. BIOS handoff if EECP: USBLEGSUP OS semaphore set, poll BIOS semaphore
   clear (guard-bounded busy loop — init runs pre-interrupts, tick frozen;
   same busy-wait discipline as hda.c).
4. USBSTS HCHalted → USBCMD HCRESET, poll reset bit clear.
5. CONFIGFLAG = 1 (route all ports to EHCI).
6. DMA structures (physical == virtual, aligned statics like ahci/hda):
   - Periodic frame list: 1024 x u32, all Terminate (frame list base reg).
   - Async QH (head of async schedule): horizontal link to itself,
     H-bit (head of reclamation), endpoint speed HS, NAK reload 0.
   - A small static qTD pool for control transfers.
7. USBCMD: RS run + ASE (async schedule enable) + frame-list size 1024.
   USBINTR: leave interrupts off; poll qTD Active bit.
8. Ports: PP power on (PORTSC), poll CCS connect; on connect: if line
   status says FS/LS and a companion exists it is not ours — QEMU test
   setup has no UHCI companion, HS device only. Port reset (PORTSC RESET,
   ~50 ms busy wait), PE set + reset bit timing per spec → device is HS.
9. Control transfers on EP0 (async schedule): qTD chain SETUP(8B) /
   DATA(toggle) / STATUS, maxpacket from descriptor bMaxPacketSize0 after
   first 8-byte read. Enumerate: GET_DESCRIPTOR device (18B) + config
   header; print VID/PID + class. SET_ADDRESS + SET_CONFIGURATION so the
   device reaches CONFIGURED state (MSC BOT bulk traffic is OUT of scope).

Serial evidence lines: "[EHCI] controller ok ports=N", "[EHCI] port 1:
high-speed device vid=XXXX pid=XXXX".

## xHCI speed display

- PORTSC bits [13:10] = port speed (1 FS / 2 LS / 3 HS / 4 SS / 5 SS+).
  Add XHCI_PORT_SPEED_MASK to xhci_hw.h + xhci_hw_port_speed() helper.
- System Monitor (W_SYSTEM) stats view gains a "USB:" line:
  controllers present (xHCI/EHCI) + per connected xHCI port speed name.
  desktop.c reads via small APIs (xhci_hw handle is internal to
  xhci_hid3 — expose a summary function there, e.g. xhci_usb_summary()).

## QEMU acceptance (tools/qemu_o29_test.py)

Machine additions over the standard fixture:
-device qemu-xhci,id=xhci -drive if=none,id=usbd1,... -device usb-storage,drive=usbd1,bus=xhci.0
-device ich9-usb-ehci1,id=ehci -drive if=none,id=usbd2,... -device usb-storage,drive=usbd2,bus=ehci.0
Checks: boot ready; [EHCI] controller line; EHCI enumeration line with the
storage device's VID/PID (QEMU usb-storage = 46f4:0001? verify at runtime);
sysmon USB line ink after opening System window; storagetest PASS;
poweroff. (usb-storage on QEMU = "QEMU USB HARD DISK" — descriptor read is
all we need; no BOT.)

## Boundaries (state them in the report)
- EHCI: control-transfer enumeration only (no bulk/MSC BOT, no HID on
  EHCI — HID stays on xHCI), HS devices only, no companion UHCI handoff.
- Speed display covers xHCI ports (PORTSC speed field); EHCI device shown
  as High-Speed (chirp result), no per-port FS/LS distinction.
