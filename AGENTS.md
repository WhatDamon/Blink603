# Blink603

Blink603 emulates dual-processor PowerPC BeBox machines and the AT&T Hobbit
prototype on macOS and Linux. Apply these instructions across the repository.

## Repository layout

| Path | Responsibility |
| --- | --- |
| `src/main.c` | CLI, machine startup, and PowerPC run and resume orchestration |
| `src/cpu/`, `src/core/`, `src/disk/` | PowerPC execution, devices and checkpoints, disk images and BFS |
| `src/config/` | Configuration, instance libraries, and machine setup |
| `src/platform/` | SDL interface, native dialogs, and host backends for audio, input, networking, and serial ports |
| `src/hobbit/` | Hobbit backend, C API, and backend tests. Vendored code is under `vendor/` |
| `tests/unit/`, `tests/integration/`, `tests/support/` | Native tests, Python process-level tests, and test helpers |
| `packaging/macos/`, `tools/assets/` | macOS bundle and asset generation |

## Build and verify

Follow the build guide for presets, optional dependencies, and media tests.
Test registration and feature conditions live in `tests/CMakeLists.txt` and
`src/hobbit/CMakeLists.txt`. [Build guide](docs/BUILD.md)

## Project conventions

- Match the surrounding C11, C++17, or Objective-C code. Write comments,
  diagnostics, and interface strings in English. Keep project-document paths
  out of source comments.
- Keep guest-visible behavior in the emulation layer. Check register widths,
  byte order, interrupt routing, and emulated timing when changing a device.
  Use hardware documentation or reproducible guest behavior to establish
  the expected result.
- Keep instance configuration, managed disks, NVRAM, and suspend state together.
  Use relative paths for media stored inside an instance. The project is
  pre-release. Add migration or legacy formats only when the task calls for them.
- Preserve the guest viewport when changing desktop controls. Keep the
  toolbar and status bar at fixed logical heights during resize. Keep the
  owner visible while a dialog is open. Prefer system file and folder pickers
  and keep the SDL picker as the fallback when the system picker is unavailable.
- Keep upstream license notices with vendored files. Record new external
  sources or borrowed assets in the acknowledgements. [Acknowledgements](docs/ACKNOWLEDGEMENTS.md)

## Documentation

- Write project documentation in English.
- Edit existing documents when the task calls for it or when a change makes
  their contents inaccurate. Limit edits to the affected sections.
- Give each guide one reader task. Use links for material covered by another
  guide. The root README can summarize the project and point to those guides.
- Keep development notes and individual test runs in task updates. Publish
  compatibility conclusions when they help readers choose a guest, device,
  or configuration or understand a known limitation.

## Local files and processes

- Use the ignored `.local/` directory for guest media, private scripts, and
  captures kept in this checkout. Use portable paths in tracked files.
- Run guest tests against disposable copies of writable images. Use a
  temporary instance library for desktop tests. `BEBOX_INSTANCES_DIR` accepts
  an absolute path for that run.
- Give emulator and helper processes a timeout during tests. Terminate and
  reap them on failure as well as success, then remove the temporary files
  created for the task.
