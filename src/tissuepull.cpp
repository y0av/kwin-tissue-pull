#include "tissuepull.h"

#include "core/colorspace.h"
#include "core/output.h"
#include "core/pixelgrid.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "opengl/eglcontext.h"
#include "opengl/glframebuffer.h"
#include "opengl/glshader.h"
#include "opengl/glshadermanager.h"
#include "opengl/gltexture.h"

#include <KConfigGroup>
#include <QMatrix4x4>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace std::chrono_literals;

namespace KWin
{

// World space is logical pixels: x right, y down, z toward the viewer. The desktop is z = 0.

static const char s_clothVertex[] = R"GLSL(
precision highp int;
uniform sampler2D uPos; // xyz, compression * cos(2 phi)
uniform sampler2D uNrm; // normal, compression * sin(2 phi)
uniform int uGridX;
uniform int uGridY;
uniform int uSub;
uniform int uRW;
uniform mat4 uMVP;
uniform float uScale;
uniform vec3 uCam;
uniform int uMode; // 0 cloth, 1 shadow
uniform vec2 uShOff;
uniform vec2 uShK;
uniform vec2 uWinSize;
uniform vec2 uHoleC;
uniform float uPipe;
uniform vec2 uPinchRest;
out vec3 vW;
out vec3 vN;
out vec2 vUV;
out vec2 vC;
out vec2 vRest;
out float vShA;
vec4 cr(float f) {
    float f2 = f * f, f3 = f2 * f;
    return vec4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}
void main() {
    int iu = gl_VertexID % uRW, iv = gl_VertexID / uRW;
    vec2 g = vec2(float(iu), float(iv)) / float(uSub);
    vec2 i0 = floor(g), f = g - i0;
    vec4 wx = cr(f.x), wy = cr(f.y);
    vec4 a = vec4(0.0), b = vec4(0.0);
    for (int j = 0; j < 4; j++) {
        int y = clamp(int(i0.y) + j - 1, 0, uGridY - 1);
        vec4 ra = vec4(0.0), rb = vec4(0.0);
        for (int i = 0; i < 4; i++) {
            int x = clamp(int(i0.x) + i - 1, 0, uGridX - 1);
            ra += texelFetch(uPos, ivec2(x, y), 0) * wx[i];
            rb += texelFetch(uNrm, ivec2(x, y), 0) * wx[i];
        }
        a += ra * wy[j];
        b += rb * wy[j];
    }
    vec3 p = a.xyz;
    // elsewhere a dip below the desktop is bicubic overshoot
    if (length(p.xy - uHoleC) > uPipe + 3.0) {
        p.z = max(p.z, 0.0);
    }
    vW = p;
    vN = b.xyz;
    vUV = g / vec2(float(uGridX - 1), float(uGridY - 1));
    vC = vec2(a.w, b.w);
    vRest = vUV * uWinSize;
    if (uMode == 1) {
        vec2 s = p.xy + uShOff + max(p.z, 0.0) * uShK;
        vShA = p.z < -0.5 ? 0.0 : 1.0 - 0.7 * smoothstep(0.0, 420.0, p.z);
        gl_Position = uMVP * vec4(s * uScale, 0.0, 1.0);
        return;
    }
    vShA = 1.0;
    float w = (uCam.z - p.z) / uCam.z;
    vec2 sc = uCam.xy + (p.xy - uCam.xy) / w;
    vec4 clip = uMVP * vec4(sc * uScale, 0.0, 1.0);
    // flat layers on top of each other: cloth nearer the pinch wins
    float bias = 0.004 * length(vRest - uPinchRest);
    float zn = clamp((uCam.z - p.z + bias) / (uCam.z + 4000.0), 0.0, 1.0) * 2.0 - 1.0;
    gl_Position = vec4(clip.xy * w, zn * w, w);
}
)GLSL";

