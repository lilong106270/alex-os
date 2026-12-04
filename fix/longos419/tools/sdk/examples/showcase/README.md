# showcase — the complete developer walkthrough (N10)

One real application, taken through the whole platform story:
**write → build → package → publish → install → register → run →
remove**, using only the SDK. `showcase` is a dynamic GUI program
that exercises, in order, each with a serial self-check marker:

| step in `main()` | capability | marker |
|---|---|---|
| API query | feature bitmap (API 1.0) | `SHOWCASE start ... bits=0x1f` |
| `dlopen("LIBPLUG.SO")` | runtime plugin: fn + data + string symbols, `dlclose` | `plug_fn(5)=22`, `plug_data=4242`, `plug_name=libplug-1.0` |
| worker thread | `ax_thread_create` + futex wait + `ax_thread_join` exit code | `worker-result=2001000`, `worker-code=7` |
| files | bundled `NOTE.TXT` read; `DATA.TXT` write + read-back compare | `note=showcase-note-1.0`, `file-rw-ok=1` |
| GUI | window, rect, canvas gradient, `gui_text`, `gui_text2` (UTF-8) | `SHOWCASE gui drawn` |
| events | extended events (case 84): expose, mouse click, close-request | `ev expose`, `ev mouse`, `ev close` |

Exit code 0 and `SHOWCASE DONE fails=0` mean every self-check passed.

## Files

| file | role |
|---|---|
| `showcase.c` | the application (dynamic executable) |
| `libplug.c` | the runtime plugin (shared library, never linked in) |
| `MANIFEST.TXT` | registry manifest (name/title/entry/icon/version/category/caps) |
| `NOTE.TXT` | a bundled resource the app reads at run time |
| `README.md` | this walkthrough (not part of the package payload) |

## Build and package (host)

Run from this directory (`tools/sdk/examples/showcase/`). The app
directory that gets packaged holds only the payload — the four files
`SHOWCASE.ELF`, `LIBPLUG.SO`, `MANIFEST.TXT`, `NOTE.TXT` — so stage
it separately from the sources:

```sh
SDK=../..
mkdir -p /tmp/n10-apps/showcase
cp MANIFEST.TXT NOTE.TXT /tmp/n10-apps/showcase/
$SDK/alexos-cc --shared  -o /tmp/n10-apps/showcase/LIBPLUG.SO   libplug.c
$SDK/alexos-cc --dynamic -o /tmp/n10-apps/showcase/SHOWCASE.ELF showcase.c
$SDK/alexos-pack /tmp/n10-apps/showcase --repo /tmp/n10-repo
# -> /tmp/n10-repo/showcase.apkg (4 files) + INDEX.TXT entry
```

Serve the repo over plain HTTP:

```sh
cd /tmp/n10-repo && python3 -m http.server 8893 --bind 0.0.0.0
```

(QEMU slirp guests reach the host at `10.0.2.2`.)

## Install and run (guest)

On a fresh test volume, materialize the system binaries once —
`/LDALEXOS.ELF` (the dynamic linker every dynamic executable needs)
among them:

```text
mkbin
```

Then:

```text
pkg update http://10.0.2.2:8893     # [PKG] update ok count=1
pkg install showcase                # [PKG] installed showcase files=4
apps                                # showcase listed (self-registered)
run /APPS/showcase/SHOWCASE.ELF     # full marker sequence, DONE fails=0
```

Or launch it from the desktop: double-click the **Showcase** icon,
click into the window (mouse event), and close it from the shell
with `gui close showcase` — the app receives the close-request
event, prints `SHOWCASE ev close` and exits cleanly.

Remove it again:

```text
pkg remove showcase                 # [PKG] removed showcase files=4 extra=1
apps                                # showcase is gone (self-deregistered)
```

## Notes a developer should know

- **Install-dir location.** The app finds its own files via the
  directory part of `argv[0]`, falling back to `/APPS/SHOWCASE`.
  There is no `/proc/self/exe` for native processes in v1; argv[0]
  is the reliable handle (it is the typed path under `run`, the
  registry entry path from the desktop).
- **Plugin lookup.** `dlopen("LIBPLUG.SO")` resolves through
  ld-alexos' search order — the executable's own directory first —
  so a plugin shipped inside the app package just works.
- **Runtime files are swept on remove.** `DATA.TXT` is created by
  the app at run time; it is not in the package file list, but
  since the N9 supplement `pkg remove` also deletes runtime files
  in the app's own directory (top level only) and reports them as
  `extra=<n>` — uninstall means fully uninstalled; backing up app
  data is the app's own job. (This note supersedes the N10-era
  wording; see DEVELOPING.md §11.)
- **Threads.** The worker never allocates (malloc is not
  thread-safe in v1) and never returns — it ends with
  `ax_thread_exit(code)`, and the main thread collects the code
  with `ax_thread_join` after a futex wait on the result flag.

The acceptance harness that runs this exact sequence is
`dev-platform-v1/qemu_n10_showcase_test.py` (29 checks, both launch
paths, halt-signature scan).
