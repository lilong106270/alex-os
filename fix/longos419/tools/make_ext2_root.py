#!/usr/bin/env python3
"""Build a GPT disk whose data partition is an ext2 volume carrying the
P2 glibc rootfs (standard layout, dereferenced host files + ghello +
ld.config). The volume is created with the host's mke2fs -d from a
real directory tree - the P2 replacement for the hand-rolled FAT
disk builder. Usage: make_ext2_root.py --out <disk.img>"""
import argparse, base64, glob, os, re, shutil, struct, subprocess, sys, tempfile, uuid, zlib

S = 512
HERE = os.path.dirname(os.path.abspath(__file__))


def p32(b, o, v): struct.pack_into('<I', b, o, v)
def p64(b, o, v): struct.pack_into('<Q', b, o, v)
def crc(b): return zlib.crc32(b) & 0xffffffff


def build_rootdir(root):
    def put(rel, src, deref=True):
        dst = os.path.join(root, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst, follow_symlinks=deref)

    host_lib = "/lib/x86_64-linux-gnu"
    libs = ["libc.so.6", "libselinux.so.1", "libpcre2-8.so.0", "libacl.so.1",
            "libattr.so.1", "libcrypto.so.3", "libtinfo.so.6", "libm.so.6",
            "libmd.so.0", "libbz2.so.1.0", "liblzma.so.5", "libz.so.1", "libzstd.so.1",
            "libapt-pkg.so.6.0", "libapt-private.so.0.0", "libcap.so.2",
            "libgcrypt.so.20", "libgpg-error.so.0", "liblz4.so.1", "libstdc++.so.6",
            "libgcc_s.so.1", "libsystemd.so.0", "libudev.so.1", "libxxhash.so.0",
            "libseccomp.so.2", "libexpat.so.1", "libcrypt.so.1",
            # o88 (P3 step 7): curl 8.5.0 + openssl closure. libcurl's
            # own NEEDED set is NOT covered by the direct-NEEDED
            # assertion below, but the guest loader resolves it
            # recursively, so every one of these must ship.
            "libcurl.so.4", "libssl.so.3", "libnghttp2.so.14", "libidn2.so.0",
            "librtmp.so.1", "libssh.so.4", "libpsl.so.5", "libgssapi_krb5.so.2",
            "libldap.so.2", "liblber.so.2", "libbrotlidec.so.1", "libunistring.so.5",
            "libgnutls.so.30", "libhogweed.so.6", "libnettle.so.8", "libgmp.so.10",
            "libkrb5.so.3", "libk5crypto.so.3", "libcom_err.so.2", "libkrb5support.so.0",
            "libsasl2.so.2", "libbrotlicommon.so.1", "libp11-kit.so.0", "libtasn1.so.6",
            "libkeyutils.so.1", "libresolv.so.2", "libffi.so.8",
            # o112 (P6b step 6a): real libwayland client for wltest/GTK.
            "libwayland-client.so.0",
            # o113 (P6b step 6b): GTK3 closure for gtkhello.
            "libX11.so.6", "libXau.so.6", "libXcomposite.so.1", "libXcursor.so.1",
            "libXdamage.so.1", "libXdmcp.so.6", "libXext.so.6", "libXfixes.so.3",
            "libXi.so.6", "libXinerama.so.1", "libXrandr.so.2", "libXrender.so.1",
            "libatk-1.0.so.0", "libatk-bridge-2.0.so.0", "libatspi.so.0",
            "libblkid.so.1", "libcairo-gobject.so.2", "libcairo.so.2",
            "libdatrie.so.1", "libdbus-1.so.3", "libepoxy.so.0",
            "libfontconfig.so.1", "libfreetype.so.6", "libfribidi.so.0",
            "libgdk-3.so.0", "libgdk_pixbuf-2.0.so.0", "libgio-2.0.so.0",
            "libglib-2.0.so.0", "libgmodule-2.0.so.0", "libgobject-2.0.so.0",
            "libgraphite2.so.3", "libgtk-3.so.0", "libharfbuzz.so.0",
            "libjpeg.so.8", "libmount.so.1", "libpango-1.0.so.0",
            "libpangocairo-1.0.so.0", "libpangoft2-1.0.so.0", "libpixman-1.so.0",
            "libpng16.so.16", "libthai.so.0", "libwayland-cursor.so.0",
            # o114 (P6b step 6c): Qt6 closure for qthello (app +
            # wayland platform/shell plugin direct+transitive set).
            "libEGL.so.1", "libGLX.so.0", "libGLdispatch.so.0", "libOpenGL.so.0",
            "libQt6Core.so.6", "libQt6DBus.so.6", "libQt6Gui.so.6",
            "libQt6WaylandClient.so.6", "libQt6Widgets.so.6", "libb2.so.1",
            "libdouble-conversion.so.3", "libgomp.so.1", "libicui18n.so.74",
            "libmd4c.so.0", "libpcre2-16.so.0",
            "libwayland-egl.so.1", "libxcb-render.so.0", "libxcb-shm.so.0",
            "libxcb.so.1", "libxkbcommon.so.0",
            # o91: rustc's link line asks for -lm/-lpthread/-ldl/-lrt/
            # -lutil by name. Ship the versioned stubs plus the libm
            # linker script; the bare .so names for the other four are
            # symlinks created below (glibc >= 2.34 keeps them as
            # separate stubs, so a symlink is exactly what ld wants).
            "libm.so", "libmvec.so.1", "libpthread.so.0", "libdl.so.2",
            "librt.so.1", "libutil.so.1",
            # o92: sqlite3 closure (rest already shipped: libz/libm/
            # libtinfo/libc).
            "libsqlite3.so.0", "libreadline.so.8",
            # o89 (P3 step 8): gcc 13.3 closure. cc1's own NEEDED set
            # (libisl/libmpc/libmpfr, via libbfd libsframe) and ld's
            # (libbfd/libctf/libjansson) are NOT covered by the
            # direct-NEEDED assertion below (cc1/as/ld are not all in
            # tools the same way), so they are listed here by hand
            # from host readelf -d, like the o88 libcurl closure.
            "libisl.so.23", "libmpc.so.3", "libmpfr.so.6",
            "libbfd-2.42-system.so", "libsframe.so.1", "libctf.so.0",
            "libjansson.so.4",
            # o91 (P3 step 10): rustc 1.75 driver closure - the driver
            # .so itself, the std dylib rustc links, and LLVM 17.
            "librustc_driver-234e49097c8e48f4.so",
            "libstd-74aa92219e1a8d2b.so", "libLLVM-17.so.1",
            # o91 transitive tail (host ldd of driver+LLVM; NOT in
            # rustc's direct NEEDED set, so the assertion below does
            # not catch these - r1 died on libedit.so.2 in the guest).
            "libedit.so.2", "libbsd.so.0", "libxml2.so.2",
            "libicuuc.so.74", "libicudata.so.74"]
    tools = ["ls", "cat", "cp", "mkdir", "rm", "md5sum", "ln", "readlink", "mv", "chmod", "touch", "stat",
             "bash", "grep", "sed", "sort", "head", "tail", "wc", "uniq", "cut", "tr", "tee", "xargs",
             "find", "tar", "gzip", "date", "seq", "mktemp", "env", "basename", "dirname",
             "cmp", "echo", "printf", "true", "false",
             "dpkg", "dpkg-deb", "dpkg-query", "dpkg-split", "diff",
             "apt-get", "apt-cache", "apt-config", "apt",
             "python3.12", "perl", "git", "curl", "openssl",
             "gcc", "gcc-13", "as", "ld", "rustc",
             # o92 (P3 fill-in): sqlite3 CLI - the last corpus item.
             "sqlite3"]
    put("lib64/ld-linux-x86-64.so.2", f"{host_lib}/ld-linux-x86-64.so.2")
    for lib in libs:
        put(f"lib/x86_64-linux-gnu/{lib}", f"{host_lib}/{lib}")
    for tool in tools:
        put(f"usr/bin/{tool}", f"/usr/bin/{tool}")
    put("usr/bin/awk", "/usr/bin/mawk")
    # Seed files for the o81 smoke corpus: a passwd for cut(1) and the
    # corpus script itself (kept beside this builder for review).
    with open(os.path.join(HERE, "smoke.sh")) as fh:
        smoke = fh.read()
    os.makedirs(os.path.join(root, "etc"), exist_ok=True)
    with open(os.path.join(root, "etc", "passwd"), "w") as fh:
        fh.write("root:x:0:0:root:/root:/usr/bin/bash\nalex:x:1000:1000:Alex:/home/alex:/usr/bin/bash\nbin:x:2:2:bin:/bin:/usr/sbin/nologin\nnobody:x:65534:65534:nobody:/nonexistent:/usr/sbin/nologin\n")
    # o98: minimal /etc/group for musl initgroups (nginx user alex);
    # passwd untouched (o81 smoke asserts its first field is root).
    # o103: bin/nobody added - LTP tests drop privileges via
    # getpwnam("nobody") in setup and TBROK'd without it.
    with open(os.path.join(root, "etc", "group"), "w") as fh:
        fh.write("root:x:0:\ndaemon:x:1:\nusers:x:100:\nalex:x:1000:\nnogroup:x:65534:\n")   # o120perm: daemon/users are stock groups - chmod07 TBROK'd in setup because getgrnam("users") and its getgrnam("daemon") fallback both missed
    # o98 service pilot: static musl nginx + pilot config + web root.
    _ngx = os.path.join(HERE, "nginx-pilot")
    if os.path.exists(os.path.join(_ngx, "nginx")):
        put("usr/bin/nginx", os.path.join(_ngx, "nginx"))
        os.chmod(os.path.join(root, "usr", "bin", "nginx"), 0o755)
        put("etc/nginx.conf", os.path.join(_ngx, "nginx.conf"))
        os.makedirs(os.path.join(root, "var", "www"), exist_ok=True)
        with open(os.path.join(_ngx, "index.html")) as fh:
            _idx = fh.read()
        with open(os.path.join(root, "var", "www", "index.html"), "w") as fh:
            fh.write(_idx)
    with open(os.path.join(root, "smoke.sh"), "w") as fh:
        fh.write(smoke)
    # /tmp must exist or mktemp(1) fails and downstream cases misfire.
    os.makedirs(os.path.join(root, "tmp"), exist_ok=True)
    os.chmod(os.path.join(root, "tmp"), 0o1777)
    # o82 (P3 step 1): a real fixture .deb built with the host's own
    # dpkg-deb, for the guest dpkg to extract and install offline.
    deb_stage = os.path.join(root, "..", "debstage")
    os.makedirs(os.path.join(deb_stage, "DEBIAN"), exist_ok=True)
    os.makedirs(os.path.join(deb_stage, "usr", "share", "alex-hello"), exist_ok=True)
    os.chmod(os.path.join(deb_stage, "DEBIAN"), 0o755)   # dpkg-deb rejects 770
    with open(os.path.join(deb_stage, "DEBIAN", "control"), "w") as fh:
        fh.write("Package: alex-hello\nVersion: 1.0\nArchitecture: amd64\n"
                 "Maintainer: Alex OS <alex@alexos>\n"
                 "Description: Alex OS P3 dpkg fixture package\n")
    with open(os.path.join(deb_stage, "usr", "share", "alex-hello", "hello.txt"), "w") as fh:
        fh.write("ALEX-DEB-HELLO-42\n")
    # o82: dpkg's install-time program check needs sh (as a PATH name),
    # ldconfig and start-stop-daemon (sbin), plus a stock admindir
    # skeleton in the guest root for non---root installs.
    put("usr/sbin/ldconfig", "/usr/sbin/ldconfig")
    put("usr/sbin/start-stop-daemon", "/usr/sbin/start-stop-daemon")
    sh_link = os.path.join(root, "usr", "bin", "sh")
    if not os.path.exists(sh_link):
        os.symlink("bash", sh_link)
    # o85: python3 as the conventional name for the 3.12 interpreter.
    py_link = os.path.join(root, "usr", "bin", "python3")
    if not os.path.exists(py_link):
        os.symlink("python3.12", py_link)
    # o84: maintainer scripts run under #!/bin/sh, and the guest root
    # has no /bin at all - apt-driven postinst exec then fails ENOENT.
    # A real copy (not a symlink) so script startup never depends on
    # link resolution.
    os.makedirs(os.path.join(root, "bin"), exist_ok=True)
    shutil.copy2("/usr/bin/bash", os.path.join(root, "bin", "sh"))
    for sub in ("info", "updates", "triggers"):
        os.makedirs(os.path.join(root, "var", "lib", "dpkg", sub), exist_ok=True)
    with open(os.path.join(root, "var", "lib", "dpkg", "status"), "w") as fh:
        fh.write("")
    # o83: a second fixture WITH a postinst, for the chroot+#! step.
    deb2_stage = os.path.join(root, "..", "debstage2")
    os.makedirs(os.path.join(deb2_stage, "DEBIAN"), exist_ok=True)
    os.makedirs(os.path.join(deb2_stage, "usr", "share", "alex-hello"), exist_ok=True)
    os.chmod(os.path.join(deb2_stage, "DEBIAN"), 0o755)
    with open(os.path.join(deb2_stage, "DEBIAN", "control"), "w") as fh:
        fh.write("Package: alex-hello2\nVersion: 1.0\nArchitecture: amd64\n"
                 "Maintainer: Alex OS <alex@alexos>\n"
                 "Description: Alex OS P3 dpkg postinst fixture package\n")
    with open(os.path.join(deb2_stage, "DEBIAN", "postinst"), "w") as fh:
        fh.write("#!/bin/sh\necho POSTINST-RAN-42 > /usr/share/alex-hello/postinst-ran\n")
    os.chmod(os.path.join(deb2_stage, "DEBIAN", "postinst"), 0o755)
    with open(os.path.join(deb2_stage, "usr", "share", "alex-hello", "hello.txt"), "w") as fh:
        fh.write("ALEX-DEB-HELLO-42\n")
    deb_out = os.path.join(root, "pkgs", "alex-hello_1.0_amd64.deb")
    os.makedirs(os.path.dirname(deb_out), exist_ok=True)
    subprocess.check_call(["dpkg-deb", "--build", "--root-owner-group",
                           deb_stage, deb_out])
    deb2_out = os.path.join(root, "pkgs", "alex-hello2_1.0_amd64.deb")
    subprocess.check_call(["dpkg-deb", "--build", "--root-owner-group",
                           deb2_stage, deb2_out])
    # o84: apt methods + a flat file:// repo over both fixtures, with a
    # generated Packages index and a minimal Release (apt refuses a
    # repo with no Release file even when trusted).
    for meth in ("file", "copy", "store", "gpgv"):
        put(f"usr/lib/apt/methods/{meth}", f"/usr/lib/apt/methods/{meth}")
    # apt reads dpkg's architecture tables at startup and dies without
    # them ("E: Error reading the CPU table"); they are plain data.
    for tbl in ("cputable", "tupletable", "ostable", "abitable"):
        put(f"usr/share/dpkg/{tbl}", f"/usr/share/dpkg/{tbl}")
    os.makedirs(os.path.join(root, "etc", "apt", "apt.conf.d"), exist_ok=True)
    os.makedirs(os.path.join(root, "etc", "apt", "sources.list.d"), exist_ok=True)
    import hashlib
    pool = os.path.join(root, "repo", "pool")
    os.makedirs(pool, exist_ok=True)
    stanzas = []
    for deb_path, rel in ((deb_out, "pool/alex-hello_1.0_amd64.deb"),
                          (deb2_out, "pool/alex-hello2_1.0_amd64.deb")):
        dst = os.path.join(root, "repo", rel)
        shutil.copy2(deb_path, dst)
        fields = subprocess.run(["dpkg-deb", "--field", deb_path],
                                capture_output=True, text=True).stdout.strip()
        data = open(deb_path, "rb").read()
        stanzas.append(f"{fields}\nFilename: {rel}\nSize: {len(data)}\n"
                       f"SHA256: {hashlib.sha256(data).hexdigest()}\n")
    packages = ("\n".join(stanzas)).encode()
    with open(os.path.join(root, "repo", "Packages"), "wb") as fh:
        fh.write(packages)
    import email.utils
    with open(os.path.join(root, "repo", "Release"), "w") as fh:
        fh.write("Origin: AlexOS\nLabel: AlexOS offline fixtures\n"
                 f"Date: {email.utils.formatdate(usegmt=True)}\n"
                 "Suite: stable\nCodename: alex\nArchitectures: amd64\n"
                 "Components: main\nSHA256:\n "
                 f"{hashlib.sha256(packages).hexdigest()} {len(packages)} Packages\n")
    # o85: Python 3.12 stdlib, pruned for the 96MiB volume: drop test
    # suites, tkinter, ensurepip, venv, pydoc_data, __phello__ and all
    # __pycache__, plus the config dir (its 27MB is the libpython3.12.a
    # static archive for embedders, not runtime; _sysconfigdata lives
    # in the stdlib root and is copied by the tree copy). Pruned tree
    # is ~14MB (full tree is 55MB); the 3.12 binary itself needs only
    # libm/libz/libexpat/libc (no separate libpython).
    def _py_ignore(dirpath, names):
        ignored = []
        for n in names:
            if n in ("test", "tkinter", "ensurepip", "venv", "pydoc_data",
                     "__phello__", "__pycache__") or n.startswith("config-3.12"):
                ignored.append(n)
        return ignored
    shutil.copytree("/usr/lib/python3.12", os.path.join(root, "usr", "lib", "python3.12"),
                    ignore=_py_ignore)
    # o86: Perl 5.38 core library (perl-base, 5.1MB: strict/warnings/
    # Carp/Config/Cwd/IO/POSIX/Socket + auto/ XS objects). /usr/share/
    # perl5 (Debian tool modules: Dpkg/Git/Debconf) and perl5/5.38
    # (Locale::gettext/Text::Iconv) are niche and deferred. The perl
    # binary is ET_DYN and needs only libm/libc/libcrypt.
    shutil.copytree("/usr/lib/x86_64-linux-gnu/perl-base",
                    os.path.join(root, "usr", "lib", "x86_64-linux-gnu", "perl-base"))
    # o87: git 2.43 core: the binary needs only libpcre2-8/libz/libc
    # (all already shipped). Ship git-core WITH symlinks preserved:
    # its helpers are symlinks to the git binary, and a dereferencing
    # copy would materialise ~150 x 4MB copies. Templates for init.
    # Host fact: core porcelain (init/add/commit/log/status/diff/
    # local clone) all run with an empty GIT_EXEC_PATH, i.e. they are
    # builtins and do not exec helpers; remote-http needs
    # libcurl-gnutls.so.4 (a different SONAME from the libcurl.so.4
    # shipped in o88) and stays a documented boundary.
    shutil.copytree("/usr/lib/git-core", os.path.join(root, "usr", "lib", "git-core"),
                    symlinks=True)
    shutil.copytree("/usr/share/git-core", os.path.join(root, "usr", "share", "git-core"))
    # o89: gcc 13.3. Host facts (gcc -print-prog-name / -v, readelf):
    # cc1 + collect2 live in /usr/libexec/gcc/x86_64-linux-gnu/13/,
    # NOT /usr/lib/gcc/.../13/ - the disk must mirror the libexec
    # path or the driver cannot find its compiler. The driver runs
    # cc1 (absolute libexec path), then "as" and collect2->"ld" via
    # PATH, so /usr/bin/as and /usr/bin/ld ship as real binaries
    # (tools list above, dereferenced). Default -pie link uses
    # Scrt1.o + crtbeginS.o/crtendS.o; libc.so is a linker script
    # pointing at /lib/x86_64-linux-gnu/libc.so.6 (shipped) and
    # libc_nonshared.a; libgcc_s.so is a script GROUPing
    # libgcc_s.so.1 + -lgcc, so libgcc.a ships too. collect2 is
    # passed -plugin liblto_plugin.so by the driver, so it ships
    # (68KB, libc only). cc1 is a non-PIE ET_EXEC (30.5MB) and goes
    # through the o85 low-address path + slow per-page load.
    put("usr/libexec/gcc/x86_64-linux-gnu/13/cc1",
        "/usr/libexec/gcc/x86_64-linux-gnu/13/cc1")
    put("usr/libexec/gcc/x86_64-linux-gnu/13/collect2",
        "/usr/libexec/gcc/x86_64-linux-gnu/13/collect2")
    put("usr/libexec/gcc/x86_64-linux-gnu/13/liblto_plugin.so",
        "/usr/libexec/gcc/x86_64-linux-gnu/13/liblto_plugin.so")
    for crt in ("crtbegin.o", "crtbeginS.o", "crtend.o", "crtendS.o",
                "libgcc.a", "libgcc_s.so"):
        put(f"usr/lib/gcc/x86_64-linux-gnu/13/{crt}",
            f"/usr/lib/gcc/x86_64-linux-gnu/13/{crt}")
    for crt in ("Scrt1.o", "crt1.o", "crti.o", "crtn.o", "libc.so",
                "libc_nonshared.a"):
        put(f"usr/lib/x86_64-linux-gnu/{crt}",
            f"/usr/lib/x86_64-linux-gnu/{crt}")
    # o89: stdio.h header closure, computed on the host with
    # gcc -H -E (25 files, 145,504 bytes) + stdc-predef.h, which the
    # -H listing does NOT show (cc1 preincludes it, so features.h's
    # #include is a guarded no-op on the host) but a guest compile
    # fails without: features.h:480 fatal error, run2 evidence.
    # It lives at top-level /usr/include (libc6-dev), not multiarch.
    for hdr in (
            "usr/include/stdc-predef.h",
            "usr/include/stdio.h",
            # o95: syslog.h closure for a guest C program calling
            # openlog/syslog: top-level stub + sys/syslog.h (needs
            # features.h/stdarg.h, already shipped) + bits/syslog-path.h.
            "usr/include/syslog.h",
            "usr/include/x86_64-linux-gnu/sys/syslog.h",
            "usr/include/x86_64-linux-gnu/bits/syslog-path.h",
            "usr/include/features.h",
            "usr/include/features-time64.h",
            "usr/include/x86_64-linux-gnu/bits/libc-header-start.h",
            "usr/include/x86_64-linux-gnu/bits/wordsize.h",
            "usr/include/x86_64-linux-gnu/bits/timesize.h",
            "usr/include/x86_64-linux-gnu/bits/long-double.h",
            "usr/include/x86_64-linux-gnu/sys/cdefs.h",
            "usr/include/x86_64-linux-gnu/gnu/stubs.h",
            "usr/include/x86_64-linux-gnu/gnu/stubs-64.h",
            "usr/include/x86_64-linux-gnu/bits/types.h",
            "usr/include/x86_64-linux-gnu/bits/typesizes.h",
            "usr/include/x86_64-linux-gnu/bits/time64.h",
            "usr/include/x86_64-linux-gnu/bits/types/__fpos_t.h",
            "usr/include/x86_64-linux-gnu/bits/types/__mbstate_t.h",
            "usr/include/x86_64-linux-gnu/bits/types/__fpos64_t.h",
            "usr/include/x86_64-linux-gnu/bits/types/__FILE.h",
            "usr/include/x86_64-linux-gnu/bits/types/FILE.h",
            "usr/include/x86_64-linux-gnu/bits/types/struct_FILE.h",
            "usr/include/x86_64-linux-gnu/bits/types/cookie_io_functions_t.h",
            "usr/include/x86_64-linux-gnu/bits/stdio_lim.h",
            "usr/include/x86_64-linux-gnu/bits/floatn.h",
            "usr/include/x86_64-linux-gnu/bits/floatn-common.h",
            "usr/lib/gcc/x86_64-linux-gnu/13/include/stddef.h",
            "usr/lib/gcc/x86_64-linux-gnu/13/include/stdarg.h"):
        put(hdr, "/" + hdr)
    # o90: Go 1.22.2 (Debian golang-go, installed on the host for this
    # step). go/compile/link/asm are statically linked ET_EXECs, so
    # no libc/interp closure is needed at all. Debian ships NO
    # precompiled stdlib .a files (pkg/ holds only tool + include),
    # so go build compiles stdlib from source: ship ONLY the 45
    # source dirs `go list -deps` reports for a fmt hello (non-test
    # files, 20.82MiB - .go 12.09MiB plus the .s/.h the assembler and
    # runtime need), not the whole 102MiB GOROOT src tree. The go
    # binary derives GOROOT from its own path (/usr/lib/go-1.22),
    # so the disk must mirror that exact path. VERSION + go.env +
    # pkg/include (asm headers) ship too; gofmt is not needed for a
    # build and is left out. CGO stays off in the probe, so the cgo
    # tool and gcc are not on this step's path.
    put("usr/lib/go-1.22/bin/go", "/usr/lib/go-1.22/bin/go")
    for gtool in ("compile", "link", "asm", "buildid", "pack"):
        put(f"usr/lib/go-1.22/pkg/tool/linux_amd64/{gtool}",
            f"/usr/lib/go-1.22/pkg/tool/linux_amd64/{gtool}")
    shutil.copytree("/usr/lib/go-1.22/pkg/include",
                    os.path.join(root, "usr", "lib", "go-1.22", "pkg", "include"))
    put("usr/lib/go-1.22/VERSION", "/usr/lib/go-1.22/VERSION")
    put("usr/lib/go-1.22/go.env", "/usr/lib/go-1.22/go.env")
    def _go_ignore(dirpath, names):
        return [n for n in names
                if n.endswith("_test.go") or n == "testdata"]
    for gpkg in ("cmp", "errors", "fmt", "internal/abi", "internal/bytealg",
                 "internal/chacha8rand", "internal/coverage/rtcov",
                 "internal/cpu", "internal/fmtsort", "internal/goarch",
                 "internal/godebugs", "internal/goexperiment", "internal/goos",
                 "internal/itoa", "internal/oserror", "internal/poll",
                 "internal/race", "internal/reflectlite",
                 "internal/safefilepath", "internal/syscall/execenv",
                 "internal/syscall/unix", "internal/testlog",
                 "internal/unsafeheader", "io", "io/fs", "math", "math/bits",
                 "os", "path", "reflect", "runtime", "runtime/internal/atomic",
                 "runtime/internal/math", "runtime/internal/sys",
                 "runtime/internal/syscall", "slices", "sort", "strconv",
                 "sync", "sync/atomic", "syscall", "time", "unicode",
                 "unicode/utf8", "unsafe"):
        shutil.copytree(f"/usr/lib/go-1.22/src/{gpkg}",
                        os.path.join(root, "usr", "lib", "go-1.22", "src", gpkg),
                        ignore=_go_ignore, dirs_exist_ok=True)   # io before io/fs, internal before internal/*: nested dirs must reuse the parent
    for pname in ("probe81.sh", "probe82.sh", "probe83.sh", "probe84.sh", "probe85.sh", "probe86.sh", "probe87.sh", "probe88.sh", "probe89.sh", "probe90.sh", "probe91.sh", "probe92-diag.sh", "probe93.sh", "probe94.sh", "probe95.sh", "probe96.sh", "probe97.sh", "probe98.sh", "probe99.sh", "probe100.sh", "probe101.sh", "probe102.sh", "probe103.sh", "probe104.sh", "probe105.sh", "probe106.sh", "probe107.sh", "probe108.sh", "probe109.sh", "probe110.sh", "probe111.sh", "probe112.sh", "probe113.sh", "probe114.sh", "probe115.sh", "probe116.sh", "probe117.sh", "probe118.sh", "probe119.sh", "probe120.sh", "probe121.sh", "probe122.sh", "probe123.sh", "probe124.sh", "probe125.sh", "probe126.sh", "probe127.sh", "probe128.sh", "probe129.sh", "probe130.sh", "probe131.sh"):
        probe = os.path.join(HERE, pname)
        if os.path.exists(probe):
            with open(probe) as fh:
                pdata = fh.read()
            with open(os.path.join(root, pname), "w") as fh:
                fh.write(pdata)
    if os.path.exists("/tmp/gotest"):
        shutil.copy("/tmp/gotest", os.path.join(root, "gotest"))
        os.chmod(os.path.join(root, "gotest"), 0o755)
    if os.path.exists("/tmp/mp101"):
        shutil.copy("/tmp/mp101", os.path.join(root, "mp101"))
        os.chmod(os.path.join(root, "mp101"), 0o755)
    if os.path.exists("/tmp/p110"):
        shutil.copy("/tmp/p110", os.path.join(root, "p110"))
        os.chmod(os.path.join(root, "p110"), 0o755)
    if os.path.exists("/tmp/p111bin"):
        shutil.copy("/tmp/p111bin", os.path.join(root, "p111"))
        os.chmod(os.path.join(root, "p111"), 0o755)
    if os.path.exists("/tmp/p112bin"):
        shutil.copy("/tmp/p112bin", os.path.join(root, "p112"))
        os.chmod(os.path.join(root, "p112"), 0o755)
    if os.path.exists("/tmp/p113bin"):
        shutil.copy("/tmp/p113bin", os.path.join(root, "p113"))
        os.chmod(os.path.join(root, "p113"), 0o755)
    if os.path.exists("/tmp/p114bin"):
        shutil.copy("/tmp/p114bin", os.path.join(root, "p114"))
        os.chmod(os.path.join(root, "p114"), 0o755)
    if os.path.exists("/tmp/p115bin"):
        shutil.copy("/tmp/p115bin", os.path.join(root, "p115"))
        os.chmod(os.path.join(root, "p115"), 0o755)
    if os.path.exists("/tmp/p125bin"):
        shutil.copy("/tmp/p125bin", os.path.join(root, "p125"))
        os.chmod(os.path.join(root, "p125"), 0o755)
    if os.path.exists("/tmp/p126bin"):
        shutil.copy("/tmp/p126bin", os.path.join(root, "p126"))
        os.chmod(os.path.join(root, "p126"), 0o755)
    if os.path.exists("/tmp/p127bin"):
        shutil.copy("/tmp/p127bin", os.path.join(root, "p127"))
        os.chmod(os.path.join(root, "p127"), 0o755)
    if os.path.exists("/tmp/p132bin"):
        shutil.copy("/tmp/p132bin", os.path.join(root, "p132"))
    if os.path.exists("/tmp/p133bin"):
        shutil.copy("/tmp/p133bin", os.path.join(root, "p133"))
        os.chmod(os.path.join(root, "p133"), 0o755)
    if os.path.exists("/tmp/p134bin"):
        shutil.copy("/tmp/p134bin", os.path.join(root, "p134"))
        os.chmod(os.path.join(root, "p134"), 0o755)
    if os.path.exists("/tmp/p135bin"):
        shutil.copy("/tmp/p135bin", os.path.join(root, "p135"))
        os.chmod(os.path.join(root, "p135"), 0o755)
    if os.path.exists("/tmp/p136bin"):
        shutil.copy("/tmp/p136bin", os.path.join(root, "p136"))
        os.chmod(os.path.join(root, "p136"), 0o755)
    if os.path.exists("/tmp/p137bin"):
        shutil.copy("/tmp/p137bin", os.path.join(root, "p137"))
        os.chmod(os.path.join(root, "p137"), 0o755)
    if os.path.exists("/tmp/p138bin"):
        shutil.copy("/tmp/p138bin", os.path.join(root, "p138"))
        os.chmod(os.path.join(root, "p138"), 0o755)
    if os.path.exists("/tmp/p138nfbin"):
        shutil.copy("/tmp/p138nfbin", os.path.join(root, "p138nf"))
        os.chmod(os.path.join(root, "p138nf"), 0o755)
    if os.path.exists("/tmp/p139bin"):
        shutil.copy("/tmp/p139bin", os.path.join(root, "p139"))
        os.chmod(os.path.join(root, "p139"), 0o755)
    if os.path.exists("/tmp/p140bin"):
        shutil.copy("/tmp/p140bin", os.path.join(root, "p140"))
        os.chmod(os.path.join(root, "p140"), 0o755)
    if os.path.exists("/tmp/p141bin"):
        shutil.copy("/tmp/p141bin", os.path.join(root, "p141"))
        os.chmod(os.path.join(root, "p141"), 0o755)
    if os.path.exists("/tmp/p142bin"):
        shutil.copy("/tmp/p142bin", os.path.join(root, "p142"))
        os.chmod(os.path.join(root, "p142"), 0o755)
    if os.path.exists("/tmp/p143bin"):
        shutil.copy("/tmp/p143bin", os.path.join(root, "p143"))
        os.chmod(os.path.join(root, "p143"), 0o755)
    if os.path.exists("/tmp/p144bin"):
        shutil.copy("/tmp/p144bin", os.path.join(root, "p144"))
    if os.path.exists("/tmp/p145bin"):
        shutil.copy("/tmp/p145bin", os.path.join(root, "p145"))
    if os.path.exists("/tmp/p146bin"):
        shutil.copy("/tmp/p146bin", os.path.join(root, "p146"))
    if os.path.exists("/tmp/p147bin"):
        shutil.copy("/tmp/p147bin", os.path.join(root, "p147"))
    if os.path.exists("/tmp/p148bin"):
        shutil.copy("/tmp/p148bin", os.path.join(root, "p148"))
    if os.path.exists("/tmp/p149bin"):
        shutil.copy("/tmp/p149bin", os.path.join(root, "p149"))
    if os.path.exists("/tmp/p150bin"):
        shutil.copy("/tmp/p150bin", os.path.join(root, "p150"))
    if os.path.exists("/tmp/p151bin"):
        shutil.copy("/tmp/p151bin", os.path.join(root, "p151"))
    if os.path.exists("/usr/bin/script"):
        shutil.copy("/usr/bin/script", os.path.join(root, "script"))
    if os.path.exists("/tmp/p152bin"):
        shutil.copy("/tmp/p152bin", os.path.join(root, "p152"))
    if os.path.exists("/tmp/p154bin"):
        shutil.copy("/tmp/p154bin", os.path.join(root, "p154"))
    if os.path.exists("/tmp/p155bin"):
        shutil.copy("/tmp/p155bin", os.path.join(root, "p155"))
    if os.path.exists("/tmp/p156bin"):
        shutil.copy("/tmp/p156bin", os.path.join(root, "p156"))
    if os.path.exists("/tmp/p157bin"):
        shutil.copy("/tmp/p157bin", os.path.join(root, "p157"))
    if os.path.exists("/tmp/p161bin"):
        shutil.copy("/tmp/p161bin", os.path.join(root, "p161"))
    if os.path.exists("/tmp/p163bin"):
        shutil.copy("/tmp/p163bin", os.path.join(root, "p163"))
    if os.path.exists("/tmp/p164bin"):
        shutil.copy("/tmp/p164bin", os.path.join(root, "p164"))
    if os.path.exists("/tmp/p165bin"):
        shutil.copy("/tmp/p165bin", os.path.join(root, "p165"))
    if os.path.exists("/tmp/p166bin"):
        shutil.copy("/tmp/p166bin", os.path.join(root, "p166"))
    if os.path.exists("/tmp/p167bin"):
        shutil.copy("/tmp/p167bin", os.path.join(root, "p167"))
    if os.path.exists("/tmp/p168bin"):
        shutil.copy("/tmp/p168bin", os.path.join(root, "p168"))
    if os.path.exists("/tmp/p169bin"):
        shutil.copy("/tmp/p169bin", os.path.join(root, "p169"))
    if os.path.exists("/tmp/p170bin"):
        shutil.copy("/tmp/p170bin", os.path.join(root, "p170"))
    if os.path.exists("/tmp/p171bin"):
        shutil.copy("/tmp/p171bin", os.path.join(root, "p171"))
    if os.path.exists("/tmp/p172bin"):
        shutil.copy("/tmp/p172bin", os.path.join(root, "p172"))
    if os.path.exists("/tmp/p173bin"):
        shutil.copy("/tmp/p173bin", os.path.join(root, "p173"))
    if os.path.exists("/tmp/p174bin"):
        shutil.copy("/tmp/p174bin", os.path.join(root, "p174"))
    if os.path.exists("/tmp/p175bin"):
        shutil.copy("/tmp/p175bin", os.path.join(root, "p175"))
    if os.path.exists("/tmp/p222bin"):
        shutil.copy("/tmp/p222bin", os.path.join(root, "p222"))
    if os.path.exists("/tmp/p224bin"):
        shutil.copy("/tmp/p224bin", os.path.join(root, "p224"))
    if os.path.exists("/tmp/p225bin"):
        shutil.copy("/tmp/p225bin", os.path.join(root, "p225"))
    if os.path.exists("/tmp/p227bin"):
        shutil.copy("/tmp/p227bin", os.path.join(root, "p227"))
    if os.path.exists("/tmp/p228bin"):
        shutil.copy("/tmp/p228bin", os.path.join(root, "p228"))
    if os.path.exists("/tmp/p228bbin"):
        shutil.copy("/tmp/p228bbin", os.path.join(root, "p228b"))
    if os.path.exists("/tmp/p229bin"):
        shutil.copy("/tmp/p229bin", os.path.join(root, "p229"))
    if os.path.exists("/tmp/p230bin"):  # o230: native-face getrandom smoke (SDK binary, runs as /p230)
        shutil.copy("/tmp/p230bin", os.path.join(root, "p230"))
    if os.path.exists("/tmp/p231bin"):  # o231: fMP4 parser guest smoke (streaming G1)
        shutil.copy("/tmp/p231bin", os.path.join(root, "p231"))
    if os.path.exists("/tmp/p232bin"):  # o152 fix28 s59.3: directed W1 acceptance probe (arm-RF fork/clone)
        shutil.copy("/tmp/p232bin", os.path.join(root, "p232"))
    if os.path.exists("/tmp/fmp4s1.m4s"):  # o231: parser sample input for /p231
        shutil.copy("/tmp/fmp4s1.m4s", os.path.join(root, "s1.m4s"))
    if os.path.exists("/tmp/p175svcbin"):
        shutil.copy("/tmp/p175svcbin", os.path.join(root, "p175svc"))
        os.makedirs(os.path.join(root, "etc"), exist_ok=True)
        with open(os.path.join(root, "etc", "services.txt"), "w") as sf:
            sf.write("# o147 svc acceptance services\n")
            sf.write("sleeper ; /p175svc sleep ; never\n")
            sf.write("flaky ; /p175svc flaky ; on-failure\n")
    if os.path.exists("/tmp/p174ibin"):
        os.makedirs(os.path.join(root, "ctr", "etc"), exist_ok=True)
        os.makedirs(os.path.join(root, "ctr", ".old"), exist_ok=True)
        shutil.copy("/tmp/p174ibin", os.path.join(root, "ctr", "init"))
        with open(os.path.join(root, "ctr", "etc", "ctr-id"), "w") as cf:
            cf.write("alexos-container-1")
    if os.path.exists("/tmp/p160bin"):
        shutil.copy("/tmp/p160bin", os.path.join(root, "p160"))
    if os.path.exists("/tmp/p159bin"):
        shutil.copy("/tmp/p159bin", os.path.join(root, "p159"))
    if os.path.exists("/tmp/p158bin"):
        shutil.copy("/tmp/p158bin", os.path.join(root, "p158"))
    if os.path.exists("/tmp/dnssrvbin"):  # o208: in-guest DNS server
        shutil.copy("/tmp/dnssrvbin", os.path.join(root, "dnssrv"))
        os.chmod(os.path.join(root, "dnssrv"), 0o755)
        os.chmod(os.path.join(root, "p144"), 0o755)
    if os.path.exists("/tmp/uxprobebin"):  # p6b1 hunt diagnostic
        shutil.copy("/tmp/uxprobebin", os.path.join(root, "uxprobe"))
        os.chmod(os.path.join(root, "uxprobe"), 0o755)
    if os.path.exists("/tmp/uxstressbin"):  # ux-family lock hardening stress
        shutil.copy("/tmp/uxstressbin", os.path.join(root, "uxstress"))
        os.chmod(os.path.join(root, "uxstress"), 0o755)
    if os.path.exists("/tmp/wtestbin"):   # P6b step 1
        shutil.copy("/tmp/wtestbin", os.path.join(root, "wtest"))
        os.chmod(os.path.join(root, "wtest"), 0o755)
    if os.path.exists("/tmp/wtest2bin"):  # P6b step 2
        shutil.copy("/tmp/wtest2bin", os.path.join(root, "wtest2"))
        os.chmod(os.path.join(root, "wtest2"), 0o755)
    if os.path.exists("/tmp/wtest3bin"):  # P6b step 3
        shutil.copy("/tmp/wtest3bin", os.path.join(root, "wtest3"))
        os.chmod(os.path.join(root, "wtest3"), 0o755)
    if os.path.exists("/tmp/wtest4bin"):  # P6b step 4
        shutil.copy("/tmp/wtest4bin", os.path.join(root, "wtest4"))
        os.chmod(os.path.join(root, "wtest4"), 0o755)
    if os.path.exists("/tmp/wtest5bin"):  # P6b step 5
        shutil.copy("/tmp/wtest5bin", os.path.join(root, "wtest5"))
        os.chmod(os.path.join(root, "wtest5"), 0o755)
    if os.path.exists("/tmp/wlcompbin"):  # P6b step 6: standalone compositor
        shutil.copy("/tmp/wlcompbin", os.path.join(root, "wlcomp"))
        os.chmod(os.path.join(root, "wlcomp"), 0o755)
    if os.path.exists("/tmp/wlrunbin"):  # P6b step 6: launcher
        shutil.copy("/tmp/wlrunbin", os.path.join(root, "wlrun"))
        os.chmod(os.path.join(root, "wlrun"), 0o755)
    if os.path.exists("/tmp/wltestbin"):  # P6b step 6a: real libwayland client
        shutil.copy("/tmp/wltestbin", os.path.join(root, "wltest"))
        os.chmod(os.path.join(root, "wltest"), 0o755)
    if os.path.exists("/tmp/pixprobebin"):  # P6b step 6b diag
        shutil.copy("/tmp/pixprobebin", os.path.join(root, "pixprobe"))
        os.chmod(os.path.join(root, "pixprobe"), 0o755)
    if os.path.exists("/tmp/gtkhellobin"):  # P6b step 6b: GTK3 hello
        shutil.copy("/tmp/gtkhellobin", os.path.join(root, "gtkhello"))
        os.chmod(os.path.join(root, "gtkhello"), 0o755)
    if os.path.exists("/tmp/wlkeymap"):  # o114: real xkb keymap for wlcomp (Qt needs xkb_v1)
        shutil.copy("/tmp/wlkeymap", os.path.join(root, "wlkeymap"))
    if os.path.exists("/tmp/qthellobin"):  # P6b step 6c: Qt6 hello
        shutil.copy("/tmp/qthellobin", os.path.join(root, "qthello"))
        os.chmod(os.path.join(root, "qthello"), 0o755)
    # o114: Qt6 wayland plugin set (platform + xdg-shell integration
    # + CSD decoration) at Qt's compiled-in plugin path.
    _qt6 = "/usr/lib/x86_64-linux-gnu/qt6/plugins"
    for _sub, _names in (("platforms", ("libqwayland-generic.so",)),
                         ("wayland-shell-integration", ("libxdg-shell.so",)),
                         ("wayland-decoration-client", ("libbradient.so",))):
        _d = os.path.join(root, _qt6.lstrip("/"), _sub)
        os.makedirs(_d, exist_ok=True)
        for _n in _names:
            _src = os.path.join(_qt6, _sub, _n)
            if os.path.exists(_src):
                shutil.copy(_src, os.path.join(_d, _n))
    # o113 (P6b step 6b): GTK runtime data - fontconfig, one font
    # family, glib schemas, gdk-pixbuf loaders.
    import glob as _glob
    _fc = os.path.join(root, "etc/fonts"); os.makedirs(_fc, exist_ok=True)
    shutil.copy("/etc/fonts/fonts.conf", os.path.join(_fc, "fonts.conf"))
    _fcd = os.path.join(_fc, "conf.d"); os.makedirs(_fcd, exist_ok=True)
    for _f in _glob.glob("/etc/fonts/conf.d/*.conf"):
        shutil.copy(_f, os.path.join(_fcd, os.path.basename(_f)))
    _fd = os.path.join(root, "usr/share/fonts/truetype/dejavu")
    os.makedirs(_fd, exist_ok=True)
    for _f in _glob.glob("/usr/share/fonts/truetype/dejavu/*.ttf"):
        shutil.copy(_f, os.path.join(_fd, os.path.basename(_f)))
    _sch = os.path.join(root, "usr/share/glib-2.0/schemas")
    os.makedirs(_sch, exist_ok=True)
    shutil.copy("/usr/share/glib-2.0/schemas/gschemas.compiled",
                os.path.join(_sch, "gschemas.compiled"))
    _pb = os.path.join(root, "usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0")
    os.makedirs(os.path.join(_pb, "loaders"), exist_ok=True)
    for _f in _glob.glob("/usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders/*.so"):
        shutil.copy(_f, os.path.join(_pb, "loaders", os.path.basename(_f)))
    shutil.copy("/usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders.cache",
                os.path.join(_pb, "loaders.cache"))
    # o113b: xkb keymap data - gdk builds the default keymap from
    # RMLVO rules when the compositor sends format-0 (no keymap);
    # without these files xkbcommon fails and GTK derefs NULL.
    _xkb = os.path.join(root, "usr/share/X11/xkb")
    if os.path.isdir("/usr/share/X11/xkb"):
        shutil.copytree("/usr/share/X11/xkb", _xkb, symlinks=False)
    # o113c: shared-mime-info db - Ubuntu gdk-pixbuf is built with
    # GDK_PIXBUF_USE_GIO_MIME: format detection goes through
    # g_content_type_guess (xdgmime), NOT the loaders.cache magic
    # patterns. Without /usr/share/mime every sniff fails with
    # "Unrecognized image file format" while formats list fine.
    if os.path.isdir("/usr/share/mime"):
        shutil.copytree("/usr/share/mime", os.path.join(root, "usr/share/mime"), symlinks=False)
    if os.path.exists("/tmp/p124bin"):
        shutil.copy("/tmp/p124bin", os.path.join(root, "p124"))
        os.chmod(os.path.join(root, "p124"), 0o755)
    if os.path.exists("/tmp/p123bin"):
        shutil.copy("/tmp/p123bin", os.path.join(root, "p123"))
        os.chmod(os.path.join(root, "p123"), 0o755)
    if os.path.exists("/tmp/p121bin"):
        shutil.copy("/tmp/p121bin", os.path.join(root, "p121"))
        os.chmod(os.path.join(root, "p121"), 0o755)
    if os.path.exists("/tmp/p116bin"):
        shutil.copy("/tmp/p116bin", os.path.join(root, "p116"))
        os.chmod(os.path.join(root, "p116"), 0o755)
    # o103: LTP subset staging (host-built static binaries), when present
    ltp_stage = os.path.expanduser("~/workspace/.scratch-o61/ltp-stage")
    if os.path.isdir(ltp_stage):
        dst = os.path.join(root, "ltp")
        os.makedirs(dst, exist_ok=True)
        for fn in sorted(os.listdir(ltp_stage)):
            shutil.copy(os.path.join(ltp_stage, fn), os.path.join(dst, fn))
            os.chmod(os.path.join(dst, fn), 0o755)
    # o91: Rust 1.75.0 std rlib subset - exactly the files a host
    # strace shows rustc opening to build a println hello (19 rlibs,
    # 137MiB of the 174MiB full set), plus the libstd dylib from the
    # same dir. Matched by stem so hash suffixes may drift.
    _rust_stems = {"libaddr2line", "libadler", "liballoc", "libcfg_if",
                   "libcompiler_builtins", "libcore", "libgimli",
                   "libhashbrown", "liblibc", "libmemchr",
                   "libminiz_oxide", "libobject", "libpanic_unwind",
                   "librustc_demangle", "librustc_std_workspace_alloc",
                   "librustc_std_workspace_core", "libstd",
                   "libstd_detect", "libunwind"}
    _rust_src = "/usr/lib/rustlib/x86_64-unknown-linux-gnu/lib"
    for _rf in sorted(os.listdir(_rust_src)):
        if _rf.rsplit("-", 1)[0] in _rust_stems and (
                _rf.endswith(".rlib") or _rf.startswith("libstd-")):
            put(f"usr/lib/rustlib/x86_64-unknown-linux-gnu/lib/{_rf}",
                os.path.join(_rust_src, _rf))
    # o91: guest rustc derives its sysroot from the canonicalized
    # librustc_driver path: /lib/x86_64-linux-gnu/... -> sysroot "/"
    # (on the host /lib is a symlink to usr/lib, so it lands on /usr).
    # Mirror the rustlib tree under /lib so the "/" sysroot resolves.
    _lr = os.path.join(root, "lib", "rustlib")
    if not os.path.islink(_lr):
        os.symlink("../usr/lib/rustlib", _lr)
    # rustc's default linker is "cc"; the guest ships gcc only.
    _cc = os.path.join(root, "usr", "bin", "cc")
    if not os.path.exists(_cc):
        os.symlink("gcc", _cc)
    # o91: bare linker names for the glibc stub libraries (see libs).
    _libdir = os.path.join(root, "lib", "x86_64-linux-gnu")
    for _name, _target in (("libpthread.so", "libpthread.so.0"),
                           ("libdl.so", "libdl.so.2"),
                           ("librt.so", "librt.so.1"),
                           ("libutil.so", "libutil.so.1")):
        _p = os.path.join(_libdir, _name)
        if not os.path.islink(_p) and not os.path.exists(_p):
            os.symlink(_target, _p)
    # Fail loudly if any shipped binary needs a library we did not ship.
    provided = set(libs) | {"ld-linux-x86-64.so.2"}
    for tool in tools:
        out = subprocess.run(["readelf", "-d", f"/usr/bin/{tool}"],
                             capture_output=True, text=True).stdout
        for line in out.splitlines():
            if "NEEDED" in line:
                need = line.split("[")[1].rstrip("]")
                assert need in provided, f"{tool} needs unshipped {need}"
    put("system/bin/ghello", os.path.join(HERE, "ghello"))
    # ghello (built for the o71 Android-disk probes) hardcodes the
    # interpreter /system/lib64/ldx.so; mirror that legacy location.
    put("system/lib64/ldx.so", f"{host_lib}/ld-linux-x86-64.so.2")
    put("system/lib64/libc.so.6", f"{host_lib}/libc.so.6")
    put("linkerconfig/ld.config.txt", os.path.join(HERE, "ld.config.txt"))
    with open(os.path.join(root, "hello.txt"), "w") as fh:
        fh.write("EXT2-HELLO-42\n")
    # O166/P10: TLS root store /CA.BND — generated by tools/cabnd.py,
    # the single source shared with the installer's embedded copy
    # (tools/make_uefi_disk.py embeds the same bytes, release-signed).
    import cabnd as _cabnd
    bundle, n_pub, n_test, test_ders = _cabnd.build_bundle()
    with open(os.path.join(root, "CA.BND"), "wb") as fh:
        fh.write(bundle)
    print(f"CA.BND: {n_pub} public roots + {n_test} test roots {test_ders} = {len(bundle)} bytes")
    # O177: CJK vector face -- Noto Sans CJK SC subset, generated by
    # tools/gen_noto_cjk_subset.py; the installer seeds the same
    # bytes as /FONT/NotoSansCJKsc-subset.ttf (install.c font_seed).
    import shutil as _shutil
    _cjk_src = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
    if os.path.exists(_cjk_src):
        os.makedirs(os.path.join(root, "FONT"), exist_ok=True)
        _shutil.copyfile(_cjk_src, os.path.join(root, "FONT", "NotoSansCJKsc-subset.ttf"))
        print(f"CJK vector face: {os.path.getsize(_cjk_src)} bytes -> /FONT/NotoSansCJKsc-subset.ttf")
    else:
        print("WARNING: tools/NotoSansCJKsc-subset.ttf missing -- guest falls back to bitmap CJK")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--size-mb", type=int, default=1024)   # o90: 512MiB for the ~193MiB rootdir + go build headroom. o91: the Rust closure (~340MiB) pushed the rootdir past 530MiB - mke2fs -d failed on every default-size build; 1024MiB default (same lesson as o88/o89/o90: bump the volume, never trim real deps)
    a = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="ext2root-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
    rootdir = os.path.join(tmp, "rootdir")
    os.makedirs(rootdir)
    build_rootdir(rootdir)
    # H4: LX gate disks carry /sbxrend (opt-in via LONGOS_WITH_SBXREND=1;
    # unset keeps the loopback gate). The browser uses the LX renderer
    # when /sbxrend exists, else the in-kernel renderer thread.
    # s234: opt-in user-supplied firmware blobs -> /firmware/
    # (LONGOS_FIRMWARE_DIR=<dir>; unset ships nothing, blob
    # never enters the Alex image itself).
    _fwdir = os.environ.get("LONGOS_FIRMWARE_DIR")
    if _fwdir and os.path.isdir(_fwdir):
        _dst = os.path.join(rootdir, "firmware")
        os.makedirs(_dst, exist_ok=True)
        for _f in sorted(os.listdir(_fwdir)):
            shutil.copy2(os.path.join(_fwdir, _f), os.path.join(_dst, _f))
            print(f"firmware: copied {_f} -> /firmware/{_f}", flush=True)
    if os.environ.get("LONGOS_WITH_SBXREND") == "1":
        _sbx = "/tmp/sbxrend"
        if os.path.exists(_sbx):
            shutil.copy2(_sbx, os.path.join(rootdir, "sbxrend"))
            os.chmod(os.path.join(rootdir, "sbxrend"), 0o770)
            print("sbxrend: copied /tmp/sbxrend -> /sbxrend (LX gate)", flush=True)
        else:
            print("WARNING: LONGOS_WITH_SBXREND=1 but /tmp/sbxrend missing -- loopback fallback", flush=True)
    # o120perm: the staging tree inherits this host's umask (0007) and
    # the workspace's setgid-nogroup ancestor directories, so mke2fs -d
    # used to stamp every guest directory 02770 root:nogroup and every
    # file group nogroup. Invisible while the LX layer did no general
    # permission enforcement; with real class checks it locks any
    # process whose egid is not 65534 out of the whole tree (access02's
    # execute-as-nobody could not even load /bin/sh's libtinfo).
    # Normalize to a stock rootfs: directories 0755 root:root (except
    # /tmp, deliberately 01777 in build_rootdir), ownership root:root
    # throughout; file modes are meaningful and kept. The sbxrend
    # binary (root, mode 0770 by design) is exempted.
    _sbx_path = os.path.join(rootdir, "sbxrend")
    for _dp, _dn, _fn in os.walk(rootdir):
        if os.path.relpath(_dp, rootdir) != "tmp":
            os.chmod(_dp, 0o755)
        os.chown(_dp, 0, 0)
        for _d in _dn:
            _p = os.path.join(_dp, _d)
            if os.path.islink(_p):
                os.lchown(_p, 0, 0)
        for _f in _fn:
            _p = os.path.join(_dp, _f)
            if _p == _sbx_path:
                continue
            os.lchown(_p, 0, 0)
    part = os.path.join(tmp, "part.img")
    with open(part, "wb") as fh:
        fh.truncate(a.size_mb * 1024 * 1024)
    subprocess.check_call(["mke2fs", "-q", "-F", "-t", "ext2", "-b", "4096",
                           "-O", "^dir_index", "-d", rootdir, part])
    part_secs = os.path.getsize(part) // S
    part_start = 2048
    total = part_start + part_secs + 33

    entries = bytearray(128 * 128)
    e = bytearray(128)
    e[0:16] = uuid.UUID('0fc63daf-8483-4772-8e79-3d69d8477de4').bytes_le
    e[16:32] = uuid.UUID('41100000-0000-4000-8000-000000000422').bytes_le
    struct.pack_into('<QQQ', e, 32, part_start, part_start + part_secs - 1, 0)
    nm = 'Alex OS ext2'.encode('utf-16le')
    e[56:56 + len(nm)] = nm
    entries[:128] = e
    ec = crc(entries)

    def gpt_header(current, backup, entries_lba):
        h = bytearray(S)
        h[:8] = b'EFI PART'
        p32(h, 8, 0x10000); p32(h, 12, 92)
        p64(h, 24, current); p64(h, 32, backup); p64(h, 40, 34); p64(h, 48, total - 34)
        h[56:72] = uuid.UUID('41100000-0000-4000-8000-000000000421').bytes_le
        p64(h, 72, entries_lba); p32(h, 80, 128); p32(h, 84, 128); p32(h, 88, ec)
        p32(h, 16, crc(h[:92]))
        return h

    mbr = bytearray(S)
    mbr[0x1BE] = 0
    mbr[0x1C2] = 0xEE
    struct.pack_into('<I', mbr, 0x1C6, 1)
    struct.pack_into('<I', mbr, 0x1CA, min(total - 1, 0xFFFFFFFF))
    mbr[510:512] = b'\x55\xaa'

    with open(a.out, "wb") as f:
        f.truncate(total * S)
        def wr(lba, payload):
            f.seek(lba * S)
            f.write(payload)
        wr(0, mbr)
        wr(1, gpt_header(1, total - 1, 2))
        wr(2, entries)
        wr(total - 33, entries)
        wr(total - 1, gpt_header(total - 1, 1, total - 33))
        with open(part, "rb") as pf:
            f.seek(part_start * S)
            shutil.copyfileobj(pf, f, 1024 * 1024)
    print(f"ext2 disk: {a.out} ({total * S} bytes, part {part_secs} sectors)")


if __name__ == "__main__":
    main()
