#!/usr/bin/env python3
"""o139 diagnostic #2 (not acceptance): timed serial lines + per-thread
CPU of the QEMU process + full register dump near the end. Purpose:
tell whether the post-arming stall is QEMU-side (a device/main thread
spinning, vCPUs starved) or guest-side (a vCPU spinning in spin())."""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag2-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
RUN_S = 210

def thread_ticks(pid):
    out = {}
    base = f"/proc/{pid}/task"
    try:
        for tid in os.listdir(base):
            try:
                with open(f"{base}/{tid}/stat") as fh:
                    parts = fh.read().rsplit(") ", 1)[1].split()
                # after comm: field3=state; utime is field14 -> idx 11,
                # stime field15 -> idx 12 (0-based from field3)
                out[int(tid)] = (int(parts[11]) + int(parts[12]),
                                 parts[0])
            except (OSError, ValueError, IndexError):
                pass
    except OSError:
        pass
    return out

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    sock = f"{TMP}/mon.sock"
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSO139D2,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-device", "ich9-usb-uhci1,id=uhci1",
            "-device", "ich9-usb-uhci2,id=uhci2",
            "-device", "ich9-usb-uhci3,id=uhci3",
            "-device", "usb-kbd,bus=ehci.0",
            "-device", "usb-mouse,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
    t0 = time.time()
    seen = 0
    prev_ticks = thread_ticks(p.pid)
    prev_t = time.time()
    dumped = False
    while time.time() - t0 < RUN_S:
        time.sleep(5)
        el = time.time() - t0
        try:
            with open(LOG, "rb") as fh:
                data = fh.read().decode(errors="replace")
        except OSError:
            data = ""
        lines = data.splitlines()
        for ln in lines[seen:]:
            print(f"[{el:6.1f}s] SERIAL: {ln}", flush=True)
        seen = len(lines)
        if el >= 30 and int(el) % 30 < 6:
            now = thread_ticks(p.pid)
            now_t = time.time()
            dt = now_t - prev_t
            busy = []
            for tid, (ticks, state) in sorted(now.items()):
                old = prev_ticks.get(tid, (ticks, state))[0]
                pct = (ticks - old) / dt  # 100 ticks = 1 core-second
                if pct > 0.02:
                    busy.append(f"tid{tid}={pct*100:.0f}%")
            print(f"[{el:6.1f}s] QEMU-CPU: " + (" ".join(busy) or "all idle"),
                  flush=True)
            prev_ticks, prev_t = now, now_t
        if el >= 195 and not dumped:
            dumped = True
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(sock)
                s.settimeout(1.0)
                def rd():
                    out = b""
                    try:
                        while out.count(b"(qemu)") < 1:
                            d = s.recv(65536)
                            if not d:
                                break
                            out += d
                    except OSError:
                        pass
                    return out.decode(errors="replace")
                s.sendall(b"\n"); rd()
                s.sendall(b"info registers\n")
                txt = rd()
                with open(f"{TMP}/registers.txt", "w") as fh:
                    fh.write(txt)
                for m in re.finditer(r"CPU#(\d+).*?RIP=([0-9a-f]{16}).*?RSP=([0-9a-f]{16})", txt, re.S):
                    print(f"[{el:6.1f}s] REG CPU#{m.group(1)} RIP={m.group(2)} RSP={m.group(3)}", flush=True)
                s.close()
            except OSError as e:
                print("monitor dump failed:", e, flush=True)
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock)
        s.sendall(b"quit\n")
        s.close()
    except OSError:
        pass
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
    print("DIAG2-DONE dir:", TMP)
    return 0

if __name__ == "__main__":
    sys.exit(main())
