#include "../main.h"
#include "game.h"
#include "../net/netgame.h"
#include "../gamesettings.h"
#include "Auras.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <random>
#include <vector>

extern CNetGame* pNetGame;

namespace
{
    constexpr int kMaxDrawn = 8;            // auras drawn at the same time (the nearest to the camera)
    constexpr float kFadeFar0 = 45.0f;      // start fading out (metres from the camera)
    constexpr float kFadeFar1 = 70.0f;      // gone
    constexpr float kFeetBelowRoot = 0.98f; // a ped's position is about 1 m above its feet
    constexpr int kSparks = 18;

    // Flames come in layers around the body outline (feet, hips, shoulders, head), so the whole body burns, not
    // only the legs. z = height of the tongues' base above the feet, rx / rb = distance from the body to the
    // sides / behind, spread = how far round the body the tongues go (radians, 0 = straight behind).
    struct FlameLayer { float z, rx, rb, h, w, alpha; int count; float spread; };
    const FlameLayer kLayers[] = {
        {0.00f, 0.26f, 0.15f, 1.25f, 0.55f, 0.60f, 6, 2.25f},
        {0.55f, 0.31f, 0.17f, 1.25f, 0.60f, 0.55f, 6, 2.25f},
        {1.05f, 0.34f, 0.18f, 1.15f, 0.60f, 0.50f, 6, 2.15f},
        {1.45f, 0.17f, 0.12f, 0.80f, 0.48f, 0.45f, 3, 1.40f},
    };

    struct V3 { float x, y, z; };
    inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline V3 operator*(V3 a, float k) { return { a.x * k, a.y * k, a.z * k }; }

    inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    inline float SmoothStep(float a, float b, float x)
    {
        float t = Clamp01((x - a) / (b - a));
        return t * t * (3.0f - 2.0f * t);
    }
    inline uint8_t To255(float v) { return (uint8_t)(v <= 0.0f ? 0 : (v >= 255.0f ? 255 : (int)(v + 0.5f))); }

    // ---------------------------------------------------------------------------------------------------- styles
    struct Rgb { float r, g, b; };
    struct StyleDef
    {
        bool flames;
        Rgb low, high;       // flame colour at the bottom / at the tips
        int ground;          // 0 nothing, 1 lightning cracks, 2 magic circle
        Rgb groundCol;
        Rgb glowCol;         // light behind the body and on the ground
        Rgb sparkCol;
        float height;        // flame height in metres
    };

    const StyleDef kStyles[Auras::STYLE_COUNT] = {
        /* 0 none    */ { false, {0, 0, 0},       {0, 0, 0},      0, {0, 0, 0},       {0, 0, 0},       {0, 0, 0},       0.0f },
        /* 1 void    */ { true,  {70, 150, 255},  {150, 70, 255}, 1, {130, 180, 255}, {120, 80, 255},  {180, 210, 255}, 2.25f },
        /* 2 inferno */ { true,  {255, 190, 60},  {255, 60, 20},  2, {255, 120, 40},  {255, 90, 20},   {255, 210, 120}, 2.2f },
        /* 3 frost   */ { true,  {200, 245, 255}, {70, 160, 255}, 2, {150, 225, 255}, {90, 180, 255},  {230, 250, 255}, 2.1f },
        /* 4 royal   */ { true,  {255, 230, 140}, {255, 150, 30}, 2, {255, 200, 70},  {255, 170, 40},  {255, 235, 170}, 2.2f },
        /* 5 toxic   */ { true,  {190, 255, 110}, {40, 210, 90},  1, {150, 255, 130}, {70, 230, 110},  {210, 255, 170}, 2.1f },
        /* 6 blood   */ { true,  {255, 90, 100},  {170, 0, 40},   1, {255, 80, 90},   {220, 30, 60},   {255, 150, 150}, 2.2f },
        /* 7 circle  */ { false, {0, 0, 0},       {0, 0, 0},      2, {255, 200, 70},  {255, 170, 40},  {255, 230, 160}, 0.0f },
        /* 8 storm   */ { false, {0, 0, 0},       {0, 0, 0},      1, {140, 190, 255}, {110, 150, 255}, {200, 225, 255}, 0.0f },
    };

