/*
    The arithmetic of edge-push, per axis. Pure: no KWin, no Qt, so it is
    tested on its own (tests/viewmath_test.cpp).

    The margin is fixed at 0 and there is no easing, which is what Windows
    Magnifier and macOS Zoom do.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <algorithm>
#include <cmath>

namespace ZoomPerScreen
{

// Edge-push along one axis. The view is still while the cursor is inside it;
// once the cursor goes past an edge, the centre moves by exactly enough to
// put the cursor back on that edge.
//
// The cursor covers the pixel [cursor, cursor + 1). Counting that pixel is
// what lets the view reach the far edge of the screen: the pointer stops on
// the screen's last pixel (3839 on a screen ending at 3840), not past it.
//
//   center - source-region centre on this axis
//   cursor - cursor position on this axis
//   extent - source-region extent on this axis (screen extent / zoom)
inline double pushAxis(double center, double cursor, double extent)
{
    const double lo = center - extent / 2.0;
    const double hi = center + extent / 2.0;
    if (cursor + 1.0 > hi) {
        return center + (cursor + 1.0 - hi);
    }
    if (cursor < lo) {
        return center - (lo - cursor);
    }
    return center;
}

// Keep the source region inside the screen on one axis. If the region is as
// large as the screen (zoom 1), centre it.
inline double clampAxis(double center, double extent, double boundMin, double boundMax)
{
    const double span = boundMax - boundMin;
    if (extent >= span) {
        return boundMin + span / 2.0;
    }
    return std::clamp(center, boundMin + extent / 2.0, boundMax - extent / 2.0);
}

// Smoothstep: the slide between zoom levels starts and ends gently.
inline double ease(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// Zoom part-way through a slide. Geometric, so each step looks the same size.
inline double slideZoom(double from, double to, double progress)
{
    return from * std::pow(to / from, ease(progress));
}

// Centre part-way through a slide. Linear in source space.
inline double slideAxis(double from, double to, double progress)
{
    return from + (to - from) * ease(progress);
}

// Changing zoom from `fromZoom` to `toZoom` without moving, on the glass,
// the point under the cursor: the new centre. Used when all screens zoom as
// one, where centring on the cursor would put it on the bezel.
inline double anchorAxis(double center, double cursor, double fromZoom, double toZoom)
{
    return cursor - (cursor - center) * fromZoom / toZoom;
}

// All screens as one canvas: edge-push against the part of the view that
// lands on one screen's glass, [glassMin, glassMax), rather than against the
// whole view. With screens of different sizes the canvas has gaps that no
// screen shows; this keeps the cursor out of them. The view is drawn so that
// a source point q lands on the glass at (q - center) * zoom + canvasMid.
inline double pushAxisOnGlass(double center, double cursor, double zoom, double canvasMid, double glassMin, double glassMax)
{
    const double offset = ((glassMin + glassMax) / 2.0 - canvasMid) / zoom;
    return pushAxis(center + offset, cursor, (glassMax - glassMin) / zoom) - offset;
}

// Where the screen's top-left draws the source: the translation, in logical
// pixels, applied after scaling the source by `zoom`. A source point q lands
// at q * zoom + translation.
inline double translationAxis(double screenMin, double screenExtent, double center, double zoom)
{
    return screenMin + screenExtent / 2.0 - center * zoom;
}

} // namespace ZoomPerScreen
