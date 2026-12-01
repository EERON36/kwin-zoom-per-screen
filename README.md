# kwin-zoom-per-screen

KDE Plasma's zoom, one screen at a time. Zoom in on the screen your pointer
is on, and the other screens stay at normal size, so a video or a chat on the
second monitor isn't magnified with everything else.

This is KWin's own zoom effect (`src/plugins/zoom`, Plasma 6.8.3) with three
changes:

- **Each screen zooms on its own.** Zoom shortcuts act on the screen under
  the pointer. A screen that isn't zoomed is painted untouched.
- **Edge-push only.** A zoomed screen's view moves only when the pointer, on
  that screen, pushes against the edge of the view. When the pointer leaves
  that screen, its view stays put. The view moves by exactly the pointer's
  overshoot: no margin, no easing, the same as Windows Magnifier.
- **Nothing else moves the view.** Focus and text-caret following and the
  keyboard pan shortcuts are removed. The zoom level isn't saved, so after a
  KWin restart every screen starts at normal size.

The pristine upstream source is in `upstream/` so every change is a diff
against it. The aim is to offer this to KDE as a fix for
[bug 479965](https://bugs.kde.org/show_bug.cgi?id=479965).

## Build and install (Arch Linux and derivatives)

```sh
sudo pacman -S --needed cmake extra-cmake-modules vulkan-headers
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```

Then **System Settings → Window Management → Desktop Effects →
Accessibility → Zoom per Screen**. It is in the same group as KDE's Zoom, so
turning it on turns that off. The shortcuts are KDE's usual ones:
<kbd>Meta</kbd>+<kbd>=</kbd>, <kbd>Meta</kbd>+<kbd>-</kbd>,
<kbd>Meta</kbd>+<kbd>0</kbd>, and <kbd>Meta</kbd>+<kbd>Ctrl</kbd>+scroll.

**Rebuild after every Plasma update.** KWin plugins are tied to the exact
KWin version. If you forget, KWin skips the plugin and you have no zoom until
you rebuild (`cmake --build build && sudo cmake --install build`, then
re-enable the effect). It can't leave a screen stuck zoomed.

## Settings

In `~/.config/kwinrc`, group `[Effect-zoomperscreen]`:

| Key | Default | |
|---|---|---|
| `ZoomFactor` | 1.2 | each zoom step multiplies or divides by this |
| `PixelGridZoom` | 15 | at and above this zoom, draw a pixel grid |
| `UsePatternUpscaler` | true | sharper text and edges below the pixel-grid zoom |
| `SlideDuration` | 300 | ms a zoom change slides for; 0 snaps |
| `PointerAxisGestureModifiers` | Meta+Control | hold these and scroll to zoom |

Apply changes with
`qdbus6 org.kde.KWin /KWin reconfigure`.

## Tests

The edge-push arithmetic is in `src/viewmath.h`, with no KWin dependency,
and tested by `tests/viewmath_test.cpp`. It runs as part of `ctest`, or alone:

```sh
g++ -std=c++20 -Isrc tests/viewmath_test.cpp -o /tmp/viewmath_test && /tmp/viewmath_test
```

## License

GPL-2.0-or-later, as KWin. See `LICENSES/`.
