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
    KGlobalAccel::setGlobalShortcut(a, QList<QKeySequence>{{Qt::META | Qt::Key_Plus}, {Qt::META | Qt::Key_Equal}});
    QAction *zoomInAction = a;

    a = KStandardActions::zoomOut(this, &ZoomPerScreenEffect::zoomOut, this);
    KGlobalAccel::setGlobalShortcut(a, QKeySequence(Qt::META | Qt::Key_Minus));
    QAction *zoomOutAction = a;

    KGlobalAccel::setInverseShortcutActions(zoomInAction, zoomOutAction);

    a = KStandardActions::actualSize(this, &ZoomPerScreenEffect::actualSize, this);
    KGlobalAccel::setGlobalShortcut(a, QKeySequence(Qt::META | Qt::Key_0));

    m_touchpadAction = std::make_unique<QAction>();
    connect(m_touchpadAction.get(), &QAction::triggered, this, [this]() {
        LogicalOutput *screen = screenUnderPointer();
        if (auto it = m_screens.find(screen); it != m_screens.end() && it->second.zoom < 1.15) {
            setZoom(screen, 1.0, true);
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
}

LogicalOutput *ZoomPerScreenEffect::screenUnderPointer() const
{
    return effects->screenAt(effects->cursorPos().toPoint());
}

ZoomPerScreenEffect::ViewState ZoomPerScreenEffect::shown(LogicalOutput *screen, const ScreenZoom &z) const
{
    if (z.progress >= 1.0) {
        return ViewState{z.zoom, z.center};
    }
    const RectF g = screen->geometryF();
    ViewState s;
    s.zoom = slideZoom(z.from.zoom, z.zoom, z.progress);
    // Mid-slide the view can be wider than at the target; keep it on the screen.
    s.center.setX(clampAxis(slideAxis(z.from.center.x(), z.center.x(), z.progress), g.width() / s.zoom, g.left(), g.left() + g.width()));
    s.center.setY(clampAxis(slideAxis(z.from.center.y(), z.center.y(), z.progress), g.height() / s.zoom, g.top(), g.top() + g.height()));
    return s;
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
        it->second.from = shown(screen, it->second);
    }

    ScreenZoom &z = it->second;
    if (z.zoom == 1.0 && zoom > 1.0) {
        // Turning zoom on (or back on mid-slide out): the one time the view
        // jumps to the pointer.
        z.center = effects->cursorPos();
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

void ZoomPerScreenEffect::zoomIn()
{
    LogicalOutput *screen = screenUnderPointer();
    auto it = m_screens.find(screen);
    const double current = it == m_screens.end() ? 1.0 : it->second.zoom;
    setZoom(screen, current * m_zoomFactor, true);
}

void ZoomPerScreenEffect::zoomOut()
{
    LogicalOutput *screen = screenUnderPointer();
    auto it = m_screens.find(screen);
    if (it == m_screens.end()) {
        return;
    }
    double target = it->second.zoom / m_zoomFactor;
    if (target < 1.01) {
        target = 1.0;
    }
    setZoom(screen, target, true);
}

void ZoomPerScreenEffect::actualSize()
{
    setZoom(screenUnderPointer(), 1.0, true);
}

void ZoomPerScreenEffect::realtimeZoom(double delta)
{
    LogicalOutput *screen = screenUnderPointer();
    auto it = m_screens.find(screen);
    const double current = it == m_screens.end() ? 1.0 : it->second.zoom;
    // For the change speed to feel roughly linear, increase the delta at
    // higher zoom levels.
    setZoom(screen, current + delta * current / 2, false);
}

void ZoomPerScreenEffect::prePaintScreen(ScreenPrePaintData &data)
{
    auto it = m_screens.find(data.screen);
    if (it != m_screens.end()) {
        ScreenZoom &z = it->second;
        if (z.progress < 1.0) {
            const auto dt = z.clock.tick(data.view);
            const auto duration = animationTime(m_slideDuration);
            z.progress = duration.count() > 0 ? std::min(1.0, z.progress + double(dt.count()) / duration.count()) : 1.0;
        }
        if (z.progress >= 1.0 && z.zoom == 1.0) {
            // Slid back to 1x: this screen is no longer zoomed, and this
            // frame paints it untouched.
            m_screens.erase(it);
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

bool ZoomPerScreenEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    auto it = m_screens.find(screen);
    if (it == m_screens.end()) {
        // Not zoomed: paint exactly as if this effect weren't here.
        return effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }
    const ViewState view = shown(screen, it->second);

    OffscreenData *offscreenData = ensureOffscreenData(renderTarget, viewport, screen);
    if (!offscreenData) {
        EglContext::currentContext()->setFailed();
        return false;
    }

    // Render the scene in an offscreen texture and then upscale it.
    RenderTarget offscreenRenderTarget(offscreenData->framebuffer.get(), renderTarget.colorDescription());
    RenderViewport offscreenViewport(viewport.renderRect(), viewport.scale(), offscreenRenderTarget, QPoint());
    GLFramebuffer::pushFramebuffer(offscreenData->framebuffer.get());
    if (!effects->paintScreen(offscreenRenderTarget, offscreenViewport, mask, deviceRegion, screen)) {
        return false;
    }
    GLFramebuffer::popFramebuffer();

    const auto scale = viewport.scale();
    const RectF g = screen->geometryF();

    // Snap the translation to whole device pixels, so a still view is
    // sampled the same way every frame and does not shimmer.
    const double tx = std::round(translationAxis(g.left(), g.width(), view.center.x(), view.zoom) * scale);
    const double ty = std::round(translationAxis(g.top(), g.height(), view.center.y(), view.zoom) * scale);

    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);

    GLShader *shader = shaderForZoom(view.zoom);
    ShaderManager::instance()->pushShader(shader);
    shader->setUniform("zoomLevel", view.zoom);

    QMatrix4x4 matrix;
    matrix.translate(tx, ty);
    matrix.scale(view.zoom, view.zoom);
    matrix.translate(offscreenData->viewport.x() * scale, offscreenData->viewport.y() * scale);

    shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, viewport.projectionMatrix() * matrix);
    shader->setUniform(GLShader::IntUniform::TextureWidth, offscreenData->texture->width());
    shader->setUniform(GLShader::IntUniform::TextureHeight, offscreenData->texture->height());
    shader->setColorspaceUniforms(offscreenData->color, renderTarget.colorDescription(), RenderingIntent::Perceptual);

    offscreenData->texture->render(offscreenData->viewport.size() * scale);

    ShaderManager::instance()->popShader();
    return true;
}

void ZoomPerScreenEffect::postPaintScreen()
{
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
    if (m_screens.empty() == !m_trackingMouse) {
        return;
    }
    m_trackingMouse = !m_screens.empty();
    if (m_trackingMouse) {
        connect(effects, &EffectsHandler::mouseChanged, this, &ZoomPerScreenEffect::slotMouseChanged);
    } else {
        disconnect(effects, &EffectsHandler::mouseChanged, this, &ZoomPerScreenEffect::slotMouseChanged);
    }
}

void ZoomPerScreenEffect::slotMouseChanged(const QPointF &pos, const QPointF &old)
{
    if (m_screens.empty() || pos == old) {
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
    return !m_screens.empty();
}

int ZoomPerScreenEffect::requestedEffectChainPosition() const
{
    return 10;
}

} // namespace KWin

#include "moc_zoom.cpp"
