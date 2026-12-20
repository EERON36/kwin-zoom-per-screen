# kwin-zoom-per-screen

Notes for anyone (person or AI assistant) changing this code. For what it
does and how to install it, see README.md. Ideas and open work are GitHub
issues.

KDE Plasma's zoom effect, forked as an out-of-tree KWin plugin
(`zoomperscreen`) so each screen zooms on its own: one screen magnified
while a video or chat on another stays at 1x. Fixes
[KDE bug 479965](https://bugs.kde.org/show_bug.cgi?id=479965). Plasma 6 on
Wayland.

## The default behaviour

Zoom in centred on the pointer. After that, a zoomed screen's view moves only
when the pointer, on that screen, pushes against the edge of the view, by
exactly the overshoot (margin 0, no easing, as Windows Magnifier and macOS
Zoom do). When the pointer leaves a zoomed screen, that view stays put.

## Rules

1. **Nothing but the pointer moves the view.** No focus, text-caret, keyboard
   or window following. Do not bring back KWin's FocusTracker,
   TextCaretTracker or MoveZoom* actions.
2. **Defaults don't change.** The behaviour above is what people rely on.
   New behaviours (other tracking modes, zoom speeds, filters) come only as
   options that are off unless turned on.
3. The unit of zoom is a screen (`LogicalOutput`). Never draw one screen's
   zoom on another, and never make an unzoomed screen pay for a zoomed one:
   repaints go only to zoomed screens a change touches. The one exception
   is all-screens mode (Meta+Shift+Z): the whole desktop is one canvas,
   like stock zoom, so every screen draws every screen's picture and any
   change repaints all. Zooming in there keeps the point under the pointer
   still on the glass (`anchorAxis`) instead of centring, since the canvas
   centre is usually a bezel. With screens of different sizes the canvas
   has gaps no screen shows; edge-push keeps the pointer out of them
   (`pushAxisOnGlass`). The mode is not saved.
4. View arithmetic lives in `src/viewmath.h`, pure (no KWin, no Qt), tested
   by `tests/viewmath_test.cpp`. Every change to it ships with a test.
5. Nothing may leave a screen zoomed after KWin restarts or the plugin fails
   to load. The zoom level is deliberately not saved.
6. `upstream/` is KWin's zoom effect at v6.8.3, verbatim. Don't edit it; it
   is the baseline for diffs and for an eventual upstream merge request.
7. Settings live in kwinrc `[Effect-zoomperscreen]`, defined in
   `src/zoomperscreen.kcfg`.

## Build and install

```sh
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build --output-on-failure
scripts/rebuild.sh              # build from clean, test, install (sudo)
```

Installs `/usr/lib/qt6/plugins/kwin/effects/plugins/zoomperscreen.so`. It
must be rebuilt after every Plasma update (KWin plugins are version-locked).

- **Never overwrite the installed .so in place**: KWin has it mapped and can
  crash. Write a new file beside it and rename it over the old one, which is
  what `scripts/rebuild.sh` does. KWin keeps the old copy until the user
  logs out and back in.
- `scripts/rebuild.sh --install-hook` adds a pacman hook (Target = kwin)
  that runs a root-owned copy of the script from
  `/usr/local/lib/kwin-zoom-per-screen/` and builds as the repository's
  owner via `runuser`. Keep it that way: root must never execute files from
  a user's checkout. `ZPS_TEST_DEST` redirects the install for testing.
- Loading a new build is risky: a KWin crash restarts the compositor and can
  kill apps. Save work first.

Enable: System Settings → Desktop Effects → Accessibility → Zoom per Screen
(same exclusive group as stock Zoom), or
`kwriteconfig6 --file kwinrc --group Plugins --key zoomEnabled false`,
`... --key zoomperscreenEnabled true`, then
`qdbus6 org.kde.KWin /KWin reconfigure`.

## Known quirks

- Switching from stock Zoom to this in a running session can leave the zoom
  shortcuts dead (both register `view_zoom_in`; unloading stock drops the
  shared shortcut). Reload the effect with `qdbus6 org.kde.KWin /Effects
  org.kde.kwin.Effects.unloadEffect zoomperscreen`, then `loadEffect`, or
  log out and in.
- `blocksDirectScanout()` is left at KWin's default, so while any screen is
  zoomed, fullscreen video on another screen may lose direct scanout. Not
  noticed in practice so far.
- The cmake line "No such remote 'origin'" is harmless.
