# DemoFrame

A local, silent screen recorder for Windows 11 x64. Choose a window or one SDR display, draw up to three fixed masks, record, then export a landscape or vertical MP4. The application needs no account or network connection.

[Quick start](../../docs/demoframe/QuickStart.txt) · [Privacy and local data](../../docs/demoframe/Privacy.txt) · [Packaging](packaging/README.md) · [Beta feedback](../../docs/demoframe/BetaFeedback.md)

## Build from source

Use a Windows 11 x64 machine with Visual Studio 2022 C++ build tools, a Windows 11 SDK (10.0.26100 or newer) including C++/WinRT, and CMake 3.24 or newer. The recording and export pipeline uses the Windows media features. N editions require the Media Feature Pack. The default build links the C++ runtime statically. A separate test executable contains the synthetic media generators.

From an x64 Native Tools prompt at the repository root, with Ninja on PATH, run

```powershell
cmake -S apps/demoframe -B apps/demoframe/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build apps/demoframe/build --parallel
```

Follow the repository's [per-build Git synchronization rules](../../AGENTS.md). Generated files in the build and dist directories should stay local.

For a Visual Studio solution use a fresh build directory, replace `-G Ninja` with `-G "Visual Studio 17 2022" -A x64` and pass `--config Release` to the build command. Use the Release subfolder for packaging.

## Test and package

Run these tests on an interactive Windows desktop. The window checks briefly show controlled windows and a copy of the recorder. They capture only those test windows. The tests never select other applications or a monitor.

```powershell
ctest --test-dir apps/demoframe/build -C Release --output-on-failure
.\apps\demoframe\packaging\Package.ps1 -Msix
```

Read the three reports in `build/verification`. The video test decodes the masked draft and two final videos, verifies frame counts and colors, checks seek, motion and mask edges, and exercises draft recovery. The window test requires WGC to block a resize. The lifecycle test edits a mask in the real UI, records two sections and checks every decoded frame for the test color reserved for countdown and pause. The [synthetic soak](tests/Soak.md) also checks frame IDs, timing and process memory.

Before public release test a 30-minute session and 10 minutes of a numbered moving window on a 60 Hz or faster display. Compare decoded IDs against the source. Distinguish repeated frames on static screens from missed source updates. Check CPU, private memory, actual left and right clicks, multi-display DPI, lock, disk-full and recovery behavior on Intel, NVIDIA and AMD devices. A successful encoder benchmark alone does not validate these cases.

## How it works

- Windows.Graphics.Capture supplies BGRA textures with the OS cursor disabled. Both capture and pointer tracking use the same high resolution clock. On resume, a fresh capture pool rejects older frames. Closing or changing the source ends the take and preserves completed frames.
- Direct3D 11 applies solid masks before blur and resizing. The recorder stores a protected H.264 draft and filtered pointer events locally. A solid mask covers a fixed rectangle. Text that scrolls outside that rectangle is still visible.
- Media Foundation tries a hardware encoder with NV12 surfaces and then a compatible fallback. Fragmented MP4 is preferred for drafts. Recovery is limited to what the Windows decoder can open. The current preview caps the draft's longest side at 1920 pixels, retaining the source aspect ratio. A narrow vertical crop can make text soft.
- A second device handles the export. Camera motion and cursor effects are evaluated from the saved timestamps. Vertical fill disables additional zoom. The final H.264 file is staged alongside the destination and verified before replacement.
- The preview has optional branding and no licensing backend, audio, timeline, OCR, 4K output or cloud upload. The unsigned Store package uses placeholder identity information. The ZIP is the private beta distribution.
