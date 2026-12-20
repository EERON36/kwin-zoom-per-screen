// SPDX-License-Identifier: GPL-2.0-or-later
//
// The edge-push contract. Build and run without KWin:
//   g++ -std=c++20 -Isrc tests/viewmath_test.cpp -o /tmp/t && /tmp/t

#include "viewmath.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace ZoomPerScreen;

static int failures = 0;

static void check(bool ok, const char *what)
{
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

static bool near(double a, double b)
{
    return std::abs(a - b) < 1e-9;
}

int main()
{
    // A 1920-wide screen at x = 1920 (the right-hand monitor), zoomed 4x:
    // the view is 480 source pixels wide.
    const double lo = 1920, hi = 3840, extent = 1920 / 4.0;

    // Inside the view, nothing moves.
    for (double c = 2400 - 240; c <= 2400 + 240 - 1; c += 10) {
        check(near(pushAxis(2400, c, extent), 2400), "cursor inside the view moves nothing");
    }

    // Past an edge, the view moves exactly enough to keep the cursor on it.
    // (The cursor covers its pixel, so at 2650 its right side is at 2651.)
    check(near(pushAxis(2400, 2650, extent), 2411), "push right by the overshoot");
    check(near(pushAxis(2400, 2150, extent), 2390), "push left by the overshoot");

    // Moving back inside does not pull the view back.
    double center = pushAxis(2400, 2700, extent);
    check(near(pushAxis(center, 2600, extent), center), "no pull back after a push");

    // The view never leaves its screen, so pushing the cursor to the screen
    // edge lands the view on the screen edge and no further.
    check(near(clampAxis(pushAxis(3500, 3839, extent), extent, lo, hi), hi - extent / 2), "clamped at right edge");
    check(near(clampAxis(pushAxis(2100, 1920, extent), extent, lo, hi), lo + extent / 2), "clamped at left edge");

    // At 1x the view is the whole screen.
    check(near(clampAxis(100, 1920, lo, hi), 2880), "1x centres on the screen");

    // The view centre lands at the screen centre; the screen's left edge shows
    // the view's left edge.
    const double z = 4, c = 2600;
    const double t = translationAxis(lo, 1920, c, z);
    check(near(c * z + t, lo + 960), "view centre draws at screen centre");
    check(near((c - extent / 2) * z + t, lo), "view left edge draws at screen left edge");

    // A slide starts at `from`, ends at `to`, and its zoom is geometric.
    check(near(slideZoom(1, 4, 0), 1) && near(slideZoom(1, 4, 1), 4), "slide zoom endpoints");
    check(near(slideZoom(1, 4, 0.5), 2), "slide zoom is geometric at the midpoint");
    check(near(slideAxis(10, 20, 0), 10) && near(slideAxis(10, 20, 1), 20), "slide centre endpoints");

    // Zooming about the cursor keeps the point under it where it is on the
    // glass. Both monitors as one 3840-wide canvas, centre at 1920.
    {
        const double mid = 1920, cursor = 600;
        const double c2 = anchorAxis(1920, cursor, 1, 2);
        check(near((cursor - c2) * 2 + mid, (cursor - 1920) * 1 + mid), "anchor from 1x keeps the cursor still");
        check(near(c2, 1260), "anchor from 1x: centre");
        const double c3 = anchorAxis(c2, cursor, 2, 3);
        check(near((cursor - c3) * 3 + mid, (cursor - c2) * 2 + mid), "anchor between levels keeps the cursor still");
        check(near(anchorAxis(1000, 1000, 2, 5), 1000), "cursor at the centre stays the centre");
    }

    // All screens as one canvas, of screens of different heights: a
    // 1440-tall screen at y = 240 beside a 1920-tall one at y = 0. The
    // canvas is 1920 tall (centre 960); below y = 1680 the short screen
    // has no glass. Zoom 2: the view is 960 source pixels tall.
    {
        const double zoom = 2, mid = 960, top = 240, bottom = 1680;
        const auto glass = [&](double q, double centre) {
            return (q - centre) * zoom + mid;
        };

        // Pushed against the whole view, the cursor on the short screen's
        // last row lands below that screen's glass (the old behaviour).
        const double whole = clampAxis(pushAxis(960, 1679, 960), 960, 0, 1920);
        check(glass(1679, whole) >= bottom, "whole-view push loses the cursor below the short screen");

        // Pushed against the short screen's glass, its last row draws on its
        // last row of glass, so a 40-pixel panel along its bottom shows.
        const double c = clampAxis(pushAxisOnGlass(whole, 1679, zoom, mid, top, bottom), 960, 0, 1920);
        check(near(glass(1680, c), bottom), "cursor's last row ends on the glass's last row");
        check(glass(1640, c) >= top && glass(1640, c) < bottom, "bottom panel is on the glass");

        // Same at the top edge.
        const double ct = clampAxis(pushAxisOnGlass(960, 240, zoom, mid, top, bottom), 960, 0, 1920);
        check(near(glass(240, ct), top), "cursor's top row draws on the glass's top row");

        // Inside the glass, nothing moves.
        check(near(pushAxisOnGlass(960, 960, zoom, mid, top, bottom), 960), "cursor on the glass moves nothing");

        // When the glass is the whole canvas, this is plain edge-push.
        check(near(pushAxisOnGlass(700, 1500, zoom, mid, 0, 1920), pushAxis(700, 1500, 960)), "whole canvas is plain push");
    }

    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    std::printf("viewmath: all checks passed\n");
    return EXIT_SUCCESS;
}
