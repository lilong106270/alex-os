# Alex OS SDK — native API 1.0 (developer platform v1, N7)

Everything a third-party developer needs to write a native Alex OS
application in C, with no knowledge of the kernel tree:

| piece | what it is |
|---|---|
| `alexos-cc` | one-command build driver (static / dynamic / shared) |
| `alexos-pack` | package an app directory into a `.apkg` for `pkg install` (N9) |
| `include/alexos.h` | the frozen API 1.0 as C declarations |
| `lib/crt0.c` | entry runtime: registers → `main(argc, argv, envp)` → exit |
| `lib/alexos.c` | syscall wrappers + dlopen family + stdio-lite |
| `lib/string.c` | freestanding string/memory functions |
| `lib/malloc.c` | malloc/calloc/realloc/free over the native mmap |
| `ld-alexos/` | the user-space dynamic linker (N6; shipped in the OS as `/LDALEXOS.ELF`) |
| `examples/` | `hello-sdk` (static), `hello-sdk-dyn` (dynamic + dlopen), `showcase` (complete GUI app: threads, plugin, files, events — full build→package→install→run walkthrough, N10) |
| `lx/` | the LX SDK (L1): `alexos-lx-cc` frozen musl-static recipe, `include/alexos-seat.h` (frozen Seat API), `examples/lxseat` — for `loader=lx` Linux-personality apps; see DEVELOPING.md §16 and API.md §9 |

The ABI itself is specified in `API.md` in this directory (the frozen
API 1.0 reference, finalized at N11; original in
`dev-platform-v1/alexos-api-1.0.md`): `int 0x80`, number in `rax`,
arguments in `rcx`/`rdx`/`rsi` — the wrappers in libalexos hide that
order behind ordinary C signatures. Failures return `-1` (no errno);
timeouts are in **ticks** (1 tick = 10 ms) unless a name says `_ms`.
For the full walkthrough — first app, packaging, signing, publishing,
registry, limits and troubleshooting — see `DEVELOPING.md`.

## Building

```sh
# static executable (ET_EXEC at the user base) — the default
alexos-cc -o HELLO.ELF hello.c

# dynamic executable (ET_DYN PIE, PT_INTERP=/LDALEXOS.ELF)
alexos-cc --dynamic -o APP.ELF app.c LIBFOO.SO
alexos-cc --dynamic -o APP.ELF app.c -L/path/to/libs -lFOO

# shared library (SONAME defaults to the output basename)
alexos-cc --shared -o LIBFOO.SO foo.c
alexos-cc --shared --soname LIBFOO.SO -o libfoo.so foo.c
```

`alexos-cc` compiles `crt0.o`/`libalexos.a` from `lib/` on first use
(cached in `.build/<mode>/`) and links them in; `--no-stdlib` skips
both for hand-rolled binaries. After linking it parses the product and
**verifies the form** (ET_EXEC without PT_INTERP / ET_DYN with the
right PT_INTERP / shared object with DT_SONAME) — a wrong-form binary
is a loud error, never a silent surprise. Unknown options, conflicting
modes and missing arguments likewise fail loudly with usage text.