    // ---------------------------------------------------------------------------------------------------- state
    std::atomic<uint8_t> g_style[MAX_PLAYERS];      // aura of each player id (0 = none)

    struct Mask { int w = 0, h = 0; std::vector<uint8_t> px; };
    std::mutex g_maskLock;
    Mask g_mask[Auras::TEX_COUNT];
    std::atomic<int> g_maskVersion{0};              // +1 per new mask: the tinted textures are rebuilt

    enum { R_FLAME, R_GROUND, R_GLOW, R_SPARK, R_COUNT };
    RwRaster* g_raster[Auras::STYLE_COUNT][R_COUNT] = {};
    int g_rasterVersion[Auras::STYLE_COUNT] = {};
    bool g_rasterOk[Auras::STYLE_COUNT] = {};

    struct Spark { float x, y, z, vx, vy, vz, age, life, size; };
    struct Slot
    {
        int player = -1;
        int style = 0;
        float phase = 0.0f;           // so two auras never move in sync
        Spark sparks[kSparks];
        int crack = 0;
        float crackRot = 0.0f, crackTimer = 0.0f, crackAlpha = 1.0f;
    };
    Slot g_slot[kMaxDrawn];

    std::mt19937 g_rng(20261208u);
    float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_rng); }

    // ---------------------------------------------------------------------------------------------------- textures
    RwRaster* MakeRaster(int w, int h, const std::vector<uint8_t>& rgba)
    {
        RwImage* img = RwImageCreate(w, h, 32);
        if (!img) return nullptr;
        RwImageAllocatePixels(img);
        if (!img->cpPixels)
        {
            RwImageDestroy(img);
            return nullptr;
        }
        for (int y = 0; y < h; y++)
            memcpy(img->cpPixels + (size_t)img->stride * y, &rgba[(size_t)y * w * 4], (size_t)w * 4);

        RwInt32 rw = 0, rh = 0, rd = 0, flags = 0;
        RwImageFindRasterFormat(img, rwRASTERTYPETEXTURE, &rw, &rh, &rd, &flags);
        RwRaster* raster = RwRasterCreate(rw, rh, rd, flags);
        if (raster) raster = RwRasterSetFromImage(raster, img);
        RwImageDestroy(img);
        return raster;
    }

    // flame frames: bottom colour -> tip colour inside every frame, the hottest parts a little whiter
    std::vector<uint8_t> TintFlame(const Mask& m, const StyleDef& s)
    {
        std::vector<uint8_t> out((size_t)m.w * m.h * 4);
        const int fh = std::max(2, m.h / 4);
        for (int y = 0; y < m.h; y++)
        {
            const float v = 1.0f - (float)(y % fh) / (float)(fh - 1);
            const float k = SmoothStep(0.15f, 0.95f, v);
            const float r = s.low.r + (s.high.r - s.low.r) * k;
            const float g = s.low.g + (s.high.g - s.low.g) * k;
            const float b = s.low.b + (s.high.b - s.low.b) * k;
            for (int x = 0; x < m.w; x++)
            {
                const uint8_t a8 = m.px[(size_t)y * m.w + x];
                float hot = Clamp01((a8 / 255.0f - 0.7f) / 0.3f);
                hot = hot * hot * (1.0f - 0.6f * v) * 0.45f;
                uint8_t* p = &out[((size_t)y * m.w + x) * 4];
                p[0] = To255(r + (255.0f - r) * hot);
                p[1] = To255(g + (255.0f - g) * hot);
                p[2] = To255(b + (255.0f - b) * hot);
                p[3] = a8;
            }
        }
        return out;
    }

    // one colour; bright parts pushed towards white by `whiten`
    std::vector<uint8_t> Tint(const Mask& m, Rgb c, float whiten)
    {
        std::vector<uint8_t> out((size_t)m.w * m.h * 4);
        for (size_t i = 0; i < (size_t)m.w * m.h; i++)
        {
            const uint8_t a8 = m.px[i];
            const float hot = std::pow(a8 / 255.0f, 2.2f) * whiten;
            uint8_t* p = &out[i * 4];
            p[0] = To255(c.r + (255.0f - c.r) * hot);
            p[1] = To255(c.g + (255.0f - c.g) * hot);
            p[2] = To255(c.b + (255.0f - c.b) * hot);
            p[3] = a8;
        }
        return out;
    }

    void DestroyStyle(int st)
    {
        for (auto& r : g_raster[st])
        {
            if (r) RwRasterDestroy(r);
            r = nullptr;
        }
        g_rasterOk[st] = false;
    }

    // tinted textures of one style, made on first use (render thread)
    bool EnsureStyle(int st)
    {
        const int ver = g_maskVersion.load();
        if (ver == 0) return false;                    // textures not loaded yet
        if (g_rasterVersion[st] == ver) return g_rasterOk[st];

        DestroyStyle(st);
        g_rasterVersion[st] = ver;
        std::lock_guard<std::mutex> lock(g_maskLock);
        const StyleDef& s = kStyles[st];
        const Mask& glow = g_mask[Auras::TEX_GLOW];
        if (glow.px.empty()) return false;
        if (s.flames)
        {
            const Mask& f = g_mask[Auras::TEX_FLAME];
            if (f.px.empty()) return false;
            g_raster[st][R_FLAME] = MakeRaster(f.w, f.h, TintFlame(f, s));
            if (!g_raster[st][R_FLAME]) return false;
        }
        if (s.ground)
        {
            const Mask& gm = g_mask[s.ground == 1 ? Auras::TEX_CRACKS : Auras::TEX_CIRCLE];
            if (gm.px.empty()) return false;
            g_raster[st][R_GROUND] = MakeRaster(gm.w, gm.h, Tint(gm, s.groundCol, 0.8f));
            if (!g_raster[st][R_GROUND]) return false;
        }
        g_raster[st][R_GLOW] = MakeRaster(glow.w, glow.h, Tint(glow, s.glowCol, 0.0f));
        g_raster[st][R_SPARK] = MakeRaster(glow.w, glow.h, Tint(glow, s.sparkCol, 0.7f));
        g_rasterOk[st] = g_raster[st][R_GLOW] && g_raster[st][R_SPARK];
        return g_rasterOk[st];
    }

    // ---------------------------------------------------------------------------------------------------- drawing
    // Non-indexed triangle list, flushed whenever the texture changes or the batch is full.
    constexpr int kBatch = 516;                        // multiple of 6 (one quad = 2 triangles)
    RxObjSpace3DVertex g_v[kBatch];
    int g_n = 0;
    RwRaster* g_batchRaster = nullptr;

    void Flush()
    {
        if (g_n > 0 && g_batchRaster)
        {
            RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RWRSTATE(g_batchRaster));
            if (RwIm3DTransform(g_v, (RwUInt32)g_n, nullptr, rwIM3D_VERTEXUV | rwIM3D_VERTEXXYZ | rwIM3D_VERTEXRGBA))
            {
                RwIm3DRenderPrimitive(rwPRIMTYPETRILIST);
                RwIm3DEnd();
            }
        }
        g_n = 0;
    }

    // Vertex colour is always white: the colour is in the texture, only the alpha byte (the top byte in both
    // RGBA and ARGB packing) changes, so the result does not depend on the driver's byte order.
    inline uint32_t White(float alpha) { return ((uint32_t)To255(alpha * 255.0f) << 24) | 0x00FFFFFFu; }

    inline void Vert(RxObjSpace3DVertex& v, const V3& p, float u, float tv, uint32_t col)
    {
        v.objVertex.x = p.x;
        v.objVertex.y = p.y;
        v.objVertex.z = p.z;
        v.objNormal.x = 0.0f;
        v.objNormal.y = 0.0f;
        v.objNormal.z = 1.0f;
        v.color = col;
        v.u = u;
        v.v = tv;
    }

    // a / b = bottom left / right, c / d = top right / left; (u0, v0) = top-left of the picture
    void Quad(RwRaster* r, const V3& a, const V3& b, const V3& c, const V3& d,
              float u0, float v0, float u1, float v1, float alphaBottom, float alphaTop)
    {
        if (!r || (alphaBottom <= 0.004f && alphaTop <= 0.004f)) return;
        if (r != g_batchRaster || g_n + 6 > kBatch)
        {
            Flush();
            g_batchRaster = r;
        }
        const uint32_t cb = White(alphaBottom), ct = White(alphaTop);
        RxObjSpace3DVertex* v = &g_v[g_n];
        Vert(v[0], a, u0, v1, cb);
        Vert(v[1], b, u1, v1, cb);
        Vert(v[2], c, u1, v0, ct);
        Vert(v[3], a, u0, v1, cb);
        Vert(v[4], c, u1, v0, ct);
        Vert(v[5], d, u0, v0, ct);
        g_n += 6;
    }

    // upright picture facing the camera (turns around the vertical axis only)
    void Billboard(RwRaster* r, const V3& centre, const V3& right, float halfW, float halfH, float alpha,
                   float u0 = 0.0f, float v0 = 0.0f, float u1 = 1.0f, float v1 = 1.0f)
    {
        const V3 up{0.0f, 0.0f, halfH};
        const V3 side = right * halfW;
        Quad(r, centre - side - up, centre + side - up, centre + side + up, centre - side + up, u0, v0, u1, v1, alpha, alpha);
    }

    // flat on the ground, turned by `rot` (radians)
    void FlatQuad(RwRaster* r, const V3& c, float half, float rot, float u0, float v0, float u1, float v1, float alpha)
    {
        const float cs = std::cos(rot) * half, sn = std::sin(rot) * half;
        const V3 a{c.x - cs + sn, c.y - sn - cs, c.z};
        const V3 b{c.x + cs + sn, c.y + sn - cs, c.z};
        const V3 cc{c.x + cs - sn, c.y + sn + cs, c.z};
        const V3 d{c.x - cs - sn, c.y - sn + cs, c.z};
        Quad(r, a, b, cc, d, u0, v0, u1, v1, alpha, alpha);
    }

    void RespawnSpark(Spark& p, const V3& feet, bool anyAge)
    {
        const float ang = Rand(0.0f, 6.2831853f);
        const float rad = Rand(0.25f, 0.75f);
        p.x = feet.x + std::cos(ang) * rad;
        p.y = feet.y + std::sin(ang) * rad;
        p.z = feet.z + Rand(0.0f, 0.5f);
        p.vx = Rand(-0.15f, 0.15f);
        p.vy = Rand(-0.15f, 0.15f);
        p.vz = Rand(0.5f, 1.4f);
        p.life = Rand(0.7f, 1.6f);
        p.age = anyAge ? Rand(0.0f, p.life) : 0.0f;
        p.size = Rand(0.03f, 0.06f);
    }

    void DrawAura(Slot& s, RwRaster* const* ras, const StyleDef& st, const V3& root, const V3& cam,
                  float t, float dt, float fade, float nearFade)
    {
        const V3 feet{root.x, root.y, root.z - kFeetBelowRoot};

        // directions in the ground plane: towards / away from the camera, and the camera's right
        float dx = cam.x - root.x, dy = cam.y - root.y;
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f)
        {
            dx = 0.0f;
            dy = 1.0f;
            len = 1.0f;
        }
        dx /= len;
        dy /= len;
        const V3 away{-dx, -dy, 0.0f};
        const V3 right{-dy, dx, 0.0f};
        const V3 up{0.0f, 0.0f, 1.0f};
        const float pulse = 0.85f + 0.15f * std::sin(t * 2.3f + s.phase);

        // ---- ground: light pool, then lightning cracks or the magic circle
        const V3 ground{feet.x, feet.y, feet.z + 0.04f};
        FlatQuad(ras[R_GLOW], ground, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.55f * fade * pulse);
        if (st.ground == 1 && ras[R_GROUND])
        {
            s.crackTimer -= dt;
            if (s.crackTimer <= 0.0f)                      // a new crack pattern every 60..160 ms = electric crackle
            {
                s.crack = (int)Rand(0.0f, 3.999f);
                s.crackRot = Rand(0.0f, 6.2831853f);
                s.crackTimer = Rand(0.06f, 0.16f);
                s.crackAlpha = Rand(0.6f, 1.0f);
            }
            const float u0 = (float)(s.crack & 1) * 0.5f, v0 = (float)(s.crack >> 1) * 0.5f;
            FlatQuad(ras[R_GROUND], ground, 1.7f, s.crackRot, u0, v0, u0 + 0.5f, v0 + 0.5f, s.crackAlpha * fade);
        }
        else if (st.ground == 2 && ras[R_GROUND])
        {
            FlatQuad(ras[R_GROUND], ground, 1.3f, t * 0.35f + s.phase, 0.0f, 0.0f, 1.0f, 1.0f, 0.9f * fade * pulse);
            const V3 inner{ground.x, ground.y, ground.z + 0.005f};
            FlatQuad(ras[R_GROUND], inner, 0.8f, -t * 0.55f, 0.0f, 0.0f, 1.0f, 1.0f, 0.45f * fade);
        }

        const float bodyFade = fade * nearFade;           // nothing around the camera in first person / very close
        if (bodyFade <= 0.004f) return;

        // ---- soft light behind the body
        const V3 halo{root.x + away.x * 0.3f, root.y + away.y * 0.3f, feet.z + 1.05f};
        Billboard(ras[R_GLOW], halo, right, 0.75f, 1.3f, 0.42f * bodyFade * pulse);
        Billboard(ras[R_GLOW], halo, right, 1.15f, 1.75f, 0.2f * bodyFade);

        // ---- flames: tongues on rings around the sides and the back of the body (the body hides the ones behind
        //      it, so the fire seems to come from its outline)
        if (st.flames && ras[R_FLAME])
        {
            const float scale = st.height / 2.2f;
            int n = 0;
            for (const FlameLayer& L : kLayers)
            {
                for (int i = 0; i < L.count; i++, n++)
                {
                    const float k = (i + 0.5f) / L.count;
                    const float a = (k * 2.0f - 1.0f) * L.spread + 0.25f * std::sin(n * 1.7f);
                    const float side = std::sin(a), back = std::cos(a);
                    float h = L.h * scale * (0.85f + 0.15f * std::sin(t * 1.9f + n * 2.1f + s.phase));
                    h *= 0.9f + 0.1f * back;                   // a little taller behind the body
                    const float w = L.w * (0.9f + 0.1f * std::sin(n * 3.3f));
                    // tongues on the camera side go a little wider and weaker, so they never cover the face / chest
                    const float front = back < 0.0f ? -back : 0.0f;
                    const float rx = L.rx * (1.0f + 0.3f * front);
                    const V3 base{feet.x + right.x * side * rx + away.x * back * L.rb,
                                  feet.y + right.y * side * rx + away.y * back * L.rb,
                                  feet.z - 0.04f + L.z * scale};
                    const float sway = std::sin(t * 2.2f + n * 1.37f + s.phase) * 0.08f;
                    const int frame = ((int)(t * 15.0f + n * 3.7f + s.phase * 5.0f)) & 15;
                    const float fu = (float)(frame & 3) * 0.25f, fv = (float)(frame >> 2) * 0.25f;
                    float u0 = fu, u1 = fu + 0.25f;
                    if (n & 2) std::swap(u0, u1);              // mirrored tongues look less repetitive
                    const float alpha = bodyFade * L.alpha * (0.6f + 0.4f * std::fabs(side)) * (1.0f - 0.5f * front);
                    const V3 bl = base - right * (w * 0.5f);
                    const V3 br = base + right * (w * 0.5f);
                    const V3 tr = base + right * (w * 0.5f + sway) + up * h;
                    const V3 tl = base + right * (-w * 0.5f + sway) + up * h;
                    // the texture is brightest at the bottom: a weaker base keeps the overlap from turning white
                    Quad(ras[R_FLAME], bl, br, tr, tl, u0, fv, u1, fv + 0.25f, alpha * 0.55f, alpha);
                }
            }
        }

        // ---- sparks rising around the player (they stay in the world, so they trail behind when walking)
        for (Spark& p : s.sparks)
        {
            p.age += dt;
            if (p.age >= p.life) RespawnSpark(p, feet, false);
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.z += p.vz * dt;
            const float life = p.age / p.life;
            const float a = std::sin(life * 3.14159f) * bodyFade;
            Billboard(ras[R_SPARK], V3{p.x, p.y, p.z}, right, p.size, p.size, a);
        }
    }

    struct Candidate { int id; int style; V3 root; float dist; };
}

