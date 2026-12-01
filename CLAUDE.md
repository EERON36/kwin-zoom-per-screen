# kwin-zoom-per-screen

KDE Plasma's zoom effect, forked as an out-of-tree KWin plugin
(`zoomperscreen`) so each screen zooms on its own: one screen magnified
while a video or chat on another stays at 1x. Stock KWin can't
([bug 479965](https://bugs.kde.org/show_bug.cgi?id=479965)). Plasma 6 on
Wayland.

## The one behaviour

Zoom in centred on the pointer. After that, a zoomed screen's view moves only
when the pointer, on that screen, pushes against the edge of the view, by
exactly the overshoot (margin 0, no easing, as Windows Magnifier and macOS
Zoom do). When the pointer leaves a zoomed
screen, that view stays put.

## Rules

1. **Nothing but the pointer moves the view.** No focus, text-caret, keyboard
   or window following, ever. Do not bring back KWin's FocusTracker,
   TextCaretTracker or MoveZoom* actions.
2. Edge-push is the only tracking mode. No proportional or centred modes.
3. The unit of zoom is a screen (`LogicalOutput`). Never draw one screen's
   zoom on another, and never make an unzoomed screen pay for a zoomed one:
   repaints go only to zoomed screens a change touches. The one exception
   is all-screens mode (Meta+Shift+Z): the whole desktop is
   one canvas, like stock zoom, so every screen draws every screen's
   picture and any change repaints all. Zooming in there keeps the point
   under the pointer still on the glass (`anchorAxis`) instead of centring,
   since the canvas centre is the bezel. The mode is not saved.
4. The edge-push arithmetic lives in `src/viewmath.h`, pure (no KWin, no Qt),
   tested by `tests/viewmath_test.cpp`. Every change to it ships with a test.
5. Nothing may leave a screen zoomed after KWin restarts or the plugin fails
   to load. The zoom level is deliberately not saved.
6. `upstream/` is KWin's zoom effect at v6.8.3, verbatim. Don't edit it; it
   is the baseline for diffs and for the eventual upstream merge request.
7. Settings live in kwinrc `[Effect-zoomperscreen]`, defined in
   `src/zoomperscreen.kcfg`.

## Build

```sh
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build --output-on-failure
sudo cmake --install build      # needs a password; the user runs it
```

Installs `/usr/lib/qt6/plugins/kwin/effects/plugins/zoomperscreen.so`.
Must be rebuilt after every Plasma update (KWin plugins are version-locked).
The "No such remote 'origin'" line from cmake is harmless.

Enable: System Settings → Desktop Effects → Accessibility → Zoom per Screen
(same exclusive group as stock Zoom), or
`kwriteconfig6 --file kwinrc --group Plugins --key zoomEnabled false`,
`... --key zoomperscreenEnabled true`, then
`qdbus6 org.kde.KWin /KWin reconfigure`.

Testing inside KWin is risky: a crash restarts the compositor and can kill
apps. Tell the user to save their work before loading a new build.

## State

- Builds and links against KWin 6.8.3; `viewmath` test passes.
- Both modes verified by hand inside KWin 6.8.3 (2026-12-01) on two
  1920x1080 screens at different refresh rates, no scaling: pointer
  placement, edge-push, crossing screens, video smooth on the unzoomed one.
  Untested: fractional scaling, mixed resolutions, 3+ screens, X11.
- Installing over the loaded plugin: copy to a temp name then `mv` (an
  in-place overwrite of a mapped .so can crash KWin), then log out and in;
  KWin keeps the old copy loaded until then.
- Gotcha: switching from stock Zoom to this in System Settings left
  Meta+= dead (both register `view_zoom_in`; unloading stock likely dropped
  the shared shortcut). Fix: `qdbus6 org.kde.KWin /Effects
  org.kde.kwin.Effects.unloadEffect zoomperscreen`, then `loadEffect`.
  Should not recur after a reboot.
- Open question: `blocksDirectScanout()` is left at KWin's default, so while
  any screen is zoomed, fullscreen video on the other screen may lose direct
  scanout. Only revisit if someone notices it.
- Later: offer the change to KDE as a fix for bug 479965.