static const char s_clothFragment[] = R"GLSL(
#include "colormanagement.glsl"
precision highp int;
uniform sampler2D uTex;
uniform sampler2D uMask;
uniform int uUseMask;
uniform int uMode;
uniform vec3 uCam;
uniform vec2 uHole;
uniform float uHoleR;
uniform float uOpen;
uniform float uLight;
uniform float uSheen;
uniform float uCrumple;
uniform float uCrease;
uniform float uBack;
in vec3 vW;
in vec3 vN;
in vec2 vUV;
in vec2 vC;
in vec2 vRest;
in float vShA;
out vec4 fragColor;
const float PI = 3.14159265;
const float LAMBDA = 9.0;
vec2 hash2(vec2 p) {
    p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
    return -1.0 + 2.0 * fract(sin(p) * 43758.5453);
}
float gnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p), u = f * f * (3.0 - 2.0 * f);
    return mix(mix(dot(hash2(i), f), dot(hash2(i + vec2(1.0, 0.0)), f - vec2(1.0, 0.0)), u.x),
               mix(dot(hash2(i + vec2(0.0, 1.0)), f - vec2(0.0, 1.0)), dot(hash2(i + vec2(1.0, 1.0)), f - vec2(1.0, 1.0)), u.x), u.y);
}
float ridge(vec2 p) { return 1.0 - abs(gnoise(p)) * 2.0; }
float creaseAt(vec2 x, float ang, float seed) {
    float c = cos(ang), s = sin(ang);
    vec2 y = vec2(c * x.x + s * x.y, -s * x.x + c * x.y);
    vec2 q = vec2(y.x / LAMBDA, y.y / (LAMBDA * 3.2)) + seed;
    q.x += 0.6 * gnoise(q * 0.35 + 3.1);
    return ridge(q) * 0.7 + ridge(q * 2.13 + 5.3) * 0.3;
}
float crumple(vec2 x, float phi) {
    float b = phi / (PI / 6.0), i0 = floor(b), f = b - i0;
    float k0 = mod(i0, 6.0), k1 = mod(i0 + 1.0, 6.0);
    return mix(creaseAt(x, k0 * PI / 6.0, k0 * 17.3), creaseAt(x, k1 * PI / 6.0, k1 * 17.3), smoothstep(0.0, 1.0, f));
}
vec4 windowColor() {
    vec2 uv = vec2(vUV.x, 1.0 - vUV.y); // captured textures are stored bottom-up
    vec4 c = texture(uTex, uv);
    if (uUseMask == 1) {
        // opaque screen copy, cut to the window's own shape
        float a = clamp(texture(uMask, uv).a * 4.0, 0.0, 1.0);
        c = vec4(c.rgb * a, a);
    }
    return c;
}
void main() {
    vec4 tx = windowColor();
    if (uMode == 1) {
        fragColor = vec4(0.0, 0.0, 0.0, tx.a * vShA);
        return;
    }
    if (tx.a < 0.003) {
        discard;
    }
    // below the desktop: visible only through the hole
    float below = 1.0, belowA = 1.0;
    if (vW.z < -0.75) {
        float s = uCam.z / (uCam.z - vW.z);
        vec2 q = uCam.xy + (vW.xy - uCam.xy) * s;
        if (length(q - uHole) > uHoleR) {
            discard;
        }
        below = exp(vW.z / max(uHoleR * 1.2, 1.0)) * uOpen;
        belowA = uOpen;
    }
    vec3 n = normalize(vN + vec3(0.0, 0.0, 1e-5));
    bool front = gl_FrontFacing;
    if (!front) {
        n = -n;
    }
    float c = length(vC);
    float phi = 0.5 * atan(vC.y, vC.x + 1e-9);
    if (phi < 0.0) {
        phi += PI;
    }
    float aa = 1.0 - smoothstep(LAMBDA * 0.18, LAMBDA * 0.45, length(fwidth(vRest)));
    float h = crumple(vRest, phi) * smoothstep(0.08, 0.35, c) * uCrumple * 1.4 * aa;
    vec3 dpdx = dFdx(vW), dpdy = dFdy(vW);
    float dhx = dFdx(h), dhy = dFdy(h);
    vec3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    vec3 grad = sign(det) * (dhx * r1 + dhy * r2);
    vec3 nb = abs(det) * n - grad;
    if (dot(nb, nb) > 1e-12) {
        n = normalize(nb);
    }
    // relative to a flat window, so the window at rest is unchanged
    const vec3 L = vec3(-0.4447, -0.6423, 0.6243);
    vec3 V = normalize(uCam - vW);
    float sh = (0.42 + 0.58 * max(dot(n, L), 0.0)) / (0.42 + 0.58 * L.z);
    sh = mix(1.0, sh, uLight);
    vec3 H = normalize(L + V);
    float sp = max(pow(max(dot(n, H), 0.0), 28.0) - pow(max(H.z, 0.0), 28.0), 0.0) * uSheen;
    float ao = 1.0 - uCrease * 0.55 * smoothstep(0.05, 0.5, c);
    vec3 base = tx.rgb;
    if (!front) {
        float lum = dot(base, vec3(0.3, 0.59, 0.11));
        base = mix(base, (vec3(0.80, 0.79, 0.77) + 0.18 * lum) * tx.a, uBack);
    }
    vec4 enc = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(vec4(base, tx.a)));
    vec3 col = enc.rgb * sh * ao + vec3(sp * 0.6) * enc.a;
    fragColor = vec4(col * below, enc.a * belowA);
}
)GLSL";

// uRect in device pixels; vT runs 0..1 top-down
static const char s_quadVertex[] = R"GLSL(
uniform mat4 uMVP;
uniform vec4 uRect;
out vec2 vT;
out vec2 vPx;
void main() {
    vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    vT = c;
    vPx = uRect.xy + c * uRect.zw;
    gl_Position = uMVP * vec4(vPx, 0.0, 1.0);
}
)GLSL";

static const char s_holeFragment[] = R"GLSL(
#include "colormanagement.glsl"
uniform vec2 uC;
uniform float uHoleR;
uniform float uAlpha;
in vec2 vT;
in vec2 vPx;
out vec4 fragColor;
void main() {
    vec2 d = (vPx - uC) / max(uHoleR, 0.5);
    float r = length(d);
    float inside = 1.0 - smoothstep(0.93, 1.0, r);
    float wall = smoothstep(0.45, 0.98, r) * clamp(dot(d / max(r, 1e-4), vec2(0.57, 0.82)), 0.0, 1.0);
    vec3 col = vec3(0.012, 0.012, 0.02) + vec3(0.11, 0.12, 0.15) * wall;
    vec4 enc = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(vec4(col, 1.0)));
    float lip = step(1.0, r) * (1.0 - smoothstep(1.0, 1.6, r)) * 0.45;
    float a = inside + lip * (1.0 - inside);
    fragColor = vec4(enc.rgb * inside, a) * uAlpha;
}
)GLSL";

static const char s_copyFragment[] = R"GLSL(
precision highp int;
uniform sampler2D uSrc;
uniform vec2 uUVScale;
uniform int uShadow;
uniform float uAlpha;
in vec2 vT;
in vec2 vPx;
out vec4 fragColor;
void main() {
    vec4 c = texture(uSrc, vec2(vT.x, 1.0 - vT.y) * uUVScale);
    fragColor = uShadow == 1 ? vec4(0.0, 0.0, 0.0, c.a * uAlpha) : c;
}
)GLSL";

static const char s_blurVertex[] = R"GLSL(
out vec2 vUV;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

