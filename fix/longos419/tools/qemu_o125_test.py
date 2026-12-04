#!/usr/bin/env python3
"""QEMU o125 measurement harness: tick rate vs HPET counter vs host.

Boots the instrumented kernel (sched.c prints [T125] tick/tt/irq
every 500 ticks), runs guest probe155 (MONOTONIC + RTC prints around
6 x 10 s guest nanosleeps), and timestamps each P155 line on host
arrival. Output is the raw numbers + ratios; interpretation is done
by whoever reads harness.out. Measurement only: exit 0 iff the probe
completed (P155 PASS seen)."""
import os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "m1")
    seen = {}          # line-key -> host time of first sighting
    try:
        ok = b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("READY:", ok, flush=True)
        boot = b.serial()
        for ln in boot.splitlines():
            if "[HPET]" in ln or "[APIC]" in ln:
                print("BOOT:", ln.strip(), flush=True)
        b.type_text("lxrun /p155\n")
        t0 = time.time()
        while time.time() - t0 < 600:
            s = b.serial()
            now = time.time()
            for m in re.finditer(r"P155 (T0|STEP \d|DONE|PASS)[^\r\n]*", s):
                key = m.group(0).split(" mono=")[0].split(" dmono=")[0]
                if key not in seen:
                    seen[key] = now
                    print(f"HOST {now - t0:8.2f}s  {m.group(0)}", flush=True)
            if "P155 PASS" in seen or any("PASS" in k for k in seen):
                break
            if "P155 PASS" in s:
                break
            time.sleep(0.05)
        s = b.serial()
        print("P155_PASS_SEEN:", "P155 PASS" in s, flush=True)
        # guest-side deltas from probe prints
        pts = {}
        for m in re.finditer(r"P155 (T0|STEP 6|DONE) mono=(\d+) rtc=(\d+)", s):
            pts[m.group(1)] = (int(m.group(2)), int(m.group(3)))
        for m in re.finditer(r"P155 DONE dmono=(\d+) drtc=(\d+)", s):
            print("GUEST dmono_ms:", m.group(1), "drtc_s:", m.group(2), flush=True)
        if "T0" in pts and "STEP 6" in pts:
            dm = pts["STEP 6"][0] - pts["T0"][0]
            dr = pts["STEP 6"][1] - pts["T0"][1]
            print(f"GUEST mono_delta_ms={dm} rtc_delta_s={dr}", flush=True)
            hk = [k for k in seen if k.startswith("P155 STEP 6")]
            h0 = [k for k in seen if k.startswith("P155 T0")]
            if hk and h0:
                dh = seen[hk[0]] - seen[h0[0]]
                print(f"HOST delta_s={dh:.2f}", flush=True)
                if dh > 0:
                    print(f"RATIO mono/host={(dm/1000)/dh:.4f}", flush=True)
                if dr > 0:
                    print(f"RATIO mono/rtc={(dm/1000)/dr:.4f}", flush=True)
                    print(f"RATIO rtc/host={dr/dh:.4f}", flush=True)
        # kernel-side: T125 samples tick vs HPET-derived tt vs irqs
        t125 = []
        for m in re.finditer(r"\[T125\] tick=([0-9a-fA-F]+) tt=([0-9a-fA-F]+) irq=([0-9a-fA-F]+)", s):
            t125.append(tuple(int(v, 16) for v in m.groups()))
        print(f"T125 samples: {len(t125)}", flush=True)
        for t in t125:
            print("T125 tick=%d tt=%d irq=%d tick-tt=%d" % (t[0], t[1], t[2], t[0] - t[1]), flush=True)
        if len(t125) >= 2:
            a, z = t125[0], t125[-1]
            dt, dtt, di = z[0] - a[0], z[1] - a[1], z[2] - a[2]
            print(f"T125 DELTAS dtick={dt} dtt={dtt} dirq={di}", flush=True)
            if dtt > 0:
                print(f"RATIO tick/tt={dt/dtt:.4f} irq/tt={di/dtt:.4f}", flush=True)
        print("O125-MEASURE:", "DONE" if "P155 PASS" in s else "INCOMPLETE", flush=True)
        return 0 if "P155 PASS" in s else 1
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
