/*
    Zoom per screen: KWin's zoom effect, with each screen zoomed on its own.

    Derived from KWin's zoom effect (src/plugins/zoom, v6.8.3). The
    offscreen render and the upscaling shaders are KWin's; the per-screen
    state and the edge-push view are new.

    SPDX-FileCopyrightText: 2006 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2010 Sebastian Sauer <sebsauer@kdab.com>
    SPDX-FileCopyrightText: 2025 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "zoom.h"
#include "core/output.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "effect/effectwindow.h"
#include "opengl/eglcontext.h"
#include "opengl/glutils.h"
#include "viewmath.h"
#include "zoomperscreenconfig.h"

#include <KGlobalAccel>
#include <KStandardActions>

#include <QAction>

#include <cmath>

using namespace std::chrono_literals;
using namespace ZoomPerScreen;

static void ensureResources()
{
    Q_INIT_RESOURCE(zoomperscreen);
}

// KWin's own helper for this (utils/keys.h) is not exported to plugins.
static Qt::KeyboardModifiers stringToKeyboardModifiers(const QString &string)
{
    Qt::KeyboardModifiers modifiers;
    const auto parts = string.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString p = part.trimmed().toLower();
        if (p == QLatin1String("meta")) {
            modifiers |= Qt::MetaModifier;
        } else if (p == QLatin1String("control") || p == QLatin1String("ctrl")) {
            modifiers |= Qt::ControlModifier;
        } else if (p == QLatin1String("alt")) {
            modifiers |= Qt::AltModifier;
        } else if (p == QLatin1String("shift")) {
            modifiers |= Qt::ShiftModifier;
        }
    }
    return modifiers;
}

namespace KWin
{

ZoomPerScreenEffect::ZoomPerScreenEffect()
{
    ensureResources();

    ZoomPerScreenConfig::instance(effects->config());

    QAction *a = nullptr;

    a = KStandardActions::zoomIn(this, &ZoomPerScreenEffect::zoomIn, this);
    // KWin tells the numeric keypad's keys apart from the main ones.
    KGlobalAccel::setGlobalShortcut(a, QList<QKeySequence>{QKeySequence(Qt::META | Qt::Key_Plus), QKeySequence(Qt::META | Qt::Key_Equal), QKeySequence(QKeyCombination(Qt::MetaModifier | Qt::KeypadModifier, Qt::Key_Plus))});
    QAction *zoomInAction = a;

    a = KStandardActions::zoomOut(this, &ZoomPerScreenEffect::zoomOut, this);
    KGlobalAccel::setGlobalShortcut(a, QList<QKeySequence>{QKeySequence(Qt::META | Qt::Key_Minus), QKeySequence(QKeyCombination(Qt::MetaModifier | Qt::KeypadModifier, Qt::Key_Minus))});
    QAction *zoomOutAction = a;

    KGlobalAccel::setInverseShortcutActions(zoomInAction, zoomOutAction);

    a = KStandardActions::actualSize(this, &ZoomPerScreenEffect::actualSize, this);
    KGlobalAccel::setGlobalShortcut(a, QList<QKeySequence>{QKeySequence(Qt::META | Qt::Key_0), QKeySequence(QKeyCombination(Qt::MetaModifier | Qt::KeypadModifier, Qt::Key_0))});

    a = new QAction(this);
    a->setObjectName(QStringLiteral("ZoomPerScreenToggleBoth"));
    a->setText(QStringLiteral("Zoom per Screen: Toggle Zooming All Screens"));
    KGlobalAccel::setGlobalShortcut(a, QKeySequence(Qt::META | Qt::SHIFT | Qt::Key_Z));
    connect(a, &QAction::triggered, this, &ZoomPerScreenEffect::toggleBothScreens);

    m_touchpadAction = std::make_unique<QAction>();
    connect(m_touchpadAction.get(), &QAction::triggered, this, [this]() {
        if (currentZoom() > 1.0 && currentZoom() < 1.15) {
            setZoomHere(1.0, true);
        }
        m_lastPinchProgress = 0;
    });
    effects->registerTouchpadPinchShortcut(PinchDirection::Expanding, 3, m_touchpadAction.get(), [this](qreal progress) {
        const qreal delta = progress - m_lastPinchProgress;
        m_lastPinchProgress = progress;
        realtimeZoom(delta);
    });
    effects->registerTouchpadPinchShortcut(PinchDirection::Contracting, 3, m_touchpadAction.get(), [this](qreal progress) {
        const qreal delta = progress - m_lastPinchProgress;
        m_lastPinchProgress = progress;
        realtimeZoom(-delta);
    });

    connect(effects, &EffectsHandler::windowAdded, this, &ZoomPerScreenEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::screenRemoved, this, &ZoomPerScreenEffect::slotScreenRemoved);
    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        slotWindowAdded(w);
    }

    reconfigure(ReconfigureAll);
}

ZoomPerScreenEffect::~ZoomPerScreenEffect() = default;

void ZoomPerScreenEffect::reconfigure(ReconfigureFlags)
{
    ZoomPerScreenConfig::self()->read();
    m_zoomFactor = std::max(1.01, ZoomPerScreenConfig::zoomFactor());
    m_pixelGridZoom = ZoomPerScreenConfig::pixelGridZoom();
    m_slideDuration = std::chrono::milliseconds(ZoomPerScreenConfig::slideDuration());

    const Qt::KeyboardModifiers pointerAxisModifiers = stringToKeyboardModifiers(ZoomPerScreenConfig::pointerAxisGestureModifiers());
    if (m_axisModifiers != pointerAxisModifiers) {
        m_zoomInAxisAction.reset();
        m_zoomOutAxisAction.reset();
        m_axisModifiers = pointerAxisModifiers;

        if (pointerAxisModifiers) {
            m_zoomInAxisAction = std::make_unique<QAction>();
            connect(m_zoomInAxisAction.get(), &QAction::triggered, this, &ZoomPerScreenEffect::zoomIn);
            effects->registerAxisShortcut(pointerAxisModifiers, PointerAxisUp, m_zoomInAxisAction.get());

            m_zoomOutAxisAction = std::make_unique<QAction>();
            connect(m_zoomOutAxisAction.get(), &QAction::triggered, this, &ZoomPerScreenEffect::zoomOut);
            effects->registerAxisShortcut(pointerAxisModifiers, PointerAxisDown, m_zoomOutAxisAction.get());
        }
    }

    const bool usePatternUpscaler = ZoomPerScreenConfig::usePatternUpscaler();
    if (usePatternUpscaler != m_usePatternUpscaler) {
        m_usePatternUpscaler = usePatternUpscaler;
        repaintZoomedScreens();
    }

    const float sharpness = std::clamp(ZoomPerScreenConfig::sharpness(), 0.0, 3.0);
    if (sharpness != m_sharpness) {
        m_sharpness = sharpness;
        repaintZoomedScreens();
    }
}

LogicalOutput *ZoomPerScreenEffect::screenUnderPointer() const
{
    return effects->screenAt(effects->cursorPos().toPoint());
}

ZoomPerScreenEffect::ViewState ZoomPerScreenEffect::shown(const RectF &g, const ScreenZoom &z) const
{
    if (z.progress >= 1.0) {
        return ViewState{z.zoom, z.center};
    }
    ViewState s;
    s.zoom = slideZoom(z.from.zoom, z.zoom, z.progress);
    // Mid-slide the view can be wider than at the target; keep it in bounds.
    s.center.setX(clampAxis(slideAxis(z.from.center.x(), z.center.x(), z.progress), g.width() / s.zoom, g.left(), g.left() + g.width()));
    s.center.setY(clampAxis(slideAxis(z.from.center.y(), z.center.y(), z.progress), g.height() / s.zoom, g.top(), g.top() + g.height()));
    return s;
}

RectF ZoomPerScreenEffect::spanGeometry() const
{
    return RectF(effects->virtualScreenGeometry());
}

void ZoomPerScreenEffect::keepPointerOnGlass(ScreenZoom &z, const RectF &g, const QPointF &pointer) const
{
    // With screens of different sizes, or not lined up, parts of the canvas
    // fall on no screen. If the pointer would be drawn in one of those gaps,
    // push the view just enough to draw it on its own screen instead. When
    // the screens fill the canvas this never acts.
    const QPointF onGlass = (pointer - z.center) * z.zoom + g.center();
    const auto screens = effects->screens();
    for (LogicalOutput *screen : screens) {
        if (screen->geometryF().contains(onGlass)) {
            return;
        }
    }
    LogicalOutput *own = effects->screenAt(pointer.toPoint());
    if (!own) {
        return;
    }
    const RectF s = own->geometryF();
    z.center.setX(clampAxis(pushAxisOnGlass(z.center.x(), pointer.x(), z.zoom, g.center().x(), s.left(), s.left() + s.width()),
                            g.width() / z.zoom, g.left(), g.left() + g.width()));
    z.center.setY(clampAxis(pushAxisOnGlass(z.center.y(), pointer.y(), z.zoom, g.center().y(), s.top(), s.top() + s.height()),
                            g.height() / z.zoom, g.top(), g.top() + g.height()));
}

void ZoomPerScreenEffect::setZoom(LogicalOutput *screen, double zoom, bool animate)
{
    if (!screen) {
        return;
    }
    zoom = std::clamp(zoom, 1.0, 100.0);
    const RectF g = screen->geometryF();

    auto it = m_screens.find(screen);
    if (it == m_screens.end()) {
        if (zoom == 1.0) {
            return;
        }
        ScreenZoom z;
        z.from = ViewState{1.0, g.center()};
        it = m_screens.emplace(screen, std::move(z)).first;
        updateMouseTracking();
    } else {
        it->second.from = shown(g, it->second);
    }

    ScreenZoom &z = it->second;
    if (z.zoom == 1.0 && zoom > 1.0) {
        // Turning zoom on (or back on mid-slide out): the one time the view
        // jumps to the pointer. A screen the pointer isn't on starts centred.
        const QPointF pointer = effects->cursorPos();
        z.center = g.contains(pointer) ? pointer : g.center();
    }
    z.zoom = zoom;
    if (zoom == 1.0) {
        z.center = g.center();
    }
    z.center.setX(clampAxis(z.center.x(), g.width() / zoom, g.left(), g.left() + g.width()));
    z.center.setY(clampAxis(z.center.y(), g.height() / zoom, g.top(), g.top() + g.height()));
    z.progress = animate && m_slideDuration.count() > 0 ? 0.0 : 1.0;
    z.clock.reset();

    effects->addRepaint(screen->geometry());
}

double ZoomPerScreenEffect::zoomOf(LogicalOutput *screen) const
{
    auto it = m_screens.find(screen);
    return it == m_screens.end() ? 1.0 : it->second.zoom;
}

double ZoomPerScreenEffect::currentZoom() const
{
    if (m_bothScreens) {
        return m_span ? m_span->zoom : 1.0;
    }
    return zoomOf(screenUnderPointer());
}

void ZoomPerScreenEffect::setSpanZoom(double zoom, bool animate)
{
    zoom = std::clamp(zoom, 1.0, 100.0);
    const RectF g = spanGeometry();

    if (!m_span) {
        if (zoom == 1.0) {
            return;
        }
        m_span.emplace();
        m_span->center = g.center();
        m_span->from = ViewState{1.0, g.center()};
        // Textures the screens painted for an earlier zoom are stale.
        ++m_spanGeneration;
        updateMouseTracking();
    } else {
        m_span->from = shown(g, *m_span);
    }

    // All screens are one canvas here, and its centre is usually a bezel, so
    // instead of centring on the pointer, keep the point under the pointer
    // where it is on the glass.
    ScreenZoom &z = *m_span;
    const QPointF pointer = effects->cursorPos();
    z.center.setX(anchorAxis(z.center.x(), pointer.x(), z.zoom, zoom));
    z.center.setY(anchorAxis(z.center.y(), pointer.y(), z.zoom, zoom));
    z.zoom = zoom;
    z.center.setX(clampAxis(z.center.x(), g.width() / zoom, g.left(), g.left() + g.width()));
    z.center.setY(clampAxis(z.center.y(), g.height() / zoom, g.top(), g.top() + g.height()));
    keepPointerOnGlass(z, g, pointer);
    z.progress = animate && m_slideDuration.count() > 0 ? 0.0 : 1.0;
    z.clock.reset();

    effects->addRepaintFull();
}

void ZoomPerScreenEffect::setZoomHere(double zoom, bool animate)
{
    if (m_bothScreens) {
        setSpanZoom(zoom, animate);
    } else {
        setZoom(screenUnderPointer(), zoom, animate);
    }
}

void ZoomPerScreenEffect::zoomIn()
{
    setZoomHere(currentZoom() * m_zoomFactor, true);
}

void ZoomPerScreenEffect::zoomOut()
{
    double target = currentZoom() / m_zoomFactor;
    if (target < 1.01) {
        target = 1.0;
    }
    setZoomHere(target, true);
}

void ZoomPerScreenEffect::actualSize()
{
    setZoomHere(1.0, true);
}

void ZoomPerScreenEffect::toggleBothScreens()
{
    // Switch in place, keeping the zoom level: per screen, the screen under
    // the pointer carries it and the others go to 1x; all screens, the
    // whole desktop takes it on as one canvas.
    const double zoom = currentZoom();
    if (m_bothScreens) {
        m_span.reset();
        m_bothScreens = false;
        effects->addRepaintFull();
        setZoom(screenUnderPointer(), zoom, false);
    } else {
        repaintZoomedScreens();
        m_screens.clear();
        m_bothScreens = true;
        setSpanZoom(zoom, false);
    }
    updateMouseTracking();
}

void ZoomPerScreenEffect::realtimeZoom(double delta)
{
    const double current = currentZoom();
    // For the change speed to feel roughly linear, increase the delta at
    // higher zoom levels.
    setZoomHere(current + delta * current / 2, false);
}

void ZoomPerScreenEffect::prePaintScreen(ScreenPrePaintData &data)
{
    // The per-screen and all-screens views are never both in use.
    ScreenZoom *z = nullptr;
    auto it = m_screens.find(data.screen);
    if (m_span) {
        z = &*m_span;
    } else if (it != m_screens.end()) {
        z = &it->second;
    }

    if (z) {
        if (z->progress < 1.0) {
            // The all-screens clock is ticked by every screen; their
            // timestamps interleave, so never step backwards.
            const auto dt = std::max(0ms, z->clock.tick(data.view));
            const auto duration = animationTime(m_slideDuration);
            z->progress = duration.count() > 0 ? std::min(1.0, z->progress + double(dt.count()) / duration.count()) : 1.0;
        }
        if (z->progress >= 1.0 && z->zoom == 1.0) {
            // Slid back to 1x: no longer zoomed, and this frame paints
            // untouched.
            if (m_span) {
                m_span.reset();
                // The other screens may still show the last zoomed frame.
                effects->addRepaintFull();
            } else {
                m_screens.erase(it);
            }
            updateMouseTracking();
        } else {
            data.mask |= PAINT_SCREEN_TRANSFORMED;
        }
    }

    effects->prePaintScreen(data);
}

ZoomPerScreenEffect::OffscreenData *ZoomPerScreenEffect::ensureOffscreenData(const RenderTarget &renderTarget, const RenderViewport &viewport, LogicalOutput *screen)
{
    const QSize nativeSize = viewport.deviceSize();

    OffscreenData &data = m_offscreenData[screen];
    data.viewport = viewport.renderRect();
    data.color = renderTarget.colorDescription();

    const GLenum textureFormat = renderTarget.colorDescription() == ColorDescription::sRGB ? GL_RGBA8 : GL_RGBA16F;
    if (!data.texture || data.texture->size() != nativeSize || data.texture->internalFormat() != textureFormat) {
        data.texture = GLTexture::allocate(textureFormat, nativeSize);
        if (!data.texture) {
            return nullptr;
        }
        data.texture->setFilter(GL_LINEAR);
        data.texture->setWrapMode(GL_CLAMP_TO_EDGE);
        data.framebuffer = std::make_unique<GLFramebuffer>(data.texture.get());
    }

    return &data;
}

GLShader *ZoomPerScreenEffect::shaderForZoom(double zoom)
{
    if (zoom >= m_pixelGridZoom) {
        if (!m_pixelGridShader) {
            m_pixelGridShader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture, QString(), QStringLiteral(":/effects/zoomperscreen/shaders/pixelgrid.frag"));
        }
        if (m_pixelGridShader) {
            return m_pixelGridShader.get();
        }
    }

    if (m_usePatternUpscaler) {
        if (!m_upscalerShader) {
            m_upscalerShader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture, QString(), QStringLiteral(":/effects/zoomperscreen/shaders/upscaler.frag"));
        }
        if (m_upscalerShader) {
            return m_upscalerShader.get();
        }

        // If the shader doesn't load, disable the setting so we don't keep
        // trying each repaint.
        m_usePatternUpscaler = false;
    }

    return ShaderManager::instance()->shader(ShaderTrait::MapTexture | ShaderTrait::TransformColorspace);
}

ZoomPerScreenEffect::OffscreenData *ZoomPerScreenEffect::renderOffscreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    OffscreenData *offscreenData = ensureOffscreenData(renderTarget, viewport, screen);
    if (!offscreenData) {
        EglContext::currentContext()->setFailed();
        return nullptr;
    }

    // Render the scene in an offscreen texture, to be upscaled.
    RenderTarget offscreenRenderTarget(offscreenData->framebuffer.get(), renderTarget.colorDescription());
    RenderViewport offscreenViewport(viewport.renderRect(), viewport.scale(), offscreenRenderTarget, QPoint());
    GLFramebuffer::pushFramebuffer(offscreenData->framebuffer.get());
    if (!effects->paintScreen(offscreenRenderTarget, offscreenViewport, mask, deviceRegion, screen)) {
        return nullptr;
    }
    GLFramebuffer::popFramebuffer();
    return offscreenData;
}

void ZoomPerScreenEffect::drawOffscreen(const OffscreenData &offscreen, const RenderTarget &renderTarget, const RenderViewport &viewport, const QMatrix4x4 &viewMatrix, GLShader *shader)
{
    const auto scale = viewport.scale();
    QMatrix4x4 matrix = viewMatrix;
    matrix.translate(offscreen.viewport.x() * scale, offscreen.viewport.y() * scale);

    shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, viewport.projectionMatrix() * matrix);
    shader->setUniform(GLShader::IntUniform::TextureWidth, offscreen.texture->width());
    shader->setUniform(GLShader::IntUniform::TextureHeight, offscreen.texture->height());
    shader->setColorspaceUniforms(offscreen.color, renderTarget.colorDescription(), RenderingIntent::Perceptual);

    offscreen.texture->render(offscreen.viewport.size() * scale);
}

bool ZoomPerScreenEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    auto it = m_screens.find(screen);
    if (!m_span && it == m_screens.end()) {
        // Not zoomed: paint exactly as if this effect weren't here.
        return effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }

    // Per screen, the view and its bounds are this screen's; all screens,
    // they are the whole desktop's, and this screen shows its part of it.
    const RectF g = m_span ? spanGeometry() : screen->geometryF();
    const ViewState view = shown(g, m_span ? *m_span : it->second);

    OffscreenData *offscreenData = renderOffscreen(renderTarget, viewport, mask, deviceRegion, screen);
    if (!offscreenData) {
        return false;
    }
    offscreenData->spanGeneration = m_span ? m_spanGeneration : -1;

    // Snap the translation to whole device pixels, so a still view is
    // sampled the same way every frame and does not shimmer.
    const auto scale = viewport.scale();
    const double tx = std::round(translationAxis(g.left(), g.width(), view.center.x(), view.zoom) * scale);
    const double ty = std::round(translationAxis(g.top(), g.height(), view.center.y(), view.zoom) * scale);
    QMatrix4x4 viewMatrix;
    viewMatrix.translate(tx, ty);
    viewMatrix.scale(view.zoom, view.zoom);

    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);

    GLShader *shader = shaderForZoom(view.zoom);
    ShaderManager::instance()->pushShader(shader);
    shader->setUniform("zoomLevel", view.zoom);
    shader->setUniform("sharpness", m_sharpness);

    if (m_span) {
        // Every screen's latest picture, as one canvas. A screen not yet
        // painted for this zoom is left out for the frame until it is.
        for (const auto &[other, offscreen] : m_offscreenData) {
            if (offscreen.spanGeneration == m_spanGeneration && offscreen.texture) {
                drawOffscreen(offscreen, renderTarget, viewport, viewMatrix, shader);
            }
        }
    } else {
        drawOffscreen(*offscreenData, renderTarget, viewport, viewMatrix, shader);
    }

    ShaderManager::instance()->popShader();
    return true;
}

void ZoomPerScreenEffect::postPaintScreen()
{
    if (m_span) {
        if (m_span->progress < 1.0) {
            effects->addRepaintFull();
        } else {
            m_span->clock.reset();
        }
    }
    for (auto &[screen, z] : m_screens) {
        if (z.progress < 1.0) {
            effects->addRepaint(screen->geometry());
        } else {
            z.clock.reset();
        }
    }
    effects->postPaintScreen();
}

void ZoomPerScreenEffect::updateMouseTracking()
{
    // KWin tracks this connection; hold it only while something is zoomed.
    const bool zoomed = m_span || !m_screens.empty();
    if (zoomed == m_trackingMouse) {
        return;
    }
    m_trackingMouse = zoomed;
    if (m_trackingMouse) {
        connect(effects, &EffectsHandler::mouseChanged, this, &ZoomPerScreenEffect::slotMouseChanged);
    } else {
        disconnect(effects, &EffectsHandler::mouseChanged, this, &ZoomPerScreenEffect::slotMouseChanged);
    }
}

void ZoomPerScreenEffect::slotMouseChanged(const QPointF &pos, const QPointF &old)
{
    if (pos == old) {
        return;
    }

    if (m_span) {
        // One canvas: edge-push against the view over the whole desktop.
        ScreenZoom &z = *m_span;
        const RectF g = spanGeometry();
        const double w = g.width() / z.zoom;
        const double h = g.height() / z.zoom;
        z.center.setX(clampAxis(pushAxis(z.center.x(), pos.x(), w), w, g.left(), g.left() + g.width()));
        z.center.setY(clampAxis(pushAxis(z.center.y(), pos.y(), h), h, g.top(), g.top() + g.height()));
        keepPointerOnGlass(z, g, pos);
        // The pointer can show on any screen; they are all zoomed.
        effects->addRepaintFull();
        return;
    }

    if (m_screens.empty()) {
        return;
    }

    // Edge-push, on the screen the pointer is on, if that screen is zoomed.
    LogicalOutput *screen = effects->screenAt(pos.toPoint());
    if (auto it = m_screens.find(screen); it != m_screens.end() && screen->geometryF().contains(pos)) {
        ScreenZoom &z = it->second;
        const RectF g = screen->geometryF();
        const double w = g.width() / z.zoom;
        const double h = g.height() / z.zoom;
        z.center.setX(clampAxis(pushAxis(z.center.x(), pos.x(), w), w, g.left(), g.left() + g.width()));
        z.center.setY(clampAxis(pushAxis(z.center.y(), pos.y(), h), h, g.top(), g.top() + g.height()));
    }

    // A zoomed screen shows a transformed copy of itself, so the small
    // damage KWin records for the pointer sprite isn't where it appears.
    // Repaint whole the zoomed screens the sprite was or is on.
    const double reach = 128; // larger than any cursor sprite
    repaintZoomedScreensTouching(RectF(old.x() - reach, old.y() - reach, 2 * reach, 2 * reach));
    repaintZoomedScreensTouching(RectF(pos.x() - reach, pos.y() - reach, 2 * reach, 2 * reach));
}

void ZoomPerScreenEffect::slotWindowAdded(EffectWindow *w)
{
    connect(w, &EffectWindow::windowDamaged, this, &ZoomPerScreenEffect::slotWindowDamaged);
}

void ZoomPerScreenEffect::slotWindowDamaged(EffectWindow *w)
{
    if (m_span) {
        // One canvas: any screen may be showing this window.
        effects->addRepaintFull();
        return;
    }
    // Same reason as the pointer: a change on a zoomed screen appears
    // transformed, so repaint that screen whole. A window on an unzoomed
    // screen (a video, say) costs the zoomed screens nothing.
    repaintZoomedScreensTouching(w->expandedGeometry());
}

void ZoomPerScreenEffect::repaintZoomedScreens()
{
    for (const auto &[screen, z] : m_screens) {
        effects->addRepaint(screen->geometry());
    }
}

void ZoomPerScreenEffect::repaintZoomedScreensTouching(const RectF &area)
{
    for (const auto &[screen, z] : m_screens) {
        if (screen->geometryF().intersects(area)) {
            effects->addRepaint(screen->geometry());
        }
    }
}

void ZoomPerScreenEffect::slotScreenRemoved(LogicalOutput *screen)
{
    m_screens.erase(screen);
    updateMouseTracking();
    if (auto it = m_offscreenData.find(screen); it != m_offscreenData.end()) {
        effects->makeOpenGLContextCurrent();
        m_offscreenData.erase(it);
    }
}

bool ZoomPerScreenEffect::isActive() const
{
    return m_span || !m_screens.empty();
}

int ZoomPerScreenEffect::requestedEffectChainPosition() const
{
    return 10;
}

} // namespace KWin

#include "moc_zoom.cpp"
