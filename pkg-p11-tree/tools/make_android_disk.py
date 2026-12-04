#!/usr/bin/env python3
"""O59: NVMe test disk carrying a minimal Android /system tree.

Same GPT/FAT32/WAL layout as make_geph_disk.py, but directories and
files use real LFN entries (Android names exceed 8.3 and are
case-sensitive in the loader's view). Tree:

  /system/bin/{linker64, sh, toybox}
  /system/lib64/{libc,libdl,libm,ld-android,liblog,libc++,libcrypto,
                 libz,libprocessgroup,libbase,libcgrouprc,libselinux,
                 libpcre2,libpackagelistparser}.so

Usage: make_android_disk.py --root <extracted bionic tree> --out disk.raw
where the tree has system/... paths as extracted from the image.
"""
import argparse, struct, uuid, zlib
from pathlib import Path
S = 512
PART_START = 2048
PART_SECTORS = 131072
TOTAL = PART_START + PART_SECTORS + 2048
RESERVED = 32
FATS = 2
SPF = 1024
DATA_REL = RESERVED + FATS * SPF
WAL_START = 12
WAL_SECTORS = 10

def p16(b, o, v): struct.pack_into('<H', b, o, v)
def p32(b, o, v): struct.pack_into('<I', b, o, v)
def p64(b, o, v): struct.pack_into('<Q', b, o, v)
def crc(b): return zlib.crc32(b) & 0xffffffff

def gpt_header(current, backup, entries_lba, entry_crc):
    h = bytearray(S); h[:8] = b'EFI PART'; p32(h, 8, 0x10000); p32(h, 12, 92)
    p64(h, 24, current); p64(h, 32, backup); p64(h, 40, 34); p64(h, 48, TOTAL - 34)
    h[56:72] = uuid.UUID('41100000-0000-4000-8000-000000000411').bytes_le
    p64(h, 72, entries_lba); p32(h, 80, 128); p32(h, 84, 128); p32(h, 88, entry_crc)
    p32(h, 16, crc(h[:92])); return h

def short_alias(name, used):
    """Deterministic unique 8.3 alias for an LFN name."""
    if '.' in name:
        base, ext = name.rsplit('.', 1)
    else:
        base, ext = name, ''
    clean = ''.join(c for c in base.upper() if c.isalnum() or c in '_-')
    ext = ''.join(c for c in ext.upper() if c.isalnum())[:3]
    cand = clean[:8]
    alias = (cand.ljust(8) + ext.ljust(3)).encode()
    n = 1
    while alias in used:
        cand = (clean[:6] + '~' + str(n))[:8]
        alias = (cand.ljust(8) + ext.ljust(3)).encode()
        n += 1
    used.add(alias)
    return alias

def lfn_checksum(short11):
    s = 0
    for b in short11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s

def dir_bytes(entries, used):
    """entries: list of (name, attr, first_cluster, size). Returns bytes."""
    out = bytearray()
    for name, attr, first, size in entries:
        if name in ('.', '..'):
            e = bytearray(32)
            e[0:11] = (b'.          ' if name == '.' else b'..         ')
            e[11] = attr
            p16(e, 20, (first >> 16) & 0xffff); p16(e, 26, first & 0xffff)
            p32(e, 28, size)
            out += e
            continue
        alias = short_alias(name, used)
        need_lfn = not (len(name) <= 12 and name.upper() == name and
                        all(c.isalnum() or c in '_-. ' for c in name) and name.count('.') <= 1 and
                        len(name.split('.')[0]) <= 8 and (len(name.split('.')[1]) <= 3 if '.' in name else True))
        if need_lfn:
            units = [ord(c) for c in name]
            chunks = [units[i:i + 13] for i in range(0, len(units), 13)]
            chk = lfn_checksum(alias)
            for idx in range(len(chunks) - 1, -1, -1):
                e = bytearray(32)
                e[0] = (idx + 1) | (0x40 if idx == len(chunks) - 1 else 0)
                e[11] = 0x0F; e[13] = chk
                chars = chunks[idx]
                if idx == len(chunks) - 1 and len(chars) < 13:
                    chars = chars + [0x0000] + [0xFFFF] * (12 - len(chars))
                else:
                    chars = chars + [0xFFFF] * (13 - len(chars))
                pos = 0
                for off in (1, 14, 28):
                    take = 5 if off == 1 else (6 if off == 14 else 2)
                    for k in range(take):
                        p16(e, off + 2 * k, chars[pos]); pos += 1
                out += e
        e = bytearray(32)
        e[0:11] = alias; e[11] = attr
        p16(e, 20, (first >> 16) & 0xffff); p16(e, 26, first & 0xffff)
        p32(e, 28, size)
        out += e
    return bytes(out)