static const char s_blurFragment[] = R"GLSL(
uniform sampler2D uSrc;
uniform vec2 uDir;
uniform vec2 uUVScale;
uniform vec2 uUVMax;
in vec2 vUV;
out vec4 fragColor;
void main() {
    float w[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    vec2 uv = vUV * uUVScale;
    vec4 s = texture(uSrc, uv) * w[0];
    for (int i = 1; i < 5; i++) {
        vec2 off = uDir * float(i) * 1.5;
        s += (texture(uSrc, min(uv + off, uUVMax)) + texture(uSrc, max(uv - off, vec2(0.0)))) * w[i];
    }
    fragColor = s;
}
)GLSL";

static double smooth(double a, double b, double x)
{
    const double t = std::clamp((x - a) / ((b - a) == 0.0 ? 1e-6 : (b - a)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

TissuePullEffect::TissuePullEffect()
{
    reconfigure(ReconfigureAll);
    connect(effects, &EffectsHandler::windowAdded, this, &TissuePullEffect::watchWindow);
    connect(effects, &EffectsHandler::windowDeleted, this, &TissuePullEffect::forget);
    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        watchWindow(w);
    }
}

TissuePullEffect::~TissuePullEffect()
{
    makeContextCurrent();
    m_anims.clear();
    m_cache.clear();
    m_cloth = {};
    m_shadow[0] = {};
    m_shadow[1] = {};
    m_clothShader.reset();
    m_holeShader.reset();
    m_blurShader.reset();
    m_copyShader.reset();
    if (m_vao) {
        glDeleteVertexArrays(1, &m_vao);
    }
    if (m_indexBuffer) {
        glDeleteBuffers(1, &m_indexBuffer);
    }
    const GLuint textures[] = {m_posTex, m_nrmTex};
    if (m_posTex) {
        glDeleteTextures(2, textures);
    }
}

bool TissuePullEffect::supported()
{
    return effects->isOpenGLCompositing() && effects->animationsSupported();
}

void TissuePullEffect::makeContextCurrent()
{
    if (!EglContext::currentContext() && effects->openglContext()) {
        (void)effects->openglContext()->makeCurrent();
    }
}

void TissuePullEffect::reconfigure(ReconfigureFlags)
{
    const KConfigGroup cg = effects->config()->group(QStringLiteral("Effect-tissuepull"));
    auto value = [&cg](const char *key) {
        const tissuepull::Setting &setting = *tissuepull::findSetting(key);
        return tissuepull::clampSetting(setting, cg.readEntry(key, setting.defaultValue));
    };
    Params p;
    p.duration = animationTime(std::chrono::milliseconds(std::lround(value("Duration"))));
    p.restoreRatio = value("RestoreRatio");
    tissuepull::SimParams &s = p.sim;
    s.inset = value("PinchInset");
    s.pinch = value("PinchSize");
    s.lift = value("Lift");
    s.tent = value("TentWidth");
    s.accel = value("Acceleration");
    s.hole = value("HoleSize");
    s.slack = value("Slack");
    s.maxSheet = value("MaxSheetSize");
    s.res = int(std::lround(value("Resolution")));
    s.frames = int(std::lround(value("SimFrames")));
    s.steps = int(std::lround(value("Substeps")));
    s.bend = value("Bend");
    s.gravity = value("Gravity");
    s.grip = value("Grip");
    s.drag = value("Drag");
    p.persp = value("Perspective");
    p.light = value("Light");
    p.sheen = value("Sheen");
    p.crumple = value("Crumple");
    p.crease = value("Crease");
    p.back = value("BackSide");
    p.shadow = value("Shadow");
    p.holeDark = value("HoleDark");
    p.smooth = int(std::lround(value("Subdivision")));
    m_params = p;
    m_generation++;
}

void TissuePullEffect::watchWindow(EffectWindow *w)
{
    connect(w, &EffectWindow::minimizedChanged, this, [this, w]() {
        start(w, w->isMinimized());
    });
}

void TissuePullEffect::forget(EffectWindow *w)
{
    makeContextCurrent();
    if (auto it = m_anims.find(w); it != m_anims.end()) {
        QObject::disconnect(it->second.damagedConnection);
        m_anims.erase(it);
    }
    m_cache.erase(w);
    std::erase(m_cacheOrder, w);
}

QPointF TissuePullEffect::targetFor(EffectWindow *w) const
{
    const RectF icon = w->iconGeometry();
    if (icon.isValid()) {
        return icon.center();
    }
    // no taskbar entry: aim at the cursor, or below the window's screen
    const QPointF cursor = effects->cursorPos();
    if (!w->frameGeometry().contains(cursor)) {
        return cursor;
    }
    const RectF area = effects->clientArea(ScreenArea, w);
    return QPointF(area.center().x(), area.y() + area.height());
}

std::shared_ptr<TissuePullEffect::Sim> TissuePullEffect::simFor(EffectWindow *w, const QPointF &target)
{
    const RectF geometry = w->frameGeometry();
    auto near = [](double a, double b) {
        return std::abs(a - b) < 0.5;
    };
    if (auto it = m_cache.find(w); it != m_cache.end()) {
        const Sim &s = *it->second;
        if (s.generation == m_generation && near(s.geometry.x(), geometry.x()) && near(s.geometry.y(), geometry.y())
            && near(s.geometry.width(), geometry.width()) && near(s.geometry.height(), geometry.height())
            && near(s.target.x(), target.x()) && near(s.target.y(), target.y())) {
            return it->second;
        }
    }
    auto sim = std::make_shared<Sim>();
    sim->geometry = geometry;
    sim->target = target;
    sim->generation = m_generation;
    sim->cloth = std::make_unique<tissuepull::ClothSim>(m_params.sim, geometry.x(), geometry.y(), geometry.width(), geometry.height(), target.x(), target.y());
    sim->thread = std::jthread([cloth = sim->cloth.get()](std::stop_token stop) {
        cloth->run(stop);
    });
    return sim;
}

void TissuePullEffect::start(EffectWindow *w, bool minimizing)
{
    if (effects->activeFullScreenEffect()) {
        return;
    }
    const std::chrono::milliseconds restoreDuration(std::max<qint64>(1, std::llround(m_params.duration.count() * m_params.restoreRatio)));

    auto it = m_anims.find(w);
    if (it != m_anims.end() && it->second.timeLine.running()) {
        it->second.timeLine.setDuration(minimizing ? m_params.duration : restoreDuration);
        it->second.timeLine.setDirection(minimizing ? TimeLine::Forward : TimeLine::Backward);
        effects->addRepaintFull();
        return;
    }
    if (it != m_anims.end()) {
        makeContextCurrent();
        QObject::disconnect(it->second.damagedConnection);
        m_anims.erase(it);
    }

    const QPointF target = targetFor(w);
    Anim &anim = m_anims[w];
    anim.visibleRef = EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_MINIMIZE);
    anim.timeLine = TimeLine(minimizing ? m_params.duration : restoreDuration,
                             minimizing ? TimeLine::Forward : TimeLine::Backward);
    anim.timeLine.setEasingCurve(QEasingCurve::Linear);
    anim.sim = simFor(w, target);
    const RectF screen = w->screen() ? RectF(w->screen()->geometry()) : effects->clientArea(ScreenArea, w);
    anim.camera = screen.center();
    anim.cameraHeight = std::max(1.0, screen.height());
    anim.dirty = true;
    anim.snapshotPending = true;
    anim.fromSnapshot = false;
    anim.damagedConnection = connect(w, &EffectWindow::windowDamaged, this, [this](EffectWindow *window) {
        if (auto found = m_anims.find(window); found != m_anims.end()) {
            found->second.dirty = true;
        }
    });
    effects->addRepaintFull();
}

void TissuePullEffect::prePaintScreen(ScreenPrePaintData &data)
{
    data.mask |= PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
    for (auto &[w, anim] : m_anims) {
        if (data.view) {
            anim.timeLine.advance(data.view);
        }
    }
    effects->prePaintScreen(data);
}

void TissuePullEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data)
{
    if (m_anims.contains(w)) {
        // not setTransformed(): blur switches off for transformed windows
        data.setTranslucent();
    }
    effects->prePaintWindow(view, w, data);
}