void Auras::Set(int playerId, int style)
{
    if (playerId < 0 || playerId >= MAX_PLAYERS) return;
    if (style < 0 || style >= STYLE_COUNT) style = NONE;
    g_style[playerId].store((uint8_t)style, std::memory_order_relaxed);
}

void Auras::ClearAll()
{
    for (auto& s : g_style) s.store(0, std::memory_order_relaxed);
}

void Auras::SetMask(int slot, int width, int height, const uint8_t* gray)
{
    if (slot < 0 || slot >= TEX_COUNT || !gray || width <= 0 || height <= 0 || width > 2048 || height > 2048) return;
    {
        std::lock_guard<std::mutex> lock(g_maskLock);
        Mask& m = g_mask[slot];
        m.w = width;
        m.h = height;
        m.px.assign(gray, gray + (size_t)width * height);
    }
    g_maskVersion.fetch_add(1);
}

void Auras::Render()
{
    if (!pNetGame || !GameSettings_AurasOn() || g_maskVersion.load() == 0) return;
    CPlayerPool* pool = pNetGame->GetPlayerPool();
    if (!pool) return;

    static const auto start = std::chrono::steady_clock::now();
    static float last = 0.0f;
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    const float dt = std::min(0.1f, std::max(0.0f, t - last));
    last = t;

    CCamera& TheCamera = *reinterpret_cast<CCamera*>(g_libGTASA + (VER_x32 ? 0x00951FA8 : 0xBBA8D0));
    const CVector& cp = TheCamera.GetPosition();
    const V3 cam{cp.x, cp.y, cp.z};

    // ---- the nearest players that have an aura and stand on foot
    Candidate cand[kMaxDrawn];
    int nc = 0;
    const int localId = (int)pool->GetLocalPlayerID();
    for (int id = 0; id < MAX_PLAYERS; id++)
    {
        const int style = g_style[id].load(std::memory_order_relaxed);
        if (style == NONE) continue;
        CPlayerPed* ped = nullptr;
        if (id == localId)
        {
            CLocalPlayer* lp = pool->GetLocalPlayer();
            ped = lp ? lp->GetPlayerPed() : nullptr;
        }
        else
        {
            if (!pool->GetSlotState((PLAYERID)id)) continue;
            CRemotePlayer* rp = pool->GetAt((PLAYERID)id);
            if (!rp || !rp->IsActive()) continue;
            ped = rp->GetPlayerPed();
        }
        if (!ped || !ped->m_pPed || ped->IsInVehicle()) continue;
        const CVector& p = ped->m_pPed->GetPosition();
        const float ddx = p.x - cam.x, ddy = p.y - cam.y, ddz = p.z - cam.z;
        const float dist = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
        if (dist > kFadeFar1) continue;
        // keep the kMaxDrawn nearest, sorted by distance
        int pos = nc;
        while (pos > 0 && cand[pos - 1].dist > dist) pos--;
        if (pos >= kMaxDrawn) continue;
        const int last2 = std::min(nc, kMaxDrawn - 1);
        for (int j = last2; j > pos; j--) cand[j] = cand[j - 1];
        cand[pos] = Candidate{id, style, V3{p.x, p.y, p.z}, dist};
        if (nc < kMaxDrawn) nc++;
    }
    if (nc == 0) return;

    // ---- give every drawn player a slot (particles / crackle state); keep the slot it had last frame
    int slotOf[kMaxDrawn];
    bool taken[kMaxDrawn] = {};
    for (int i = 0; i < nc; i++)
    {
        slotOf[i] = -1;
        for (int k = 0; k < kMaxDrawn; k++)
        {
            if (!taken[k] && g_slot[k].player == cand[i].id && g_slot[k].style == cand[i].style)
            {
                slotOf[i] = k;
                taken[k] = true;
                break;
            }
        }
    }
    for (int i = 0; i < nc; i++)
    {
        if (slotOf[i] != -1) continue;
        for (int k = 0; k < kMaxDrawn; k++)
        {
            if (taken[k]) continue;
            taken[k] = true;
            slotOf[i] = k;
            Slot& s = g_slot[k];
            s.player = cand[i].id;
            s.style = cand[i].style;
            s.phase = Rand(0.0f, 6.2831853f);
            s.crackTimer = 0.0f;
            const V3 feet{cand[i].root.x, cand[i].root.y, cand[i].root.z - kFeetBelowRoot};
            for (Spark& p : s.sparks) RespawnSpark(p, feet, true);
            break;
        }
    }

    // ---- render states (saved and put back afterwards)
    struct Saved { RwRenderState state; uintptr_t value; bool ok; uintptr_t fallback; };
    Saved saved[] = {
        {rwRENDERSTATEZWRITEENABLE, 0, false, (uintptr_t)TRUE},
        {rwRENDERSTATEZTESTENABLE, 0, false, (uintptr_t)TRUE},
        {rwRENDERSTATEVERTEXALPHAENABLE, 0, false, (uintptr_t)FALSE},
        {rwRENDERSTATESRCBLEND, 0, false, (uintptr_t)rwBLENDSRCALPHA},
        {rwRENDERSTATEDESTBLEND, 0, false, (uintptr_t)rwBLENDINVSRCALPHA},
        {rwRENDERSTATETEXTUREFILTER, 0, false, (uintptr_t)rwFILTERLINEAR},
        {rwRENDERSTATETEXTURERASTER, 0, false, 0},
        {rwRENDERSTATEFOGENABLE, 0, false, (uintptr_t)TRUE},
    };
    for (Saved& s : saved) s.ok = RwRenderStateGet(s.state, &s.value) != FALSE;

    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, RWRSTATE(FALSE));     // see-through, never hides anything
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, RWRSTATE(TRUE));       // ...but the body / walls hide it
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, RWRSTATE(TRUE));
    RwRenderStateSet(rwRENDERSTATESRCBLEND, RWRSTATE(rwBLENDSRCALPHA));
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, RWRSTATE(rwBLENDONE));   // additive: light, glows where it overlaps
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, RWRSTATE(rwFILTERLINEAR));
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, RWRSTATE(FALSE));        // fog would add grey haze to the glow

    g_n = 0;
    g_batchRaster = nullptr;
    for (int i = 0; i < nc; i++)
    {
        const Candidate& c = cand[i];
        if (!EnsureStyle(c.style)) continue;
        const float fade = 1.0f - SmoothStep(kFadeFar0, kFadeFar1, c.dist);
        const float nearFade = SmoothStep(0.9f, 2.2f, c.dist);
        DrawAura(g_slot[slotOf[i]], g_raster[c.style], kStyles[c.style], c.root, cam, t, dt, fade, nearFade);
    }
    Flush();
    g_batchRaster = nullptr;

    for (Saved& s : saved) RwRenderStateSet(s.state, RWRSTATE(s.ok ? s.value : s.fallback));
}
