# RTSS Desktop OSD

A tiny, always-on-top, transparent, click-through window that mirrors the **RivaTuner
Statistics Server (RTSS) on-screen display** on the desktop. Use it on a second monitor while you
play, or keep an eye on temperatures and clocks without a game running.

![preview](docs/preview.png)

*Live MSI Afterburner OSD rendered by the tool (transparent background, RTSS colors).*

![preview on a white background](docs/preview-white.png)

*The same OSD over white, including the RAM usage percentage, with the default shadow effect. On light
backgrounds, the Outline effect (Appearance > Text effect) makes white text stand out more.*

- Native C++ / Win32 / Direct2D / DirectWrite, a single ~450 KB exe, no runtime needed
- ~7 MB private memory, about 0.02 % of one CPU core on average at the default 500 ms refresh
- Read-only access to RTSS shared memory: it never writes, so it cannot disturb RTSS or its clients

## Features

| Area | What it does |
|---|---|
| Content | Mirrors every RTSS OSD slot (MSI Afterburner, HWiNFO, Overlay Editor, ...) in RTSS order; individual slots can be hidden |
| RAM % | Adds memory usage in percent to Afterburner's `RAM … MB` line, which RTSS and Afterburner do not offer. It is styled and aligned like the line's MB value. The percentage is (total − available) / total physical memory, the same measure as Afterburner's MB figure and Task Manager. Toggle: *OSD slots > Add usage % to the RAM line* |
| Formatting | Colors `<C>`, color variables `<Cn=..>`, sizes / superscript `<S>`, aligned fields `<A>`, tabs (elastic columns per slot), `<P=x,y>` positioning, `<TIME=..>`, embedded graphs `<OBJ=..>` (line / filled / bar / background / autoscale) |
| Game stats | `<APP> <API> <ARCH> <EXE> <RES> <FR> <FT> <FRMIN> <FRAVG> <FRMAX> <FR10L> <FR01L> <FC> <BTIME> <GRMIN> <GRMAX>` and frame-time graphs are filled from the last active 3D app RTSS tracks, or from an app you pin. A dash is shown when there is none |
| Window | Per-pixel alpha, always on top, click-through when locked, hold **Ctrl** to drag, snaps to screen edges, anchors to the nearest corner so it grows away from the edge |
| Auto-hide | Hides while an RTSS-hooked 3D app is fullscreen (or simply in front) **on the same monitor**, because RTSS already draws the OSD there. A game on monitor 1 keeps the desktop OSD on monitor 2 |
| Tray | Show/hide, lock, auto-hide mode, game-stats source, OSD slots, appearance (font, scale, opacity, shadow/outline, background panel, colors), refresh interval, start with Windows |
| Hotkeys | `Ctrl+Alt+O` show/hide, `Ctrl+Alt+L` lock/unlock (configurable) |
| DPI | Per-monitor DPI aware (V2), re-renders when moved between monitors |

## Using it

