# Changelog

All notable changes to this mod are documented here. This project adheres to
[Semantic Versioning](https://semver.org/).

## [1.1] - 2026-06-25

Dynamic multi-island support and DPI-robust edge coverage.

### Added
- **Multi-island regions.** The dock is now split into one or more *islands* by
  clustering matched content on horizontal gaps (`Island split gap (px)`
  setting, default 120 px). A complex multi-rectangle window region is built per
  taskbar (`CreateRectRgn` + `CombineRgn`), so a single centered dock, a
  two-island app+tray layout, and a three-island widgets+apps+tray layout all
  work with no per-layout code — and the empty gaps *between* islands stay
  click-through.
- **Clickable side padding** setting to pad each island out to its styled pill
  edge (the system tray pill overhangs its measured content).
- **Edge-snapping** (48 px): an island whose outer edge lands near the taskbar
  window edge snaps flush to it, guaranteeing an edge-anchored pill is fully
  covered at any per-monitor DPI without clipping real buttons.

### Changed
- Region comparison switched from a single-rect box compare to `EqualRgn` over
  the full multi-rect region, so updates apply only on a genuine change.

## [1.0] - 2026-06-24

Initial version.

### Added
- Clips each taskbar window's input region to the visible centered/floating
  dock via `SetWindowRgn`, making the empty side strips click-through.
- Background worker thread measures the dock with UI Automation in physical
  screen pixels (app-button frame, task list, system-tray buttons), avoiding
  DPI math and fragile `taskbar.dll` symbol hooks.
- Region application marshaled onto each taskbar's own UI thread via a window
  subclass, reconciling only when the region actually differs.
- Handles every taskbar (primary `Shell_TrayWnd` and secondary
  `Shell_SecondaryTrayWnd`) independently, re-enumerated each tick.
- Fails safe to a fully clickable bar whenever the dock can't be measured
  (e.g. while auto-hidden).
- Settings: refresh interval, and a container-ignore threshold that rejects
  full-width background elements when measuring the dock.
- Clean teardown clears all regions and removes subclasses on disable.
