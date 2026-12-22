/*
    Zoom per screen: KWin's zoom effect, with each screen zoomed on its own.

    Derived from KWin's zoom effect (src/plugins/zoom, v6.8.3).

    SPDX-FileCopyrightText: 2006 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2010 Sebastian Sauer <sebsauer@kdab.com>
    SPDX-FileCopyrightText: 2025 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "core/colorspace.h"
#include "effect/effect.h"
#include "effect/timeline.h"

#include <QAction>
#include <QMatrix4x4>
#include <QPointF>

#include <map>
#include <memory>
#include <optional>

namespace KWin
{

class GLFramebuffer;
class GLTexture;
class GLShader;
class LogicalOutput;

/*
 * Each screen has its own zoom level and its own view. Zooming acts on the
 * screen under the pointer; the other screens are left alone and painted
 * exactly as they would be without this effect.
 *
 * The view of a zoomed screen moves only when the pointer, on that screen,
 * pushes against the edge of the view (edge-push, margin 0, no easing).
 * Nothing else moves it: no focus or text-caret following, no keyboard
 * panning. When the pointer leaves a zoomed screen, that screen's view stays
 * where it was.
 *
 * Meta+Shift+Z switches to zooming all screens as one canvas, as stock
 * KWin does: one view over the whole desktop, drawn across every monitor,
 * with the same edge-push at the outer edges of the desktop.
 */
class ZoomPerScreenEffect : public Effect
{
    Q_OBJECT

public:
    ZoomPerScreenEffect();
    ~ZoomPerScreenEffect() override;

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data) override;
    bool paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen) override;
    void postPaintScreen() override;
    bool isActive() const override;
    int requestedEffectChainPosition() const override;

private Q_SLOTS:
    void zoomIn();
    void zoomOut();
    void actualSize();
    void toggleBothScreens();
    void slotMouseChanged(const QPointF &pos, const QPointF &old);
    void slotWindowAdded(EffectWindow *w);
    void slotWindowDamaged(EffectWindow *w);
    void slotScreenRemoved(LogicalOutput *screen);

private:
    // What a screen shows: a magnification and the centre of the source
    // region, in global logical coordinates.
    struct ViewState
    {
        double zoom = 1.0;
        QPointF center;
    };

    // One zoomed screen. A screen with no entry is not zoomed.
    struct ScreenZoom
    {
        // Target. `center` is where edge-push acts.
        double zoom = 1.0;
        QPointF center;

        // Slide from `from` to the target; done when progress reaches 1.
        ViewState from;
        double progress = 1.0;
        AnimationClock clock;
    };

    struct OffscreenData
    {
        std::unique_ptr<GLTexture> texture;
        std::unique_ptr<GLFramebuffer> framebuffer;
        RectF viewport;
        std::shared_ptr<ColorDescription> color = ColorDescription::sRGB;
        // Which all-screens zoom this texture was last painted for. A
        // texture from an earlier one is stale and not drawn on the others.
        int spanGeneration = -1;
    };

    LogicalOutput *screenUnderPointer() const;
    void setZoom(LogicalOutput *screen, double zoom, bool animate);
    double zoomOf(LogicalOutput *screen) const;
    double currentZoom() const;
    void setZoomHere(double zoom, bool animate);
    void setSpanZoom(double zoom, bool animate);
    RectF spanGeometry() const;
    void keepPointerOnGlass(ScreenZoom &z, const RectF &g, const QPointF &pointer) const;
    OffscreenData *renderOffscreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen);
    void drawOffscreen(const OffscreenData &offscreen, const RenderTarget &renderTarget, const RenderViewport &viewport, const QMatrix4x4 &viewMatrix, GLShader *shader);
    void realtimeZoom(double delta);
    ViewState shown(const RectF &bounds, const ScreenZoom &z) const;
    void repaintZoomedScreens();
    void repaintZoomedScreensTouching(const RectF &area);
    void updateMouseTracking();

    OffscreenData *ensureOffscreenData(const RenderTarget &renderTarget, const RenderViewport &viewport, LogicalOutput *screen);
    GLShader *shaderForZoom(double zoom);

    double m_zoomFactor = 1.2;
    double m_pixelGridZoom = 15.0;
    bool m_usePatternUpscaler = true;
    float m_sharpness = 0.0;
    std::chrono::milliseconds m_slideDuration{300};

    std::map<LogicalOutput *, ScreenZoom> m_screens;
    // Zoom keys act on every screen at once (stock KWin's way) instead of
    // the one under the pointer. Not saved: every session starts per screen.
    bool m_bothScreens = false;
    // The one view while all screens zoom together; empty at 1x.
    std::optional<ScreenZoom> m_span;
    int m_spanGeneration = 0;
    bool m_trackingMouse = false;
    std::map<LogicalOutput *, OffscreenData> m_offscreenData;
    std::unique_ptr<GLShader> m_upscalerShader;
    std::unique_ptr<GLShader> m_pixelGridShader;

    std::unique_ptr<QAction> m_zoomInAxisAction;
    std::unique_ptr<QAction> m_zoomOutAxisAction;
    Qt::KeyboardModifiers m_axisModifiers;
    std::unique_ptr<QAction> m_touchpadAction;
    double m_lastPinchProgress = 0;
};

} // namespace KWin
