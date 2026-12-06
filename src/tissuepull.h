#pragma once

#include "clothsim.h"
#include "settings.h"

#include "effect/effect.h"
#include "effect/effectwindow.h"
#include "effect/timeline.h"

#include <QPointF>
#include <chrono>
#include <memory>
#include <thread>
#include <unordered_map>
#include <vector>

#include <epoxy/gl.h>

namespace KWin
{

class ColorDescription;
class GLFramebuffer;
class GLShader;
class GLTexture;

class TissuePullEffect : public Effect
{
    Q_OBJECT

public:
    TissuePullEffect();
    ~TissuePullEffect() override;

    static bool supported();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data) override;
    bool paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen) override;
    void postPaintScreen() override;
    void prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data) override;
    bool drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data) override;
    bool isActive() const override;
    int requestedEffectChainPosition() const override
    {
        // before blur (20)
        return 15;
    }

private:
    struct Sim
    {
        std::unique_ptr<tissuepull::ClothSim> cloth;
        std::jthread thread; // after cloth: joined before cloth is freed
        RectF geometry;
        QPointF target;
        int generation = 0;
    };
    struct Anim
    {
        EffectWindowVisibleRef visibleRef;
        TimeLine timeLine;
        std::shared_ptr<Sim> sim;
        std::unique_ptr<GLTexture> texture; // screen copy
        std::unique_ptr<GLFramebuffer> framebuffer;
        std::unique_ptr<GLTexture> maskTexture; // window drawn alone, for its shape
        std::unique_ptr<GLFramebuffer> maskFramebuffer;
        RectF geometry;
        std::shared_ptr<ColorDescription> textureColor;
        QPointF camera;
        double cameraHeight = 1000;
        bool dirty = true;
        bool capturing = false;
        bool snapshotPending = true;
        bool fromSnapshot = false;
        QMetaObject::Connection damagedConnection;
        std::vector<float> cur, d0, d1;
        double unit = 1;
    };
    struct Params
    {
        tissuepull::SimParams sim;
        std::chrono::milliseconds duration{250};
        double restoreRatio = 1;
        double persp = 0;
        double light = 0;
        double sheen = 0;
        double crumple = 0;
        double crease = 0;
        double back = 0;
        double shadow = 0;
        double holeDark = 0;
        int smooth = 1;
    };
    struct Target
    {
        std::unique_ptr<GLTexture> texture;
        std::unique_ptr<GLFramebuffer> framebuffer;
        bool depth = false;
        bool ensure(GLenum format, const QSize &size, bool withDepth);
    };

    void watchWindow(EffectWindow *w);
    void start(EffectWindow *w, bool minimizing);
    void forget(EffectWindow *w);
    std::shared_ptr<Sim> simFor(EffectWindow *w, const QPointF &target);
    bool capture(EffectWindow *w, Anim &anim);
    bool snapshot(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, LogicalOutput *screen, EffectWindow *w, Anim &anim);
    QPointF targetFor(EffectWindow *w) const;
    bool ensureShaders();
    bool prepareFrame(Anim &anim);
    void derive(Anim &anim);
    void drawAnim(const RenderTarget &renderTarget, const RenderViewport &viewport, LogicalOutput *screen, Anim &anim);
    void ensureIndices(int cols, int rows);
    double holeOpen(const Anim &anim) const;
    static void makeContextCurrent();

    Params m_params;
    int m_generation = 0; // invalidates cached simulations
    std::unordered_map<EffectWindow *, Anim> m_anims;
    std::unordered_map<EffectWindow *, std::shared_ptr<Sim>> m_cache;
    std::vector<EffectWindow *> m_cacheOrder;
    std::unique_ptr<GLShader> m_clothShader;
    std::unique_ptr<GLShader> m_holeShader;
    std::unique_ptr<GLShader> m_blurShader;
    std::unique_ptr<GLShader> m_copyShader;
    GLuint m_vao = 0;
    GLuint m_indexBuffer = 0;
    GLuint m_posTex = 0;
    GLuint m_nrmTex = 0;
    QSize m_dataSize;
    QSize m_indexGrid;
    int m_indexSub = 0;
    int m_indexCount = 0;
    Target m_cloth;
    Target m_shadow[2];
    bool m_shaderFailed = false;
    bool m_snapshotting = false;
    std::vector<EffectWindow *> m_snapshotHidden;
};

} // namespace KWin
