# Changelog

All notable changes to this mod are documented here. This project adheres to
[Semantic Versioning](https://semver.org/).

## [1.4] - 2026-07-14

### Fixed
- **DPI-scaled side padding.** `Clickable side padding (px)` is now interpreted
  in logical pixels and scaled by each monitor's DPI, matching how styler
  themes author their padding. A raw-pixel value that cleared the dock's
  styled edge at 100% scale clipped its border and rounded corner at 125%+.

## [1.3] - 2026-07-14

Resilience against taskbar elements that expose no geometry to UI Automation.

### Added
- **Ghost element handling.** Some tray elements are present and visible (or
  occupy layout space while hidden) yet expose no geometry through *any* UIA
  channel — on some Windows builds this includes the clock/notification
  button (`SystemTray.AccentText`): `BoundingRectangle` fails, hit-testing
  doesn't resolve it, and it even aborts bulk `FindAll` queries. Such
  "ghosts" are now detected; the mod first tries the legacy MSAA bridge
  (`LegacyIAccessible` → `IAccessible::accLocation`) for their true bounds,
  and otherwise extends the neighboring island by the new **Unmeasurable
  element allowance** setting (default 110 px, DPI-scaled) past the ghost's
  nearest measurable neighbor — worst case some empty strip stays clickable,
  which beats shearing real content off the dock.

### Changed
- **Fault-tolerant tree traversal.** Content discovery switched from
  `FindAll(TreeScope_Subtree)` — which silently aborts the whole query at the
  first faulty automation peer, hiding every element after it — to a manual
  `RawViewWalker` depth-first walk with per-node error handling and a node
  budget.

## [1.2] - 2026-07-14

### Fixed
- **Full-height island rects.** Click regions now span the taskbar window's
  full height instead of hugging the measured content's vertical extent.
  `SetWindowRgn` clips rendering as well as input, so content-height rects
  shaved a few pixels off the styled dock's vertical margins, borders, and
  rounded corners. Click-through only ever reclaims horizontal strips, so
  nothing is lost.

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
