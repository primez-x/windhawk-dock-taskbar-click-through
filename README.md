# Taskbar Dock Click-Through

> **This repo has moved.** Active development now happens on the
> [`taskbar-dock-click-through`](https://github.com/primez-x/windhawk-mods/tree/taskbar-dock-click-through)
> branch of [primez-x/windhawk-mods](https://github.com/primez-x/windhawk-mods), a fork of the
> official Windhawk mods collection. This repo is kept for history and will be archived.

A [Windhawk](https://windhawk.net/) mod that passes mouse clicks through the
empty area of a centered/floating Windows 11 taskbar to the windows and desktop
beneath, sized live to the visible dock.

## Why

Companion to the **Windows 11 Taskbar Styler**. When a styler theme (e.g.
*WindowGlass*) shrinks the taskbar into a small centered/floating "dock", the
underlying taskbar window still spans the whole screen edge, so clicks on the
visually-empty strip to either side of the dock are swallowed instead of
reaching the desktop or the window beneath. This mod clips the taskbar window's
input region down to the **actual visible dock**, so the empty space becomes
click-through.

It is purely additive: it does no styling and does not replace the Taskbar
Styler — the styler controls XAML visuals, this controls the window's input
region. Disable or remove it and the taskbar's input region returns to full
width.

## How it works

A background thread measures the visible dock via UI Automation (the app-button
frame, task list, and system-tray buttons, in physical screen pixels). It groups
that content into one or more *islands* by horizontal gap, so it adapts
automatically to a single centered dock, a two-island app+tray layout, or a
three-island widgets+apps+tray layout, and applies a matching multi-rectangle
window region (`SetWindowRgn`) that keeps every island clickable while the empty
space between and around them stays click-through. It re-measures on an interval,
so the region tracks the dock as apps open and close, and it handles every
taskbar (primary and secondary monitors) independently. When the dock can't be
measured (e.g. while the taskbar is auto-hidden), it falls safe to the full
clickable bar.

An island whose outer edge lands within ~48 px of the taskbar window edge is
snapped flush to that edge, so an edge-anchored styled pill (e.g. a right-aligned
system tray) is fully covered regardless of per-monitor DPI.

## Installation

This is a single-file Windhawk mod.

1. Install [Windhawk](https://windhawk.net/).
2. Open Windhawk → **Create New Mod**.
3. Replace the editor contents with
   [`taskbar-dock-click-through.wh.cpp`](taskbar-dock-click-through.wh.cpp).
4. Press **Compile** (Ctrl+B), then **enable** the mod.

It targets `explorer.exe`, x86-64. Pair it with a centered/floating taskbar
theme (e.g. the Taskbar Styler's *WindowGlass*); with a normal full-width
taskbar there is no empty space and the mod has no visible effect.

## Settings

| Setting | Default | Description |
| --- | --- | --- |
| Refresh interval (ms) | `250` | How often the visible dock is re-measured and the region updated. Lower is more responsive; uses slightly more CPU. Clamped 50–2000. |
| Clickable side padding (px) | `0` | Extra clickable pixels kept on each side of the dock before the click-through area begins. 0 hugs the dock exactly. |
| Container-ignore threshold (% of bar width) | `90` | Any taskbar element wider than this % of the taskbar width is treated as a full-width background/container and ignored. 100 disables the guard. In other words, a dock that spans >90% of the width is treated as full-width with no click-through capability. Lowering this value allows for smaller "docks" to still be treated as full width, disabling click-through if above the threshold. Clamped 10–100. |
| Island split gap (px) | `120` | Dock content separated by a horizontal gap wider than this many physical pixels is treated as a separate floating island with its own click-through rectangle. Clamped 8–4000. |

## License

[GPL-3.0](LICENSE).