def create(out, root: Path):
    bin_files = ['linker64', 'sh', 'toybox']
    lib_files = ['libc.so', 'libdl.so', 'libm.so', 'ld-android.so', 'liblog.so',
                 'libc++.so', 'libcrypto.so', 'libz.so', 'libprocessgroup.so',
                 'libbase.so', 'libcgrouprc.so', 'libselinux.so', 'libpcre2.so',
                 'libpackagelistparser.so']
    src = {
        'linker64': root / 'system/apex/com.android.runtime/bin/linker64',
        'sh': root / 'system/bin/sh',
        'toybox': root / 'system/bin/toybox',
        'libc.so': root / 'system/apex/com.android.runtime/lib64/bionic/libc.so',
        'libdl.so': root / 'system/apex/com.android.runtime/lib64/bionic/libdl.so',
        'libm.so': root / 'system/apex/com.android.runtime/lib64/bionic/libm.so',
        'ld-android.so': root / 'system/lib64/ld-android.so',   # APEX copy is a symlink to this one
        'liblog.so': root / 'system/lib64/liblog.so',
        'libc++.so': root / 'system/lib64/libc++.so',
        'libcrypto.so': root / 'system/lib64/libcrypto.so',
        'libz.so': root / 'system/lib64/libz.so',
        'libprocessgroup.so': root / 'system/lib64/libprocessgroup.so',
        'libbase.so': root / 'system/lib64/libbase.so',
        'libcgrouprc.so': root / 'system/lib64/libcgrouprc.so',
        'libselinux.so': root / 'system/lib64/libselinux.so',
        'libpcre2.so': root / 'system/lib64/libpcre2.so',
        'libpackagelistparser.so': root / 'system/lib64/libpackagelistparser.so',
    }
    data = {k: v.read_bytes() for k, v in src.items()}
    import os as _os
    ld_img = None
    if _os.environ.get('ANDROID_DISK_LD'):
        ld_img = (Path(__file__).parent / 'ld.config.txt').read_bytes()
    props_img = None
    if _os.environ.get('ANDROID_DISK_PROPS'):
        import importlib.util as _ilu
        _spec = _ilu.spec_from_file_location('mpa', str(Path(__file__).with_name('make_prop_area.py')))
        _mpa = _ilu.module_from_spec(_spec); _spec.loader.exec_module(_mpa)
        props_img = _mpa.build(_mpa.PROPS)
        data['getprop'] = (root / 'system/bin/toolbox').read_bytes()
        bin_files = bin_files + ['getprop']
    if _os.environ.get('ANDROID_DISK_BINDER'):
        data['bindertest'] = (root / 'system/bin/bindertest').read_bytes()
        bin_files = bin_files + ['bindertest']
    if _os.environ.get('ANDROID_DISK_SM'):
        for lib in ['libbinder.so', 'libutils.so', 'libvintf.so', 'libvndksupport.so',
                    'libhidl-gen-utils.so', 'libtinyxml2.so', 'libdl_android.so',
                    'libcutils.so']:
            data[lib] = (root / 'system/lib64' / lib).read_bytes()
            lib_files = lib_files + [lib]
        for b in ['servicemanager', 'service']:
            data[b] = (root / 'system/bin' / b).read_bytes()
            bin_files = bin_files + [b]
    if _os.environ.get('ANDROID_DISK_GLIBC'):
        # P1: host glibc runtime staged into /system/lib64 under non-bionic
        # names (ldx.so = ld-linux, libc.so.6), plus the probe binaries.
        data['ldx.so'] = Path('/lib64/ld-linux-x86-64.so.2').read_bytes()
        data['libc.so.6'] = Path('/lib/x86_64-linux-gnu/libc.so.6').read_bytes()
        lib_files = lib_files + ['ldx.so', 'libc.so.6']
        for b in ['ghello', 'dentsprobe', 'mfdprobe', 'selprobe', 'fdprobe', 'inoprobe', 'lowA', 'lowB', 'sup', 'lowfork']:
            bp = Path(__file__).parent / b
            if bp.exists():
                data[b] = bp.read_bytes()
                bin_files = bin_files + [b]
    std_on = bool(_os.environ.get('ANDROID_DISK_GLIBC_STD'))
    gnu_files = []; ubin_files = []
    if std_on:
        # P1 step 2: UNMODIFIED host coreutils with the standard PT_INTERP
        # (/lib64/ld-linux-x86-64.so.2) and the standard library layout.
        data['ld-linux-x86-64.so.2'] = Path('/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2').read_bytes()
        for lib in ['libc.so.6', 'libselinux.so.1', 'libpcre2-8.so.0', 'libacl.so.1', 'libattr.so.1']:
            key = 'g/' + lib
            data[key] = Path('/lib/x86_64-linux-gnu/' + lib).read_bytes()
            gnu_files.append(key)
        for b in ['ls', 'cat', 'cp']:
            key = 'gu/' + b
            data[key] = Path('/usr/bin/' + b).read_bytes()
            ubin_files.append(key)
    etc_se_files = []
    etc_vt_files = []
    fw_files = []
    if _os.environ.get('ANDROID_DISK_SM'):
        se_dir = root / 'system/etc/selinux'
        if se_dir.is_dir():
            for p in sorted(se_dir.iterdir()):
                if p.is_file():
                    key = 'se/' + p.name
                    data[key] = p.read_bytes()
                    etc_se_files.append(key)
        vt_dir = root / 'system/etc/vintf'
        if vt_dir.is_dir():
            for p in sorted(vt_dir.iterdir()):
                if p.is_file():
                    key = 'vt/' + p.name
                    data[key] = p.read_bytes()
                    etc_vt_files.append(key)
    if _os.environ.get('ANDROID_DISK_ART'):
        art_root = Path(_os.environ.get('ANDROID_ART_ROOT', str(root.parent / 'art')))
        apexlib = art_root / 'system/apex/com.android.art/lib64'
        for lib in ['libart.so', 'libartbase.so', 'libartpalette.so', 'libdexfile.so',
                    'libnativehelper.so', 'libnativeloader.so', 'libnativebridge.so',
                    'libprofile.so', 'libsigchain.so', 'libjavacore.so', 'libopenjdk.so',
                    'libopenjdkjvm.so', 'libandroidio.so', 'libexpat.so']:
            data[lib] = (apexlib / lib).read_bytes()
            lib_files = lib_files + [lib]
        for lib in ['libicu.so', 'libicuuc.so', 'libicui18n.so']:
            data[lib] = (art_root / 'system/apex/com.android.i18n/lib64' / lib).read_bytes()
            lib_files = lib_files + [lib]
        for lib in ['libbacktrace.so', 'liblz4.so', 'liblzma.so', 'libunwindstack.so',
                    'libziparchive.so', 'libprocinfo.so', 'heapprofd_client_api.so',
                    'libartpalette-system.so', 'libtombstoned_client.so']:
            data[lib] = (art_root / 'system/lib64' / lib).read_bytes()
            lib_files = lib_files + [lib]
        data['libcutils.so'] = (root / 'system/lib64/libcutils.so').read_bytes()   # palette-system dependency; normally added by the SM profile
        lib_files = lib_files + ['libcutils.so']
        data['libstatssocket.so'] = (art_root / 'system/apex/com.android.os.statsd/lib64/libstatssocket.so').read_bytes()
        lib_files = lib_files + ['libstatssocket.so']
        data['libdl_android.so'] = (root / 'system/lib64/libdl_android.so').read_bytes()   # libart.so DT_NEEDED; normally added by the SM profile
        lib_files = lib_files + ['libdl_android.so']
        data['dalvikvm64'] = (art_root / 'system/apex/com.android.art/bin/dalvikvm64').read_bytes()
        bin_files = bin_files + ['dalvikvm64']
        for jar, jp in [('core-oj.jar', 'system/apex/com.android.art/javalib/core-oj.jar'),
                        ('core-libart.jar', 'system/apex/com.android.art/javalib/core-libart.jar'),
                        ('apache-xml.jar', 'system/apex/com.android.art/javalib/apache-xml.jar'),
                        ('bouncycastle.jar', 'system/apex/com.android.art/javalib/bouncycastle.jar'),
                        ('okhttp.jar', 'system/apex/com.android.art/javalib/okhttp.jar'),
                        ('conscrypt.jar', 'system/apex/com.android.conscrypt/javalib/conscrypt.jar')]:
            key = 'fw/' + jar
            data[key] = (art_root / jp).read_bytes()
            fw_files.append(key)
        hello = art_root / 'hello.jar'
        if hello.is_file():
            data['fw/hello.jar'] = hello.read_bytes()
            fw_files.append('fw/hello.jar')
        cd64 = art_root / 'crash_dump64'
        if cd64.is_file():
            data['crash_dump64'] = cd64.read_bytes()   # A-9: bionic's debuggerd pseudothread execs /apex/com.android.runtime/bin/crash_dump64
    if _os.environ.get('ANDROID_DISK_SVC'):
        data['svcprobe'] = (root / 'system/bin/svcprobe').read_bytes()
        bin_files = bin_files + ['svcprobe']
    if _os.environ.get('ANDROID_DISK_PS'):
        data['pipestress'] = (root / 'system/bin/pipestress').read_bytes()
        bin_files = bin_files + ['pipestress']
    if _os.environ.get('ANDROID_DISK_FE4'):
        data['forkexec4'] = (root / 'system/bin/forkexec4').read_bytes()
        bin_files = bin_files + ['forkexec4']
    if _os.environ.get('ANDROID_DISK_FE3'):
        data['forkexec3'] = (root / 'system/bin/forkexec3').read_bytes()
        bin_files = bin_files + ['forkexec3']
    if _os.environ.get('ANDROID_DISK_MC'):
        data['mapcheck'] = (root / 'system/bin/mapcheck').read_bytes()
        bin_files = bin_files + ['mapcheck']
    if _os.environ.get('ANDROID_DISK_FE2'):
        data['forkexec2'] = (root / 'system/bin/forkexec2').read_bytes()
        bin_files = bin_files + ['forkexec2']
    if _os.environ.get('ANDROID_DISK_FE'):
        data['forkexec'] = (root / 'system/bin/forkexec').read_bytes()
        bin_files = bin_files + ['forkexec']
    # cluster plan: 2=root, then dirs (system, bin, lib64), then file chains
    def dir_clusters(nbytes): return max(1, (nbytes + S - 1) // S)
    used_root, used_sys, used_bin, used_lib = set(), set(), set(), set()
    sys_entries = [('bin', 0x10, 0, 0), ('lib64', 0x10, 0, 0)]
    if etc_se_files or etc_vt_files:
        sys_entries.append(('etc', 0x10, 0, 0))
    if fw_files:
        sys_entries.append(('framework', 0x10, 0, 0))
    etc_entries = []
    if etc_se_files: etc_entries.append(('selinux', 0x10, 0, 0))
    if etc_vt_files: etc_entries.append(('vintf', 0x10, 0, 0))
    bin_entries = [(n, 0x20, 0, len(data[n])) for n in bin_files]
    lib_entries = [(n, 0x20, 0, len(data[n])) for n in lib_files]
    # pre-size dirs (dot entries are 8.3-clean, no LFN)
    def est(entries):
        n = 2  # . and ..
        for name, *_ in entries:
            n += 1 + (len(name) + 12) // 13
        return n * 32
    apex_files = ['crash_dump64'] if 'crash_dump64' in data else []
    apex_cl = dir_clusters(est([('com.android.runtime', 0x10, 0, 0)])) if apex_files else 0
    car_cl = dir_clusters(est([('bin', 0x10, 0, 0)])) if apex_files else 0
    carbin_cl = dir_clusters(est([('crash_dump64', 0x20, 0, len(data['crash_dump64']))])) if apex_files else 0
    dev_entries = [('__properties__', 0x20, 0, len(props_img))] if props_img else []
    ld_entries = [('ld.config.txt', 0x20, 0, len(ld_img))] if ld_img else []
    ld_cl = dir_clusters(est(ld_entries)) if ld_img else 0
    sys_cl = dir_clusters(est(sys_entries)); bin_cl = dir_clusters(est(bin_entries)); lib_cl = dir_clusters(est(lib_entries))
    etc_cl = dir_clusters(est(etc_entries)) if etc_entries else 0
    se_cl = dir_clusters(est([(k[3:], 0x20, 0, len(data[k])) for k in etc_se_files])) if etc_se_files else 0
    vt_cl = dir_clusters(est([(k[3:], 0x20, 0, len(data[k])) for k in etc_vt_files])) if etc_vt_files else 0
    fw_cl = dir_clusters(est([(k[3:], 0x20, 0, len(data[k])) for k in fw_files])) if fw_files else 0
    g64_cl = dir_clusters(est([('ld-linux-x86-64.so.2', 0x20, 0, len(data['ld-linux-x86-64.so.2']))])) if std_on else 0
    lroot_cl = dir_clusters(est([('x86_64-linux-gnu', 0x10, 0, 0)])) if std_on else 0
    gnu_cl = dir_clusters(est([(k[2:], 0x20, 0, len(data[k])) for k in gnu_files])) if std_on else 0
    usr_cl = dir_clusters(est([('bin', 0x10, 0, 0)])) if std_on else 0
    ubin_cl = dir_clusters(est([(k[3:], 0x20, 0, len(data[k])) for k in ubin_files])) if std_on else 0
    dev_cl = dir_clusters(est(dev_entries)) if props_img else 0
    nxt = 2
    root_cl = nxt; nxt += 1
    sys_first = nxt; nxt += sys_cl
    bin_first = nxt; nxt += bin_cl
    lib_first = nxt; nxt += lib_cl
    etc_first = 0; se_first = 0; vt_first = 0
    if etc_entries:
        etc_first = nxt; nxt += etc_cl
        if etc_se_files: se_first = nxt; nxt += se_cl
        if etc_vt_files: vt_first = nxt; nxt += vt_cl
    fw_first = 0
    if fw_files:
        fw_first = nxt; nxt += fw_cl
    dev_first = 0; props_first = 0
    if props_img:
        dev_first = nxt; nxt += dev_cl
        props_first = nxt; nxt += (len(props_img) + S - 1) // S
    ld_first = 0; ldcfg_first = 0
    if ld_img:
        ld_first = nxt; nxt += ld_cl
        ldcfg_first = nxt; nxt += (len(ld_img) + S - 1) // S
    apex_first = 0; car_first = 0; carbin_first = 0
    if apex_files:
        apex_first = nxt; nxt += apex_cl
        car_first = nxt; nxt += car_cl
        carbin_first = nxt; nxt += carbin_cl
    g64_first = 0; lroot_first = 0; gnu_first = 0; usr_first = 0; ubin_first = 0
    if std_on:
        g64_first = nxt; nxt += g64_cl
        lroot_first = nxt; nxt += lroot_cl
        gnu_first = nxt; nxt += gnu_cl
        usr_first = nxt; nxt += usr_cl
        ubin_first = nxt; nxt += ubin_cl
    std_keys = (['ld-linux-x86-64.so.2'] + gnu_files + ubin_files) if std_on else []
    file_first = {}
    for n in bin_files + lib_files + etc_se_files + etc_vt_files + fw_files + apex_files + std_keys:
        file_first[n] = nxt
        nxt += (len(data[n]) + S - 1) // S
    fat = bytearray(SPF * S)
    p32(fat, 0, 0x0ffffff8); p32(fat, 4, 0xffffffff); p32(fat, 8, 0x0fffffff)
    def chain(first, count):
        for i in range(count):
            p32(fat, (first + i) * 4, first + i + 1 if i < count - 1 else 0x0fffffff)
    chain(sys_first, sys_cl); chain(bin_first, bin_cl); chain(lib_first, lib_cl)
    if etc_entries:
        chain(etc_first, etc_cl)
        if etc_se_files: chain(se_first, se_cl)
        if etc_vt_files: chain(vt_first, vt_cl)
    if fw_files: chain(fw_first, fw_cl)
    if props_img:
        chain(dev_first, dev_cl); chain(props_first, (len(props_img) + S - 1) // S)
    if ld_img:
        chain(ld_first, ld_cl); chain(ldcfg_first, (len(ld_img) + S - 1) // S)
    if apex_files:
        chain(apex_first, apex_cl); chain(car_first, car_cl); chain(carbin_first, carbin_cl)
    if std_on:
        chain(g64_first, g64_cl); chain(lroot_first, lroot_cl); chain(gnu_first, gnu_cl)
        chain(usr_first, usr_cl); chain(ubin_first, ubin_cl)
    for n, fc in file_first.items():
        chain(fc, (len(data[n]) + S - 1) // S)
    _root_entries = [('system', 0x10, sys_first, 0)]
    if props_img: _root_entries.append(('dev', 0x10, dev_first, 0))
    if ld_img: _root_entries.append(('linkerconfig', 0x10, ld_first, 0))
    if apex_files: _root_entries.append(('apex', 0x10, apex_first, 0))
    if std_on:
        _root_entries.append(('lib64', 0x10, g64_first, 0))
        _root_entries.append(('lib', 0x10, lroot_first, 0))
        _root_entries.append(('usr', 0x10, usr_first, 0))
    lddir = b''
    if ld_img:
        used_ld = set()
        lddir = dir_bytes([('.', 0x10, ld_first, 0), ('..', 0x10, root_cl, 0)], used_ld) + dir_bytes([('ld.config.txt', 0x20, ldcfg_first, len(ld_img))], used_ld)
    rootdir = dir_bytes(_root_entries, used_root)
    devdir = b''
    if props_img:
        used_dev = set()
        devdir = dir_bytes([('.', 0x10, dev_first, 0), ('..', 0x10, root_cl, 0)], used_dev) + dir_bytes([('__properties__', 0x20, props_first, len(props_img))], used_dev)
    dots_sys = dir_bytes([('.', 0x10, sys_first, 0), ('..', 0x10, root_cl, 0)], used_sys)
    _sys_ents = [('bin', 0x10, bin_first, 0), ('lib64', 0x10, lib_first, 0)]
    if etc_entries: _sys_ents.append(('etc', 0x10, etc_first, 0))
    if fw_files: _sys_ents.append(('framework', 0x10, fw_first, 0))
    sysdir = dots_sys + dir_bytes(_sys_ents, used_sys)
    etcdir = b''; sedir = b''; vtdir = b''
    if etc_entries:
        used_etc, used_se, used_vt = set(), set(), set()
        dots_etc = dir_bytes([('.', 0x10, etc_first, 0), ('..', 0x10, sys_first, 0)], used_etc)
        _etc_ents = []
        if etc_se_files: _etc_ents.append(('selinux', 0x10, se_first, 0))
        if etc_vt_files: _etc_ents.append(('vintf', 0x10, vt_first, 0))
        etcdir = dots_etc + dir_bytes(_etc_ents, used_etc)
        if etc_se_files:
            dots_se = dir_bytes([('.', 0x10, se_first, 0), ('..', 0x10, etc_first, 0)], used_se)
            sedir = dots_se + dir_bytes([(k[3:], 0x20, file_first[k], len(data[k])) for k in etc_se_files], used_se)
        if etc_vt_files:
            dots_vt = dir_bytes([('.', 0x10, vt_first, 0), ('..', 0x10, etc_first, 0)], used_vt)
            vtdir = dots_vt + dir_bytes([(k[3:], 0x20, file_first[k], len(data[k])) for k in etc_vt_files], used_vt)
    dots_bin = dir_bytes([('.', 0x10, bin_first, 0), ('..', 0x10, sys_first, 0)], used_bin)
    bindir = dots_bin + dir_bytes([(n, 0x20, file_first[n], len(data[n])) for n in bin_files], used_bin)
    dots_lib = dir_bytes([('.', 0x10, lib_first, 0), ('..', 0x10, sys_first, 0)], used_lib)
    libdir = dots_lib + dir_bytes([(n, 0x20, file_first[n], len(data[n])) for n in lib_files], used_lib)
    apexdir = b''; cardir = b''; carbindir = b''
    if apex_files:
        used_apex, used_car, used_carbin = set(), set(), set()
        dots_apex = dir_bytes([('.', 0x10, apex_first, 0), ('..', 0x10, root_cl, 0)], used_apex)
        apexdir = dots_apex + dir_bytes([('com.android.runtime', 0x10, car_first, 0)], used_apex)
        dots_car = dir_bytes([('.', 0x10, car_first, 0), ('..', 0x10, apex_first, 0)], used_car)
        cardir = dots_car + dir_bytes([('bin', 0x10, carbin_first, 0)], used_car)
        dots_carbin = dir_bytes([('.', 0x10, carbin_first, 0), ('..', 0x10, car_first, 0)], used_carbin)
        carbindir = dots_carbin + dir_bytes([('crash_dump64', 0x20, file_first['crash_dump64'], len(data['crash_dump64']))], used_carbin)
    fwdir = b''
    if fw_files:
        used_fw = set()
        dots_fw = dir_bytes([('.', 0x10, fw_first, 0), ('..', 0x10, sys_first, 0)], used_fw)
        fwdir = dots_fw + dir_bytes([(k[3:], 0x20, file_first[k], len(data[k])) for k in fw_files], used_fw)
    g64dir = b''; lrootdir = b''; gnudir = b''; usrdir = b''; ubindir = b''
    if std_on:
        used_g64, used_lroot, used_gnu, used_usr, used_ubin = set(), set(), set(), set(), set()
        g64dir = dir_bytes([('.', 0x10, g64_first, 0), ('..', 0x10, root_cl, 0)], used_g64) + dir_bytes([('ld-linux-x86-64.so.2', 0x20, file_first['ld-linux-x86-64.so.2'], len(data['ld-linux-x86-64.so.2']))], used_g64)
        lrootdir = dir_bytes([('.', 0x10, lroot_first, 0), ('..', 0x10, root_cl, 0)], used_lroot) + dir_bytes([('x86_64-linux-gnu', 0x10, gnu_first, 0)], used_lroot)
        gnudir = dir_bytes([('.', 0x10, gnu_first, 0), ('..', 0x10, lroot_first, 0)], used_gnu) + dir_bytes([(k[2:], 0x20, file_first[k], len(data[k])) for k in gnu_files], used_gnu)
        usrdir = dir_bytes([('.', 0x10, usr_first, 0), ('..', 0x10, root_cl, 0)], used_usr) + dir_bytes([('bin', 0x10, ubin_first, 0)], used_usr)
        ubindir = dir_bytes([('.', 0x10, ubin_first, 0), ('..', 0x10, usr_first, 0)], used_ubin) + dir_bytes([(k[3:], 0x20, file_first[k], len(data[k])) for k in ubin_files], used_ubin)
    mbr = bytearray(S); mbr[446 + 4] = 0xEE; p32(mbr, 446 + 8, 1)
    p32(mbr, 446 + 12, min(TOTAL - 1, 0xffffffff)); mbr[510:512] = b'\x55\xaa'
    entries = bytearray(128 * 128); e = entries[:128]
    e[:16] = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le
    e[16:32] = uuid.UUID('41100000-0000-4000-8000-000000000412').bytes_le
    struct.pack_into('<QQQ', e, 32, PART_START, PART_START + PART_SECTORS - 1, 0)
    nm = 'Alex OS Android'.encode('utf-16le'); e[56:56 + len(nm)] = nm
    entries[:128] = e
    ec = crc(entries); backup_entries = TOTAL - 33
    boot = bytearray(S); boot[:3] = b'\xeb\x58\x90'; boot[3:11] = b'ALEXOS  '
    p16(boot, 11, 512); boot[13] = 1; p16(boot, 14, RESERVED); boot[16] = FATS
    p16(boot, 17, 0); p16(boot, 19, 0); boot[21] = 0xf8; p16(boot, 22, 0)
    p16(boot, 24, 63); p16(boot, 26, 255); p32(boot, 28, PART_START)
    p32(boot, 32, PART_SECTORS); p32(boot, 36, SPF); p16(boot, 40, 0)
    p16(boot, 42, 0); p32(boot, 44, 2); p16(boot, 48, 1); p16(boot, 50, 6)
    boot[64] = 0x80; boot[66] = 0x29; p32(boot, 67, 0x41100411)
    boot[71:82] = b'ALEXOS DATA'; boot[82:90] = b'FAT32   '; boot[510:512] = b'\x55\xaa'
    fsinfo = bytearray(S); p32(fsinfo, 0, 0x41615252); p32(fsinfo, 484, 0x61417272)
    p32(fsinfo, 488, PART_SECTORS - DATA_REL - (nxt - 3)); p32(fsinfo, 492, nxt)
    p32(fsinfo, 508, 0xaa550000)
    wal = bytearray(S); p32(wal, 0, 0x314c4157); p32(wal, 4, 1)
    p64(wal, 8, WAL_START); p32(wal, 16, WAL_SECTORS); p32(wal, 508, crc(wal[:508]))
    def coff(cl): return PART_START + DATA_REL + (cl - 2)
    with Path(out).open('wb') as f:
        f.truncate(TOTAL * S)
        def wr(lba, payload): f.seek(lba * S); f.write(payload)
        wr(0, mbr); wr(1, gpt_header(1, TOTAL - 1, 2, ec)); wr(2, entries)
        wr(backup_entries, entries); wr(TOTAL - 1, gpt_header(TOTAL - 1, 1, backup_entries, ec))
        wr(PART_START, boot); wr(PART_START + 1, fsinfo)
        wr(PART_START + 6, boot); wr(PART_START + 7, fsinfo)
        wr(PART_START + WAL_START, wal)
        wr(PART_START + RESERVED, fat); wr(PART_START + RESERVED + SPF, fat)
        wr(coff(root_cl), rootdir)
        wr(coff(sys_first), sysdir)
        wr(coff(bin_first), bindir)
        wr(coff(lib_first), libdir)
        if fw_files: wr(coff(fw_first), fwdir)
        if etc_entries:
            wr(coff(etc_first), etcdir)
            if etc_se_files: wr(coff(se_first), sedir)
            if etc_vt_files: wr(coff(vt_first), vtdir)
        if props_img:
            wr(coff(dev_first), devdir)
            f.seek(coff(props_first) * S); f.write(props_img)
        if ld_img:
            wr(coff(ld_first), lddir)
            f.seek(coff(ldcfg_first) * S); f.write(ld_img)
        if apex_files:
            wr(coff(apex_first), apexdir)
            wr(coff(car_first), cardir)
            wr(coff(carbin_first), carbindir)
        if std_on:
            wr(coff(g64_first), g64dir)
            wr(coff(lroot_first), lrootdir)
            wr(coff(gnu_first), gnudir)
            wr(coff(usr_first), usrdir)
            wr(coff(ubin_first), ubindir)
        for n, fc in file_first.items():
            f.seek(coff(fc) * S); f.write(data[n])
    print(f'android disk: {out} (dirs sys={sys_cl} bin={bin_cl} lib={lib_cl} clusters)')

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', required=True)
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    create(a.out, Path(a.root))