Download `RTSSDesktopOSD.exe` from the [latest release](https://github.com/Septuagint0201/RTSSDesktopOSD/releases/latest)
(Windows 10/11, 64-bit), or build it yourself (see below). The exe is not code-signed, so Windows
SmartScreen may warn the first time: *More info > Run anyway*.

1. Run `RTSSDesktopOSD.exe` (RTSS and an OSD source such as MSI Afterburner must be running).
   The OSD appears at the top-right of the primary monitor.
2. To move it, **hold Ctrl and drag** it, or press `Ctrl+Alt+L` to unlock. An unlocked OSD shows an
   orange frame; drag it anywhere, then double-click it or press `Ctrl+Alt+L` again to lock it.
   It snaps to a screen edge within 12 px (at 100 % scaling) and lets go as soon as you drag past that.
   It always stays entirely on screen, above the taskbar, so it can't be dragged out of reach.
3. Right-click the tray icon (or an unlocked OSD) for all options. Left-click the tray icon to
   show or hide.
4. *Start with Windows* registers this copy of the exe (`HKCU\...\CurrentVersion\Run`). If you keep
   more than one copy, such as an installed one and a development build, the checkmark shows only
   in the registered copy. Another copy takes the entry over only when you tick it there, or when
   the registered exe has been moved or deleted.

Settings live in `RTSSDesktopOSD.ini` next to the exe (or `%APPDATA%\RTSSDesktopOSD\` if that
folder is read-only). *Advanced > Edit settings file* opens it.

## Building

Requirements: CMake 3.20+, Ninja, and MinGW-w64 g++ (e.g. w64devkit / MSYS2). The build files also
have MSVC settings, but **the MSVC build is untested**.

```powershell
.\build.ps1            # Release -> build\Release\RTSSDesktopOSD.exe
.\build.ps1 -Config Debug
.\build.ps1 -Toolchain C:\w64devkit\bin   # tools that are not on PATH
```

`build.ps1` takes the compiler, CMake and Ninja from `PATH`. If they are not on it, pass
`-Toolchain <folder>` or set the `RTSSOSD_TOOLCHAIN` environment variable to the folder that holds
them (w64devkit ships all three in its `bin` folder). To try MSVC, run it from a Developer PowerShell.
MinGW builds link the runtime statically.

## Design

```
 RTSS clients (Afterburner, HWiNFO, ...)          3D game hooked by RTSS
          | write OSD slot text                        | frame stats
          v                                            v
  +-----------------  RTSSSharedMemoryV2 (read-only map)  -----------------+
          |                                            |
   RtssReader::ReadSlots  (honours dwBusy)   RtssReader::LastForeground3DApp / FindAppByName
          |                                            |
          +--------------> ParseOsd (OsdDocument) <----+   macros, frame-time history
                                  |
                                  v
                  OsdRenderer: DirectWrite layout + Direct2D (software) -> 32-bit PARGB DIB
                                  |
                                  v
                  UpdateLayeredWindow (per-pixel alpha, topmost, WS_EX_TRANSPARENT)
```

| File | Role |
|---|---|
| `src/RtssShm.h` | Binary layout of the RTSS v2 shared memory (from the SDK's documented fields), with `static_assert`ed offsets |
| `src/RtssReader.*` | Opens the mapping read-only, validates signature/version/sizes, copies slot text, reads app stats and the frame-time ring buffer, reconnects when RTSS restarts |
| `src/OsdDocument.*` | Tag parser: turns RTSS text into lines of styled runs, aligned fields, tabs, graphs; expands macros; auto-detects UTF-8 vs ANSI (cp1252 by default, as Afterburner writes `°` as 0xB0) |
| `src/OsdRenderer.*` | Layout (baseline/superscript, field padding, elastic tab columns per slot) and drawing (shadow/outline, panel, graphs) into a reusable DIB |
| `src/App.*` | Overlay and hidden control windows, refresh timer, auto-hide, Ctrl-drag, tray, menu, hotkeys, autostart |
| `src/Settings.*` | UTF-16 INI settings and RTSS Global profile colors |

### Performance choices

- **Event-light loop.** One coalescable timer (default 500 ms, RTSS clients usually update once a
  second). Each tick copies a few KB of text and parses it. The frame is rendered **only when its
  hash changes**, so an unchanged OSD costs no drawing at all.
- **No GPU contention.** Direct2D's software rasterizer draws a few hundred glyphs in well under a
  millisecond and never touches the GPU the game is using. *Advanced > GPU rendering* switches to
  hardware.
- **Cached text layouts** keyed by (text, size). Labels and units never change, so steady state
  creates only the layouts for changed numbers. Unused ones are evicted.
- **Layered window + `UpdateLayeredWindow`**: DWM composes the bitmap, so nothing is redrawn when
  windows move underneath, and there is no swap chain or present loop.
- **Efficiency mode** (default on): below-normal priority plus Windows 11 EcoQoS.
- **Ctrl-drag** polls one key state every 100 ms (coalescable) while the OSD is locked. Turn off
  *Hold Ctrl to drag* to remove that timer and use `Ctrl+Alt+L` instead.
- **Dragging** is done by the OSD itself (mouse capture and `SetWindowPos`), not by Windows' move
  loop, which loads accessibility and text-input components into the process.
- The first time you click or drag the OSD, a Windows component reserves about 50 MB in the process.
  These are untouched zero pages: they count toward *Commit size*, not RAM. Task Manager's *Memory*
  column (private working set) stays at a few MB.
- When hidden, the loop slows to 2 s and renders nothing.

### How the game macros are resolved

RTSS expands `<FR>`, `<FT>` and similar macros inside the hooked game. On the desktop the tool
does it itself from the RTSS application table:

- Source app: the pinned exe (*Game stats source*), otherwise RTSS's *last foreground 3D app*,
  otherwise the 3D app that rendered most recently. The automatic choice skips apps that have not
  rendered for over a minute, so after you quit a game the fields show a dash instead of stats
  from some other app's window from hours ago. A pinned app is always shown.
- `<FR>` = `1000 × frames / (time1 − time0)` (RTSS's own formula), `<FT>` = last frame time.
  Both show a dash once the app stops presenting frames.
- `<FRMIN>/<FRAVG>/<FRMAX>/<FR10L>/<FR01L>` come from RTSS's statistics (stored in 0.1 FPS units).
- Frame-time / framerate graph objects are filled from the app's 1024-entry frame-time ring
  buffer.

## Settings reference (`RTSSDesktopOSD.ini`)

| Section | Key | Default | Meaning |
|---|---|---|---|
| Window | `AnchorX`, `AnchorY`, `AnchorRight`, `AnchorBottom` | top-right | Corner that stays fixed when the OSD resizes (set by dragging) |
| Window | `Visible`, `ClickThrough`, `CtrlDrag`, `SnapToEdges` | 1 | |
| Window | `AutoHide` | 1 | 0 never, 1 fullscreen 3D app on the same monitor, 2 any 3D app in front on the same monitor |
| Data | `RefreshMs` | 500 | 50 to 5000 |
| Data | `PinnedApp` | empty | Exe name for game stats; empty = auto |
| Data | `HiddenOwners` | empty | Slot owners to hide, separated by `\|` |
| Data | `Codepage` | 1252 | Code page of non-UTF-8 OSD text |
| Data | `RamPercent` | 1 | Add memory usage % to the RAM line |
| Data | `RamLabel` | RAM | Label of the line that gets the percentage (change it if you renamed the group in Afterburner) |
| Appearance | `FontFamily`, `FontSize`, `FontWeight`, `Italic` | Segoe UI, 15, 600, 0 | Size in px at 100% |
| Appearance | `ScalePct`, `OpacityPct`, `LineSpacingPct` | 100 | |
| Appearance | `Effect` | 1 | 0 none, 1 shadow, 2 outline |
| Appearance | `UseRtssColors` | 1 | Default text and shadow colors from RTSS's Global profile (`BaseColor`, `BgndColor`) |
| Appearance | `TextColor`, `EffectColor` | FFFFFF, 000000 | Used when `UseRtssColors=0` |
| Appearance | `PanelColor`, `PanelAlpha` | 000000, 0 | Background panel (alpha 0 = off) |
| System | `HotkeyToggle`, `HotkeyLock` | Ctrl+Alt+O, Ctrl+Alt+L | Modifiers `Ctrl Alt Shift Win` + `A-Z`, `0-9`, `F1-F24`, `Num0-9`, `Home`, `End`, `Insert`, `Delete`, `PageUp`, `PageDown`, `Pause`, `ScrollLock`, `Space`, arrows. Empty = off |
| System | `EfficiencyMode` | 1 | Below-normal priority + EcoQoS |
| System | `HardwareRendering` | 0 | Direct2D hardware instead of software |

## Diagnostics

`RTSSDesktopOSD.exe --dump <file>` renders one frame headlessly (no window, tray or hotkeys, and it
can run next to the normal instance) and writes it as raw premultiplied BGRA.
`tools\view-dump.ps1` wraps that and saves a PNG over a checkerboard:

```powershell
.\tools\view-dump.ps1 -Out $env:TEMP\osd.png
```

`tools\make-icon.ps1` regenerates `res\app.ico`.

## Limitations

- RTSS's built-in *own statistics* OSD (when no client supplies text) and Overlay Editor layers
  that rely on RTSS-internal data (images, fonts via `<FNT>`, hardware sensors read by RTSS itself)
  are not reproduced. Their tags are skipped instead of printed.
- Tab stops are approximated with elastic columns per slot, and aligned fields use the width of a
  digit in the current font. Layouts line up the way they do in game, but are not pixel-identical
  to RTSS's raster font.

## License

[MIT](LICENSE). RTSS (RivaTuner Statistics Server) and MSI Afterburner are separate products of their
respective authors; this tool only reads RTSS's public shared memory and is not affiliated with them.