Recipe (frozen in N6's design paper D5, API doc §3.8):
`clang --target=x86_64-unknown-none-elf -ffreestanding
-fno-stack-protector -fno-builtin -mno-sse -mno-sse2 -mno-mmx -Os`,
`-mcmodel=small` with `-fPIE` (executables) or `-fPIC` (libraries);
link with `--hash-style=sysv -z max-page-size=4096`; dynamic
executables add `--dynamic-linker /LDALEXOS.ELF --export-dynamic`.
Guest library files use uppercase 8.3 names (`LIBFOO.SO`) — that is
what belongs in `DT_NEEDED`/SONAME; pass `.so` files to the linker by
path, or keep a lowercase `lib<name>.so` name on the (case-sensitive)
build host when using `-l`.

## The crt0 contract

Your program provides only `int main(int argc, char **argv, char **envp)`.
crt0 receives the kernel/ld register frame (`rdi`=argc, `rsi`=argv,
`rdx`=envp, `r8`=dl service table or 0), saves `r8`, calls `main`, and
exits with its return value (syscall 0). The same crt0 serves static
and dynamic binaries; `ax_dl_table()` returns the saved table (NULL in
static binaries), and the `dlopen`/`dlsym`/`dlclose`/`dlerror`
wrappers forward to it — in a static binary `dlopen` returns NULL and
`dlerror()` reports `"dlopen: static binary (no dynamic linker)"`.

## libalexos coverage

All landed API 1.0 calls have wrappers (header sections mirror the API
doc): version query, process/spawn/wait/kill, files, GUI windows +
canvas + `gui_text2` + extended events, one-shot HTTP, mmap/munmap/
mprotect, sockets + DNS + poll, threads + futex + `set_tls` +
`clock_ms`, and the dlopen family. Convenience extras: `ax_printf` /
`ax_snprintf` (stdio-lite: `%d %i %u %x %X %p %s %c %%`, `0`/`-` flags,
field width, `l` modifier), the string/memory set, and a malloc over
mmap arenas (address-ordered coalescing free list; blocks > 128 KiB
get a dedicated mapping that `free` unmaps).

Not covered / v1 limits (all inherited from the frozen API, see the
API doc for the full list):

- No stdio FILE*, no errno, no signals, no `fork`/`execve` — process
  creation is `ax_spawn`/`ax_spawn2`/`ax_spawn3`.
- Thread entry functions must not return (end with `ax_thread_exit`);
  `ax_thread_join` has no timeout; kernel stacks have no guard page.
- malloc is not thread-safe in v1 (guard with a futex mutex if several
  threads allocate); malloc arenas are never returned to the kernel.
- Dynamic objects: eager binding only, no TLS in `.so`s, `dlclose`
  never unmaps, no `RTLD_NEXT`, ~8–12 shared objects per process.
- `dlopen` from inside a shared library resolves through the host
  executable's saved table only if the executable uses this SDK's crt0
  (the table pointer lives in the executable's crt0 data).

## Examples

```sh
cd examples/hello-sdk
../../alexos-cc -o SDKHELLO.ELF hello-sdk.c     # plain main(), wrappers,
                                                # malloc, file round-trip
cd ../hello-sdk-dyn
../../alexos-cc --shared  -o LIBSDKA.SO libsdka.c
../../alexos-cc --shared  -o LIBSDKB.SO libsdkb.c
../../alexos-cc --dynamic -o SDKDYN.ELF hello-sdk-dyn.c LIBSDKA.SO
```

Copy the products to the guest root (`/SDKHELLO.ELF`, `/SDKDYN.ELF`,
`/LIBSDKA.SO`, `/LIBSDKB.SO`, plus `/LDALEXOS.ELF` from the OS) and
`run` them from the shell. Both print `... DONE fails=0` when every
self-check passes. The SDK itself builds and runs from any directory —
it has no dependency on the kernel tree.

For the full story — a GUI application with a worker thread, a
dlopen plugin, file I/O and extended events, packaged with
`alexos-pack` and installed through `pkg` — see
`examples/showcase/README.md`.

## Packaging (alexos-pack, N9)

An installable app is a directory holding the entry ELF, any `.so`s,
resources, and a `MANIFEST.TXT` (see the API doc's registry section
for the manifest keys). Package it on the host:

```sh
alexos-pack path/to/myapp --repo path/to/repo
# -> repo/myapp.apkg + repo/INDEX.TXT (created/updated)
alexos-pack path/to/myapp -o myapp.apkg \
    --payload ./EXTRA.ELF=/EXTRA.ELF   # out-of-dir payload (store-style entry)
```

Files map to `/APPS/<name>/<relpath>` in the guest. The packer
validates with the guest's own rules before writing anything: the
manifest must parse, `name` must match the directory (case-insensitive)
and the pkg lowercase name rules, `entry` must be present and covered
by the package, `loader` must be native (lx is reserved and rejected
loudly), at most 128 files and 16 MiB total (the pkg limits), guest
paths at most 159 chars with no whitespace, and no duplicate paths.
Serve the repo directory over plain HTTP; in the guest:

```sh
pkg update http://<host>:<port>
pkg install myapp        # files land, the app self-registers
apps                     # myapp is listed; launch it from the desktop
pkg remove myapp         # files removed, the app deregisters
```

Signing (N9 supplement): `alexos-pack myapp --repo repo --sign
publisher_ed25519.pem` signs the finished package with the publisher
Ed25519 key and appends the signature to the INDEX line. Both guest
install channels verify it under one policy (the store's publisher
key; `sigpol=1` in the desktop settings refuses unsigned packages
on both channels). The same `.apkg` can also be listed in the app
store catalog — a catalog URL ending in `.apkg` is installed by the
pkg installer and registered from the package's own manifest.
`pkg remove` also sweeps any files the app created inside its own
`/APPS/<name>/` directory at runtime.
