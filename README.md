# kwin-zoom-per-screen

KDE Plasma's zoom, one screen at a time. Zoom in on the screen your pointer
is on, and the other screens stay at normal size, so a video or a chat on the
second monitor isn't magnified with everything else.

This is KWin's own zoom effect (`src/plugins/zoom`, Plasma 6.8.3) with these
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
- **All screens as one, when you want it.** <kbd>Meta</kbd>+<kbd>Shift</kbd>+<kbd>Z</kbd>
  switches to zooming the whole desktop as one wide canvas, the way KDE's
  Zoom does, and back. Zooming in that mode keeps what's under the pointer
  where it is, so it doesn't land on the bezel between monitors.

The pristine upstream source is in `upstream/` so every change is a diff
against it.

## Plasma 6.9's built-in version

KDE's own Zoom will zoom only the screen the pointer is on by default from
Plasma 6.9, due February 2027
([bug 479965](https://bugs.kde.org/show_bug.cgi?id=479965),
[merge request](https://invent.kde.org/plasma/kwin/-/merge_requests/10263)).
If that is all you need, you won't need this plugin. Going by the merged
code, the differences are:

| | KDE's Zoom in 6.9 | Zoom per Screen |
|---|---|---|
| Pointer moves to another screen | the zoom follows it, and the first screen returns to normal | the zoomed screen stays zoomed where you left it |
| Zoom level | one, shared | one per screen |
| Zooming all screens together | `ZoomAllScreens` setting | <kbd>Meta</kbd>+<kbd>Shift</kbd>+<kbd>Z</kbd> |
| Following keyboard focus and the text cursor | yes, as options | no |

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
<kbd>Meta</kbd>+<kbd>0</kbd>, and <kbd>Meta</kbd>+<kbd>Ctrl</kbd>+scroll,
plus <kbd>Meta</kbd>+<kbd>Shift</kbd>+<kbd>Z</kbd> for all screens at once.
The numeric keypad's <kbd>+</kbd>, <kbd>-</kbd> and <kbd>0</kbd> work too.
All can be changed in System Settings → Shortcuts → KWin.

If the zoom shortcuts do nothing right after switching from KDE's Zoom, the
two effects briefly fought over them. Log out and back in, or run
`qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect zoomperscreen`
then the same with `loadEffect`.

**Rebuild after every Plasma update.** KWin plugins only load into the exact
KWin version they were built for. After an update KWin skips the old build
and zoom does nothing until you rebuild. It can't leave a screen stuck
zoomed. One command does it all, safely, even while the plugin is in use:

```sh
scripts/rebuild.sh
```

It builds, runs the tests, and installs (asking for your password). Then log
out and back in: KWin keeps the old plugin loaded until it restarts.

On Arch and derivatives, pacman can do this for you after every KWin
update:

```sh
sudo scripts/rebuild.sh --install-hook    # turn on
sudo scripts/rebuild.sh --remove-hook     # turn off
```

The hook keeps a root-owned copy of the script (in
`/usr/local/lib/kwin-zoom-per-screen/`) rather than running one from your
home folder, and does the build itself as you, not as root. If a build ever
fails, pacman carries on, the old plugin is left alone, and the message
says where the log is. Run `--install-hook` again if you move the
repository or the script changes.


## Will it work on my setup?

Tested on Plasma 6.8.3, Wayland, two 1920x1080 monitors at different
refresh rates (144 Hz and 60 Hz) with no scaling. It is written to work with
any number of monitors, any resolutions, refresh rates and arrangement, and
with display scaling, but those haven't been tried yet. Reports welcome.

- **Wayland only.** Not built or tested for the X11 session.
- **Plasma 6.8.x.** It must be built against the KWin you run; other
  versions may need small source changes.
- In all-screens mode with monitors of different sizes, or not lined up,
  parts of the zoomed view that fall outside every monitor show black, as
  in KDE's Zoom. Unlike KDE's Zoom, the view never pushes the pointer, or
  the edges of a monitor (a panel along the bottom, say), into those gaps.

## Settings

In `~/.config/kwinrc`, group `[Effect-zoomperscreen]`:

| Key | Default | |
|---|---|---|
| `ZoomFactor` | 1.2 | each zoom step multiplies or divides by this |
| `PixelGridZoom` | 15 | at and above this zoom, draw a pixel grid |
| `UsePatternUpscaler` | true | sharper text and edges below the pixel-grid zoom |
| `Sharpness` | 0.5 | extra sharpness for zoomed text; 0 is off, above 1 gets jagged |
| `SlideDuration` | 300 | ms a zoom change slides for; 0 snaps |
| `PointerAxisGestureModifiers` | Meta+Control | hold these and scroll to zoom |

Apply changes with
`qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.reconfigureEffect zoomperscreen`.

## Tests

The edge-push arithmetic is in `src/viewmath.h`, with no KWin dependency,
and tested by `tests/viewmath_test.cpp`. It runs as part of `ctest`, or alone:

```sh
g++ -std=c++20 -Isrc tests/viewmath_test.cpp -o /tmp/viewmath_test && /tmp/viewmath_test
```

## License

GPL-2.0-or-later, as KWin. See `LICENSES/`.