bool TissuePullEffect::capture(EffectWindow *w, Anim &anim)
{
    const qreal scale = w->screen() ? w->screen()->scale() : 1.0;
    const RectF geometry = snapToPixels(w->frameGeometry(), scale);
    const QSize size = (geometry.size() * scale).toSize();
    if (size.isEmpty()) {
        return false;
    }
    if (!anim.maskTexture || anim.maskTexture->size() != size) {
        anim.maskFramebuffer.reset();
        anim.maskTexture = GLTexture::allocate(GL_RGBA8, size);
        if (!anim.maskTexture) {
            return false;
        }
        anim.maskTexture->setFilter(GL_LINEAR);
        anim.maskTexture->setWrapMode(GL_CLAMP_TO_EDGE);
        anim.maskFramebuffer = std::make_unique<GLFramebuffer>(anim.maskTexture.get());
        if (!anim.maskFramebuffer->valid()) {
            anim.maskFramebuffer.reset();
            anim.maskTexture.reset();
            return false;
        }
    }

    RenderTarget renderTarget(anim.maskFramebuffer.get());
    RenderViewport viewport(geometry, scale, renderTarget, QPoint());
    GLFramebuffer::pushFramebuffer(anim.maskFramebuffer.get());
    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);
    WindowPaintData data;
    data.setOpacity(1.0);
    anim.capturing = true;
    const bool ok = effects->drawWindow(renderTarget, viewport, w, PAINT_WINDOW_TRANSFORMED | PAINT_WINDOW_TRANSLUCENT, Region::infinite(), data);
    anim.capturing = false;
    GLFramebuffer::popFramebuffer();
    if (!ok) {
        return false;
    }
    if (!anim.fromSnapshot) {
        anim.geometry = geometry;
        anim.textureColor = ColorDescription::sRGB;
    }
    return true;
}

bool TissuePullEffect::snapshot(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, LogicalOutput *screen, EffectWindow *w, Anim &anim)
{
    // unlike capture(), this keeps the blurred background of translucent windows
    const qreal scale = viewport.scale();
    const RectF geometry = snapToPixels(w->frameGeometry(), scale);
    const QSize size = (geometry.size() * scale).toSize();
    if (size.isEmpty() || !RectF(screen->geometry()).contains(geometry)) {
        return false;
    }
    const GLenum format = renderTarget.texture() ? renderTarget.texture()->internalFormat() : GL_RGBA8;
    std::unique_ptr<GLTexture> texture;
    std::unique_ptr<GLFramebuffer> framebuffer;
    if (anim.texture && anim.framebuffer && anim.texture->size() == size && anim.texture->internalFormat() == format) {
        framebuffer = std::move(anim.framebuffer);
        texture = std::move(anim.texture);
    } else {
        texture = GLTexture::allocate(format, size);
        if (!texture) {
            return false;
        }
        texture->setFilter(GL_LINEAR);
        texture->setWrapMode(GL_CLAMP_TO_EDGE);
        framebuffer = std::make_unique<GLFramebuffer>(texture.get());
        if (!framebuffer->valid()) {
            return false;
        }
    }

    RenderTarget target(framebuffer.get(), renderTarget.colorDescription());
    RenderViewport snapshotViewport(geometry, scale, target, QPoint());
    GLFramebuffer::pushFramebuffer(framebuffer.get());
    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);
    // leave out windows stacked above
    const QList<EffectWindow *> stack = effects->stackingOrder();
    const qsizetype index = stack.indexOf(w);
    m_snapshotHidden.assign(index < 0 ? stack.cend() : stack.cbegin() + index + 1, stack.cend());
    m_snapshotting = true;
    const bool ok = effects->paintScreen(target, snapshotViewport, mask, Region::infinite(), screen);
    m_snapshotting = false;
    m_snapshotHidden.clear();
    GLFramebuffer::popFramebuffer();
    if (!ok) {
        return false;
    }

    anim.texture = std::move(texture);
    anim.framebuffer = std::move(framebuffer);
    anim.geometry = geometry;
    anim.textureColor = renderTarget.colorDescription();
    anim.fromSnapshot = true;
    return true;
}

