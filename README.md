# KTF-MC-Config

A MeshCore serial configuration tool for Windows 7+. Plain Win32 API (no
MFC), builds with GCC/MinGW-w64.

## Build

```sh
mingw32-make
```

(or `mingw32-make CXX=... WINDRES=...` if your MinGW-w64 isn't first on
`PATH` — see the notes at the bottom if that trips you up again.)

Produces `KTF-MC-Config.exe`, statically linked so it runs on a bare
Windows 7 machine with no MinGW DLLs needed alongside it.

Cross-compiling from Linux:
```sh
make CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres
```

## Getting the real icon

I couldn't fetch `https://cdn.jsdelivr.net/gh/selfhst/icons/svg/meshcore.svg`
from my sandbox (it's not on the allowed network list there), so `app.ico`
right now is a **placeholder**, not the actual MeshCore logo. To swap in
the real one from your machine (which has normal internet access):

1. Download the SVG:
   `https://cdn.jsdelivr.net/gh/selfhst/icons/svg/meshcore.svg`
2. Convert it to a multi-resolution `.ico`. Easiest options:
   - Any free web converter (e.g. cloudconvert.com, icoconvert.com) — upload
     the SVG, export as `.ico`, include at least 16/32/48/256px sizes.
   - If you have Inkscape or ImageMagick installed: 
     `magick convert meshcore.svg -define icon:auto-resize=16,32,48,256 app.ico`
3. Replace `app.ico` in this folder with the result (same filename).
4. `mingw32-make clean && mingw32-make` (the icon is baked into the .exe at
   build time, so it needs a rebuild to pick up the new file).

## What's in this build

- **Resizable window** — drag any edge/corner. The results panel grows to
  fill the space; the per-category command rows stay a fixed size and
  shift down together as the window grows taller.
- **Static info grid** under the COM port row, populated automatically on
  Connect from `get name`, `board`, `ver`, `get owner.info`, `get lat`,
  `get lon`, `get role`, `get repeat`, `get freq`, `get tx` — laid out as:

  ```
  Name          Board         Ver
  Owner         Lat           Lon
  Role          Repeat Flag   Freq          Tx Power
  ```

  These ten never also appear in the results panel below — everything
  else from the automatic "get everything" batch on Connect (plus
  `neighbors`) goes there instead.
- **One row per category** (Operational, Radio, System, Routing, ACL,
  Region, GPS, Sensors, Bridge, etc.) — each has its own combo box
  (showing the category name until you pick a command), a parameter
  field, and a Send button. Only one command can be in flight at a time;
  all rows disable while the startup batch or a manual send is running.
- **No on-screen log** — everything (sent commands, received lines, echo
  filtering, timeouts) is written instead to `KTF-MC-Config.log`, next to
  the .exe, one timestamped line per entry, appended forever across runs.
- **Colors**: window background `#95B5FF`; Connect button yellow
  `#FFFF00`, turns green `#00C613` once connected; each Send button
  yellow, turns red `#FF0000` while its command is in flight, back to
  yellow when done (or timed out).
- **Font**: Arial Bold 12pt throughout, applied programmatically after the
  dialog is created (the `.rc` template itself still uses a small design
  font internally, purely so the layout math stays predictable — this
  doesn't affect what you see, which is Arial Bold 12pt everywhere).
- **Menu bar**: File (Connect/Disconnect - grayed appropriately based on
  connection state - and Exit), Commands (every category as a submenu,
  listing all its commands), Help (opens `KTF-MC-Config-Help.html`, and an
  About box with version/build date). Picking a command from the Commands
  menu selects it in that category's dropdown and focuses it - it doesn't
  send it immediately, so parameterized commands still get a chance to
  have a value typed in before you click that row's Send button.
- **Help file**: `KTF-MC-Config-Help.html` needs to stay next to the .exe
  (Help → MeshCore / App Help opens it via the default browser). It covers
  using the app itself plus a full command reference table generated from
  `CommandTable.h`. If you ever edit `CommandTable.h`, regenerate both this
  file and the Commands menu in `app.rc` to match — they're not derived
  automatically at build time, they were generated once by a script when
  this was written.

## Layout caveat

I don't have a Windows environment to visually render this dialog, so the
exact pixel positions in `app.rc` are my best estimate, not something I've
actually seen on screen. If anything looks slightly cramped, overlapping,
or oddly spaced once you build it, it's almost certainly just coordinates
in `app.rc` that need a small nudge — the underlying logic (which control
shows what, resizing, colors, timing) isn't affected by that. Let me know
what looks off and I can adjust the numbers.

## Notes carried over from earlier

- MinGW-w64 specifically (not the old 32-bit-only mingw.org toolchain).
- If `g_++`/`windres` don't resolve correctly via plain `mingw32-make`,
  pass full paths explicitly:
  `mingw32-make CXX=C:\path\to\g++.exe WINDRES=C:\path\to\windres.exe`
- `SerialPort.h/.cpp` use plain synchronous `ReadFile`/`WriteFile` with
  short `COMMTIMEOUTS` (not overlapped I/O) — this is the version that's
  been confirmed working and responsive; don't be tempted to "improve" it
  back to overlapped I/O without a way to actually test it first.
- `CommandTable.h` is the full MeshCore CLI command set; edit it if the
  firmware's commands ever change.
