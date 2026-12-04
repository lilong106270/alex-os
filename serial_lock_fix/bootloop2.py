#!/usr/bin/env python3
# Boot loop v2: preserve serial logs; on a missing marker, report how far
# the boot got (NVMe READY line) and the last serial bytes.
import subprocess, time, os, shutil
ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
MARKER = "[SCHED] preemptive"
ok = 0
for i in range(10):
    TMP = f"/tmp/bootloop2-{i}"
    shutil.rmtree(TMP, ignore_errors=True); os.makedirs(TMP)
    subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
    log = f"{TMP}/serial.log"
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{TMP}/mon.sock,server=on,wait=off",
        "-no-reboot", "-no-shutdown"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    found = False; t0 = time.time()
    while time.time() - t0 < 90:
        time.sleep(2)
        try:
            if MARKER in open(log, errors="ignore").read(): found = True; break
        except FileNotFoundError: pass
    p.terminate()
    try: p.wait(timeout=5)
    except Exception: p.kill()
    if found:
        ok += 1; print(f"boot {i+1}: marker=OK after {time.time()-t0:.0f}s", flush=True)
        shutil.rmtree(TMP, ignore_errors=True)
    else:
        data = open(log, errors="ignore").read() if os.path.exists(log) else ""
        print(f"boot {i+1}: marker=MISSING after 90s; nvme_ready={'[NVMe STORAGE] READY' in data}; serial_bytes={len(data)}; kept {TMP}", flush=True)
        print("TAIL:", repr(data[-300:]), flush=True)
print(f"RESULT2: {ok}/10 boots with intact marker")