bool TissuePullEffect::drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data)
{
    if (m_snapshotting && std::ranges::find(m_snapshotHidden, w) != m_snapshotHidden.end()) {
        return true;
    }
    auto it = m_anims.find(w);
    if (it == m_anims.end() || it->second.capturing || m_shaderFailed || m_snapshotting) {
        return effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    Anim &anim = it->second;
    if (!anim.maskTexture) {
        return effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    // the cloth matches the window at rest; fading the real window hands its shadow over to ours
    const double fade = 1.0 - smooth(0.0, 0.1, anim.timeLine.value());
    if (fade > 0.001) {
        WindowPaintData faded = data;
        faded.multiplyOpacity(fade);
        return effects->drawWindow(renderTarget, viewport, w, mask | PAINT_WINDOW_TRANSLUCENT, deviceRegion, faded);
    }
    return true;
}

bool TissuePullEffect::ensureShaders()
{
    if (m_clothShader) {
        return true;
    }
    if (m_shaderFailed) {
        return false;
    }
    ShaderManager *manager = ShaderManager::instance();
    m_clothShader = manager->generateCustomShader(ShaderTrait::MapTexture | ShaderTrait::TransformColorspace,
                                                  QByteArray(s_clothVertex), QByteArray(s_clothFragment));
    m_holeShader = manager->generateCustomShader(ShaderTrait::UniformColor | ShaderTrait::TransformColorspace,
                                                 QByteArray(s_quadVertex), QByteArray(s_holeFragment));
    m_copyShader = manager->generateCustomShader(ShaderTrait::MapTexture, QByteArray(s_quadVertex), QByteArray(s_copyFragment));
    m_blurShader = manager->generateCustomShader(ShaderTrait::MapTexture, QByteArray(s_blurVertex), QByteArray(s_blurFragment));
    if (!m_clothShader || !m_holeShader || !m_copyShader || !m_blurShader) {
        qWarning("tissuepull: shader compilation failed, effect disabled");
        m_clothShader.reset();
        m_holeShader.reset();
        m_copyShader.reset();
        m_blurShader.reset();
        m_shaderFailed = true;
        return false;
    }
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_indexBuffer);
    GLuint textures[2];
    glGenTextures(2, textures);
    m_posTex = textures[0];
    m_nrmTex = textures[1];
    for (GLuint t : textures) {
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

bool TissuePullEffect::Target::ensure(GLenum format, const QSize &size, bool withDepth)
{
    if (texture && texture->internalFormat() == format && depth == withDepth
        && texture->width() >= size.width() && texture->height() >= size.height()) {
        return true;
    }
    QSize alloc = size;
    if (texture && texture->internalFormat() == format) {
        alloc = alloc.expandedTo(texture->size());
    }
    alloc = QSize((alloc.width() + 127) / 128 * 128, (alloc.height() + 127) / 128 * 128);
    framebuffer.reset();
    texture = GLTexture::allocate(format, alloc);
    if (!texture) {
        return false;
    }
    texture->setFilter(GL_LINEAR);
    texture->setWrapMode(GL_CLAMP_TO_EDGE);
    framebuffer = std::make_unique<GLFramebuffer>(texture.get(), withDepth ? GLFramebuffer::CombinedDepthStencil : GLFramebuffer::NoAttachment);
    depth = withDepth;
    if (!framebuffer->valid()) {
        framebuffer.reset();
        texture.reset();
        return false;
    }
    return true;
}

void TissuePullEffect::ensureIndices(int cols, int rows)
{
    const int sub = m_params.smooth;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_indexBuffer); // VAO state
    if (m_indexGrid == QSize(cols, rows) && m_indexSub == sub) {
        return;
    }
    const int RW = (cols - 1) * sub + 1, RH = (rows - 1) * sub + 1;
    std::vector<uint32_t> idx;
    idx.reserve(size_t(RW - 1) * size_t(RH - 1) * 6);
    for (int j = 0; j < RH - 1; j++) {
        for (int i = 0; i < RW - 1; i++) {
            const uint32_t a = j * RW + i;
            idx.insert(idx.end(), {a, a + RW, a + 1, a + 1, a + RW, a + RW + 1});
        }
    }
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
    m_indexGrid = QSize(cols, rows);
    m_indexSub = sub;
    m_indexCount = int(idx.size());
}

double TissuePullEffect::holeOpen(const Anim &anim) const
{
    const double ta = anim.sim->cloth->tauArrive;
    const double tau = anim.timeLine.value();
    return smooth(std::max(0.0, ta - 0.22), ta, tau) * (1.0 - smooth(0.9, 1.0, tau));
}

bool TissuePullEffect::prepareFrame(Anim &anim)
{
    const tissuepull::ClothSim &cloth = *anim.sim->cloth;
    const int F = cloth.steps();
    const int ready = cloth.ready();
    const double tau = std::clamp(anim.timeLine.value(), 0.0, 1.0);
    const double f = tau * F;
    int a = std::min(F - 1, int(std::floor(f)));
    int b = a + 1;
    double u = f - a;
    if (b >= ready) {
        if (anim.timeLine.direction() == TimeLine::Backward) {
            return false; // not simulated that far yet; the cloth is still down the hole
        }
        a = b = ready - 1;
        u = 0;
    }
    const int16_t *A = cloth.snapshot(a), *B = cloth.snapshot(b);
    const size_t n = size_t(cloth.N) * 3;
    anim.cur.resize(n);
    const float q = 1.0f / tissuepull::ClothSim::kQuant, uf = float(u);
    for (size_t i = 0; i < n; i++) {
        anim.cur[i] = (float(A[i]) + float(B[i] - A[i]) * uf) * q;
    }
    anim.unit = 1.0;
    if (cloth.shrink < 0.999) {
        const double m = 1.0 / cloth.shrink + (1.0 - 1.0 / cloth.shrink) * smooth(0.0, cloth.shrinkT, tau);
        const float px = float(cloth.pinchX), py = float(cloth.pinchY), mf = float(m);
        for (size_t i = 0; i < n; i += 3) {
            anim.cur[i] = px + (anim.cur[i] - px) * mf;
            anim.cur[i + 1] = py + (anim.cur[i + 1] - py) * mf;
            anim.cur[i + 2] *= mf;
        }
        anim.unit = cloth.shrink * m;
    }
    return true;
}

// per-point normal and compression (amount and direction, in rest space)
void TissuePullEffect::derive(Anim &anim)
{
    const tissuepull::ClothSim &cloth = *anim.sim->cloth;
    const int cols = cloth.cols, rows = cloth.rows;
    const float *pos = anim.cur.data();
    anim.d0.resize(size_t(cloth.N) * 4);
    anim.d1.resize(size_t(cloth.N) * 4);
    float *D0 = anim.d0.data(), *D1 = anim.d1.data();
    for (int j = 0; j < rows; j++) {
        const int j0 = j > 0 ? j - 1 : 0, j1 = j < rows - 1 ? j + 1 : j;
        const float sv = float(1.0 / ((j1 - j0) * cloth.hy * anim.unit));
        for (int i = 0; i < cols; i++) {
            const int i0 = i > 0 ? i - 1 : 0, i1 = i < cols - 1 ? i + 1 : i;
            const float su = float(1.0 / ((i1 - i0) * cloth.hx * anim.unit));
            const int a0 = (j * cols + i0) * 3, a1 = (j * cols + i1) * 3, b0 = (j0 * cols + i) * 3, b1 = (j1 * cols + i) * 3;
            const float ux = (pos[a1] - pos[a0]) * su, uy = (pos[a1 + 1] - pos[a0 + 1]) * su, uz = (pos[a1 + 2] - pos[a0 + 2]) * su;
            const float vx = (pos[b1] - pos[b0]) * sv, vy = (pos[b1 + 1] - pos[b0 + 1]) * sv, vz = (pos[b1 + 2] - pos[b0 + 2]) * sv;
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (nl == 0.f) {
                nl = 1.f;
            }
            const float ea = ux * ux + uy * uy + uz * uz, eb = ux * vx + uy * vy + uz * vz, ed = vx * vx + vy * vy + vz * vz;
            const float m = (ea + ed) / 2, qq = std::sqrt((ea - ed) * (ea - ed) / 4 + eb * eb), lmin = m - qq;
            const float c = std::clamp(1.f - std::sqrt(std::max(lmin, 0.f)), 0.f, 1.f);
            const float th2 = std::atan2(2 * eb, ea - ed);
            const int k = j * cols + i, k3 = k * 3, k4 = k * 4;
            D0[k4] = pos[k3];
            D0[k4 + 1] = pos[k3 + 1];
            D0[k4 + 2] = pos[k3 + 2];
            D0[k4 + 3] = -std::cos(th2) * c;
            D1[k4] = nx / nl;
            D1[k4 + 1] = ny / nl;
            D1[k4 + 2] = nz / nl;
            D1[k4 + 3] = -std::sin(th2) * c;
        }
    }
}

void TissuePullEffect::drawAnim(const RenderTarget &renderTarget, const RenderViewport &viewport, LogicalOutput *screen, Anim &anim)
{
    if (!anim.maskTexture || !anim.sim || !prepareFrame(anim)) {
        return;
    }
    const tissuepull::ClothSim &cloth = *anim.sim->cloth;
    const Params &P = m_params;
    const QVector3D cam(anim.camera.x(), anim.camera.y(), P.persp * anim.cameraHeight);
    const QVector2D shOff(0, 7), shK(0.38, 0.55);

    double x0 = std::numeric_limits<double>::max(), y0 = x0, x1 = -x0, y1 = -x0;
    for (int k = 0; k < cloth.N; k++) {
        const float x = anim.cur[k * 3], y = anim.cur[k * 3 + 1], z = anim.cur[k * 3 + 2];
        const float w = (cam.z() - z) / cam.z();
        const float sx = cam.x() + (x - cam.x()) / w, sy = cam.y() + (y - cam.y()) / w;
        const float hz = std::max(z, 0.f);
        const float hx = x + shOff.x() + hz * shK.x(), hy = y + shOff.y() + hz * shK.y();
        x0 = std::min({x0, double(sx), double(hx)});
        x1 = std::max({x1, double(sx), double(hx)});
        y0 = std::min({y0, double(sy), double(hy)});
        y1 = std::max({y1, double(sy), double(hy)});
    }
    const double margin = 64;
    const RectF output(screen->geometry());
    const QRectF bounds = QRectF(QPointF(x0 - margin, y0 - margin), QPointF(x1 + margin, y1 + margin))
                              .intersected(QRectF(output.x(), output.y(), output.width(), output.height()));
    if (bounds.isEmpty()) {
        return;
    }
    const double scale = viewport.scale();
    const int ix0 = int(std::floor(bounds.left() * scale)), iy0 = int(std::floor(bounds.top() * scale));
    const int rw = std::max(1, int(std::ceil(bounds.right() * scale)) - ix0), rh = std::max(1, int(std::ceil(bounds.bottom() * scale)) - iy0);

    derive(anim);
    const QSize grid(cloth.cols, cloth.rows);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_posTex);
    if (m_dataSize != grid) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, grid.width(), grid.height(), 0, GL_RGBA, GL_FLOAT, nullptr);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, grid.width(), grid.height(), GL_RGBA, GL_FLOAT, anim.d0.data());
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, m_nrmTex);
    if (m_dataSize != grid) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, grid.width(), grid.height(), 0, GL_RGBA, GL_FLOAT, nullptr);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, grid.width(), grid.height(), GL_RGBA, GL_FLOAT, anim.d1.data());
    m_dataSize = grid;

    GLTexture *colorTex = anim.fromSnapshot ? anim.texture.get() : anim.maskTexture.get();
    glActiveTexture(GL_TEXTURE3);
    anim.maskTexture->bind();
    glActiveTexture(GL_TEXTURE0);
    colorTex->bind();
    ensureIndices(cloth.cols, cloth.rows);

    const double open = holeOpen(anim);
    const int RW = (cloth.cols - 1) * P.smooth + 1;
    auto bindCloth = [&](int mode, const QMatrix4x4 &mvp) {
        GLShader *s = m_clothShader.get();
        ShaderManager::instance()->pushShader(s);
        s->setUniform("uPos", 1);
        s->setUniform("uNrm", 2);
        s->setUniform("uTex", 0);
        s->setUniform("uMask", 3);
        s->setUniform("uUseMask", anim.fromSnapshot ? 1 : 0);
        s->setUniform("uGridX", cloth.cols);
        s->setUniform("uGridY", cloth.rows);
        s->setUniform("uSub", P.smooth);
        s->setUniform("uRW", RW);
        s->setUniform("uMVP", mvp);
        s->setUniform("uScale", float(scale));
        s->setUniform("uCam", cam);
        s->setUniform("uMode", mode);
        s->setUniform("uShOff", shOff);
        s->setUniform("uShK", shK);
        s->setUniform("uWinSize", QVector2D(cloth.winW, cloth.winH));
        s->setUniform("uHoleC", QVector2D(cloth.targetX, cloth.targetY));
        s->setUniform("uHole", QVector2D(cloth.targetX, cloth.targetY));
        s->setUniform("uPipe", float(cloth.holeR));
        s->setUniform("uPinchRest", QVector2D(cloth.pinchX - cloth.winX, cloth.pinchY - cloth.winY));
        s->setUniform("uHoleR", float(cloth.holeR * (0.35 + 0.65 * open)));
        s->setUniform("uOpen", float(open));
        s->setUniform("uLight", float(P.light));
        s->setUniform("uSheen", float(P.sheen));
        s->setUniform("uCrumple", float(P.crumple));
        s->setUniform("uCrease", float(P.crease));
        s->setUniform("uBack", float(P.back));
        s->setColorspaceUniforms(anim.textureColor ? anim.textureColor : ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
    };
    auto copy = [&](GLTexture *src, const QRectF &rect, const QSizeF &used, bool shadow, double alpha) {
        GLShader *s = m_copyShader.get();
        ShaderManager::instance()->pushShader(s);
        s->setUniform("uMVP", viewport.projectionMatrix());
        s->setUniform("uRect", QVector4D(rect.x(), rect.y(), rect.width(), rect.height()));
        s->setUniform("uSrc", 4);
        s->setUniform("uUVScale", QVector2D(used.width() / src->width(), used.height() / src->height()));
        s->setUniform("uShadow", shadow ? 1 : 0);
        s->setUniform("uAlpha", float(alpha));
        glActiveTexture(GL_TEXTURE4);
        src->bind();
        glActiveTexture(GL_TEXTURE0);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        ShaderManager::instance()->popShader();
    };

    // shadow: silhouette offset by height, blurred at quarter resolution
    if (P.shadow > 0.001) {
        const int sw = (rw + 3) / 4, sh = (rh + 3) / 4;
        if (m_shadow[0].ensure(GL_RGBA8, QSize(sw, sh), false) && m_shadow[1].ensure(GL_RGBA8, m_shadow[0].texture->size(), false)) {
            QMatrix4x4 proj;
            proj.ortho(QRectF(ix0, iy0, sw * 4, sh * 4));
            for (Target &t : m_shadow) {
                GLFramebuffer::pushFramebuffer(t.framebuffer.get());
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                GLFramebuffer::popFramebuffer();
            }
            GLFramebuffer::pushFramebuffer(m_shadow[0].framebuffer.get());
            glViewport(0, 0, sw, sh);
            glEnable(GL_BLEND);
            glBlendEquation(GL_MAX);
            glBlendFunc(GL_ONE, GL_ONE);
            bindCloth(1, proj);
            glDrawElements(GL_TRIANGLES, m_indexCount, GL_UNSIGNED_INT, nullptr);
            ShaderManager::instance()->popShader();
            glBlendEquation(GL_FUNC_ADD);
            glDisable(GL_BLEND);
            GLFramebuffer::popFramebuffer();

            const QSize alloc = m_shadow[0].texture->size();
            const QVector2D uvScale(float(sw) / alloc.width(), float(sh) / alloc.height());
            const QVector2D uvMax = uvScale - QVector2D(0.5f / alloc.width(), 0.5f / alloc.height());
            const float step = float(std::max(1.0, scale * 1.1));
            GLShader *blur = m_blurShader.get();
            ShaderManager::instance()->pushShader(blur);
            blur->setUniform("uSrc", 4);
            blur->setUniform("uUVScale", uvScale);
            blur->setUniform("uUVMax", uvMax);
            glActiveTexture(GL_TEXTURE4);
            for (int it = 0; it < 2; it++) {
                for (int pass = 0; pass < 2; pass++) {
                    Target &src = m_shadow[pass], &dst = m_shadow[1 - pass];
                    GLFramebuffer::pushFramebuffer(dst.framebuffer.get());
                    glViewport(0, 0, sw, sh);
                    src.texture->bind();
                    blur->setUniform("uDir", pass == 0 ? QVector2D(step / alloc.width(), 0) : QVector2D(0, step / alloc.height()));
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    GLFramebuffer::popFramebuffer();
                }
            }
            ShaderManager::instance()->popShader();
            glActiveTexture(GL_TEXTURE0);
            const double handover = smooth(0.0, 0.1, anim.timeLine.value());
            copy(m_shadow[0].texture.get(), QRectF(ix0, iy0, sw * 4, sh * 4), QSizeF(sw, sh), true, P.shadow * 0.75 * handover);
        }
    }

    if (open > 0.001 && P.holeDark > 0.001) {
        const double r = cloth.holeR * (0.35 + 0.65 * open) * scale;
        const QPointF c = QPointF(cloth.targetX, cloth.targetY) * scale;
        GLShader *s = m_holeShader.get();
        ShaderManager::instance()->pushShader(s);
        s->setUniform("uMVP", viewport.projectionMatrix());
        s->setUniform("uRect", QVector4D(c.x() - r * 1.7, c.y() - r * 1.7, r * 3.4, r * 3.4));
        s->setUniform("uC", QVector2D(c));
        s->setUniform("uHoleR", float(r));
        s->setUniform("uAlpha", float(P.holeDark * std::min(1.0, open * 1.5)));
        s->setColorspaceUniforms(ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        ShaderManager::instance()->popShader();
    }

    // output buffers have no depth attachment, so the cloth is drawn offscreen
    GLenum format = renderTarget.texture() ? renderTarget.texture()->internalFormat() : GL_RGBA8;
    if (format != GL_RGBA8) {
        format = GL_RGBA16F;
    }
    bool ok = m_cloth.ensure(format, QSize(rw, rh), true);
    if (!ok && format != GL_RGBA8) {
        ok = m_cloth.ensure(GL_RGBA8, QSize(rw, rh), true);
    }
    if (ok) {
        QMatrix4x4 proj;
        proj.ortho(QRectF(ix0, iy0, rw, rh));
        GLFramebuffer::pushFramebuffer(m_cloth.framebuffer.get());
        glViewport(0, 0, rw, rh);
        glClearColor(0, 0, 0, 0);
        glClearDepthf(1.0f);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        bindCloth(0, proj);
        glDrawElements(GL_TRIANGLES, m_indexCount, GL_UNSIGNED_INT, nullptr);
        ShaderManager::instance()->popShader();
        glDisable(GL_DEPTH_TEST);
        GLFramebuffer::popFramebuffer();
        copy(m_cloth.texture.get(), QRectF(ix0, iy0, rw, rh), QSizeF(rw, rh), false, 1.0);
    }

    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool TissuePullEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    if (!m_shaderFailed) {
        for (auto &[w, anim] : m_anims) {
            // re-grab when the window repaints; apps redraw right after a restore
            if ((anim.snapshotPending || anim.dirty) && w->screen() == screen) {
                const bool wantSnapshot = anim.snapshotPending || anim.fromSnapshot;
                anim.snapshotPending = false;
                anim.dirty = false;
                capture(w, anim);
                if (wantSnapshot && !snapshot(renderTarget, viewport, mask, screen, w, anim)) {
                    anim.fromSnapshot = false;
                    anim.texture.reset();
                    anim.framebuffer.reset();
                    if (anim.maskTexture) {
                        anim.geometry = snapToPixels(w->frameGeometry(), viewport.scale());
                        anim.textureColor = ColorDescription::sRGB;
                    }
                }
            }
        }
    }
    if (!effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen)) {
        return false;
    }
    if (m_anims.empty() || !ensureShaders()) {
        return true;
    }

    GLint previousVao = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(m_vao);
    for (auto &[w, anim] : m_anims) {
        drawAnim(renderTarget, viewport, screen, anim);
    }
    glDisable(GL_BLEND);
    glBindVertexArray(previousVao);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    return true;
}

void TissuePullEffect::postPaintScreen()
{
    for (auto it = m_anims.begin(); it != m_anims.end();) {
        Anim &anim = it->second;
        if (anim.timeLine.done()) {
            EffectWindow *w = it->first;
            m_cache[w] = anim.sim;
            std::erase(m_cacheOrder, w);
            m_cacheOrder.push_back(w);
            while (m_cacheOrder.size() > 16) {
                m_cache.erase(m_cacheOrder.front());
                m_cacheOrder.erase(m_cacheOrder.begin());
            }
            makeContextCurrent();
            QObject::disconnect(anim.damagedConnection);
            it = m_anims.erase(it);
        } else {
            ++it;
        }
    }
    if (!m_anims.empty()) {
        effects->addRepaintFull();
    }
    effects->postPaintScreen();
}

bool TissuePullEffect::isActive() const
{
    return !m_anims.empty();
}

} // namespace KWin

#include "moc_tissuepull.cpp"
