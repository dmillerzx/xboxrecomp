/*
 * d3d8_display.c -- how big the host renders, and the resolve that puts
 * that image on the screen. See d3d8_display.h for why this works at all.
 *
 * The resolve is a box filter: at scale N every output pixel averages the
 * NxN scene pixels it was rasterised from, which is ordered-grid
 * supersampling and antialiases everything the scene contains --
 * geometry edges, alpha-tested cutouts and the title's own 2D layer
 * alike. The tap count is baked into the shader at compile time rather
 * than read from a constant, so the loop unrolls; the scale is fixed for
 * the life of the process, so there is nothing to recompile for.
 */
#include "d3d8_display.h"
#include "recomp_config.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define D3D8_DISPLAY_MAX_SCALE 8

/* ================================================================
 * Policy
 * ================================================================ */

static D3D8DisplayPolicy g_policy;
static int               g_policy_read;
#if defined(_WIN32)
static volatile LONG     g_hud_edge_pin = -1;
#else
static volatile int      g_hud_edge_pin = -1;
#endif

const D3D8DisplayPolicy *d3d8_display_policy(void)
{
    if (!g_policy_read) {
        const char *v = recomp_config_lookup("RECOMP_RES_SCALE", "resolution_scale");
        long n = 1;


        g_policy_read = 1;
        g_policy.scale = 1;
        g_policy.match_display = 0;

        if (v && *v) {
            if (strcmp(v, "display") == 0 || strcmp(v, "native") == 0 || strcmp(v, "0") == 0) {
                g_policy.match_display = 1;
                g_policy.scale = 0;
            } else {
                char *endp = NULL;
                n = strtol(v, &endp, 10);
                if (endp == v || (endp && *endp) || n < 1 || n > D3D8_DISPLAY_MAX_SCALE) {
                    fprintf(stderr, "D3D8 display: RECOMP_RES_SCALE=%s is not display or a whole "
                            "number from 1 to %d; rendering at the guest's own size\n",
                            v, D3D8_DISPLAY_MAX_SCALE);
                    n = 1;
                }
                g_policy.scale = (UINT)n;
            }
        }

        g_policy.anisotropy = 0;           /* off: the title's own filtering */
        v = recomp_config_lookup("RECOMP_ANISO", "anisotropy");
        if (v && *v) {
            long a = strcmp(v, "off") == 0 ? 0 : strtol(v, NULL, 10);

            if (a < 0 || a > 16) {
                fprintf(stderr, "D3D8 display: RECOMP_ANISO=%s is not off or a whole "
                        "number from 0 to 16; leaving the title's own filtering\n", v);
                a = 0;
            }
            g_policy.anisotropy = (UINT)a;
        }

        if (g_policy.scale > 1)
            fprintf(stderr, "D3D8 display: supersampling %ux, box filtered at present\n",
                    g_policy.scale);
        g_policy.widescreen = recomp_config_bool("RECOMP_WIDESCREEN", "widescreen", 0);

        v = recomp_config_lookup("RECOMP_WIDESCREEN_2D", "widescreen_2d");
        /* auto -- what a new settings file says -- is the title's own
         * default: centre where its project declared CENTRE_2D. */
        g_policy.side_2d = (v && strcmp(v, "side") == 0) ? 1 : 0;
        g_policy.centre_2d = (v && (strcmp(v, "centre") == 0 || strcmp(v, "center") == 0)) ||
                             ((!v || !*v || strcmp(v, "auto") == 0) &&
                              recomp_widescreen_title_centre_2d());
        g_policy.hud_edge_pin = recomp_config_bool("RECOMP_HUD_EDGE_PIN", "hud_edge_pin", 1);
#if defined(_WIN32)
        if (InterlockedCompareExchange(&g_hud_edge_pin, (LONG)(g_policy.hud_edge_pin ? 1 : 0), -1) != -1)
            g_policy.hud_edge_pin = InterlockedCompareExchange(&g_hud_edge_pin, 0, 0) ? 1 : 0;
#else
        {
            int expected = -1;
            if (!__atomic_compare_exchange_n(&g_hud_edge_pin, &expected,
                                             g_policy.hud_edge_pin ? 1 : 0, 0,
                                             __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                g_policy.hud_edge_pin = expected ? 1 : 0;
        }
#endif
        if (v && *v && !g_policy.centre_2d && !g_policy.side_2d && strcmp(v, "auto") != 0)
            fprintf(stderr, "D3D8 display: RECOMP_WIDESCREEN_2D=%s is neither auto, side, nor "
                    "centre; using auto\n", v);

        if (g_policy.widescreen) {
            /* What else widescreen takes for this title is resolved beside
             * the settings (recomp_widescreen_resolve); said here because
             * a stretched picture is the first thing anyone asks about.
             * As known now: a title that widens its own camera says so
             * later, at its first camera (xbox_D3D8ClaimHorPlus). */
            RecompWidescreen w;
            const char *what;

            recomp_widescreen_resolve(&w);
            if (w.hor_plus_named)
                what = w.hor_plus != 1.0
                     ? "hor_plus is set, so the camera is widened by that."
                     : "hor_plus is set to leave the camera alone, so a title with no "
                       "16:9 mode of its own will look stretched.";
            else if (w.mode == RECOMP_WIDE_HOR_PLUS)
                what = "This title has no 16:9 mode of its own, so its camera is "
                       "widened to match (Hor+).";
            else if (w.mode == RECOMP_WIDE_NATIVE)
                what = "This title has a 16:9 mode of its own.";
            else
                what = "Nothing has said whether this title has a 16:9 mode of its own: "
                       "one without draws 4:3 and will look stretched until its project "
                       "says so (recomp_title_widescreen) or hor_plus is set.";
            fprintf(stderr, "D3D8 display: widescreen, so the title's frame is presented "
                    "at 16:9. %s%s\n", what,
                    recomp_widescreen_title_own_2d()
                        ? " Its 2D is laid out for 16:9 by the title and left alone."
                        : g_policy.centre_2d ? " All 2D but whole-screen passes is kept at 4:3."
                                             : "");
        }
        if (g_policy.anisotropy >= 1)
            fprintf(stderr, "D3D8 display: anisotropic filtering forced to %ux where the "
                    "title filters linearly\n", g_policy.anisotropy);
    }
    return &g_policy;
}

/* Widescreen by screen. A 4:3-only title that has been widened can have
 * screens that should not be: TimeSplitters 2's front end is laid out
 * for 4:3 and mixes 3D backdrops with 2D panels, so neither stretching
 * it nor squeezing its 2D leaves it right, while its levels are fine at
 * 16:9. The title project knows which screen it is on and says so between
 * frames; the frames it calls 4:3 are shown between bars, their 2D left
 * alone. */
static int      g_title_narrow;
static int      g_title_said, g_last_wide = -1;
static unsigned g_frames;
/* What the title last said, kept apart from the frame-by-frame answer so the
 * automatic one (xbox_D3D8SetWideFramesAuto) can narrow a frame further but
 * never widen one the title called 4:3. Turok: Evolution needs both: its front
 * end is a 3D stage built for 4:3, which only the title can recognise, and
 * its movies are frames with no 3D at all. */
static int      g_title_says_narrow;

void xbox_D3D8SetWideFrames(BOOL wide)
{
    g_title_said = 1;
    g_title_says_narrow = wide ? 0 : 1;
    g_title_narrow = g_title_says_narrow;
}

int d3d8_display_wide_now(void)
{
    return d3d8_display_policy()->widescreen && !g_title_narrow;
}

int d3d8_display_hud_edge_pin(void)
{
    int v;
#if defined(_WIN32)
    v = (int)InterlockedCompareExchange(&g_hud_edge_pin, 0, 0);
#else
    v = __atomic_load_n(&g_hud_edge_pin, __ATOMIC_RELAXED);
#endif
    if (v < 0) {
        d3d8_display_policy();
#if defined(_WIN32)
        v = (int)InterlockedCompareExchange(&g_hud_edge_pin, 0, 0);
#else
        v = __atomic_load_n(&g_hud_edge_pin, __ATOMIC_RELAXED);
#endif
    }
    return v ? 1 : 0;
}

void d3d8_display_set_hud_edge_pin(int on)
{
    int val = on ? 1 : 0;
#if defined(_WIN32)
    InterlockedExchange(&g_hud_edge_pin, (LONG)val);
#else
    __atomic_store_n(&g_hud_edge_pin, val, __ATOMIC_RELEASE);
#endif
    g_policy.hud_edge_pin = val;
}

/* Widescreen by what a frame draws (xbox_D3D8SetWideFramesAuto): whether
 * the frame in hand has drawn anything in perspective onto the screen. */
static int g_auto_wide, g_frame_drew_3d, g_prev_frame_drew_3d;

void xbox_D3D8SetWideFramesAuto(BOOL on)
{
    g_auto_wide = on ? 1 : 0;
}

static void (*g_frame_callback)(void);

void xbox_D3D8SetFrameCallback(void (*fn)(void))
{
    g_frame_callback = fn;
}

void d3d8_display_note_3d_draw(void)
{
    g_frame_drew_3d = 1;
}

int d3d8_display_had_3d(void)
{
    return g_frame_drew_3d || g_prev_frame_drew_3d;
}

void d3d8_display_frame_done(void)
{
    int wide = d3d8_display_wide_now();

    if (g_frame_callback)
        g_frame_callback();

    g_frames++;
    if (g_title_said && d3d8_display_policy()->widescreen && wide != g_last_wide) {
        fprintf(stderr, "D3D8 display: frame %u on at %s\n", g_frames,
                wide ? "16:9" : "4:3");
        g_last_wide = wide;
    }
    /* The next frame takes the shape this one called for. A frame's draws
     * are not all in when it starts, and a screen lasts many frames, so the
     * cost is one frame at each change. */
    if (g_auto_wide) {
        g_title_said = 1;
        g_title_narrow = g_frame_drew_3d && !g_title_says_narrow ? 0 : 1;
    }
    g_prev_frame_drew_3d = g_frame_drew_3d;
    g_frame_drew_3d = 0;
}

void d3d8_display_scene_size(UINT guest_w, UINT guest_h,
                             UINT *scene_w, UINT *scene_h)
{
    const D3D8DisplayPolicy *p = d3d8_display_policy();
    UINT s = p->scale ? p->scale : 2u;

    if (scene_w) *scene_w = guest_w * s;
    if (scene_h) *scene_h = guest_h * s;
}

void d3d8_display_scene_size_for_display(UINT guest_w, UINT guest_h,
                                         UINT disp_w, UINT disp_h,
                                         UINT *scene_w, UINT *scene_h)
{
    const D3D8DisplayPolicy *p = d3d8_display_policy();

    if (p->match_display && disp_w >= guest_w && disp_h >= guest_h) {
        UINT shape_w = p->widescreen ? 16u : guest_w;
        UINT shape_h = p->widescreen ? 9u  : guest_h;
        D3D8DisplayFit fit = d3d8_display_fit(shape_w, shape_h, disp_w, disp_h);
        UINT w = fit.w, h = fit.h;
        /* Keep absurdly high-DPI phone panels bounded at 1440p max while
         * preserving exact 1:1 on 720p/1080p/1440p displays. */
        if (h > 1440u) {
            w = (UINT)(((uint64_t)w * 1440u) / h);
            h = 1440u;
        }
        w &= ~1u;
        h &= ~1u;
        if (w < guest_w) w = guest_w;
        if (h < guest_h) h = guest_h;
        fprintf(stderr, "D3D8 display: display-matched scene %ux%u (display %ux%u)\n",
                w, h, disp_w, disp_h);
        if (scene_w) *scene_w = w;
        if (scene_h) *scene_h = h;
        return;
    }
    d3d8_display_scene_size(guest_w, guest_h, scene_w, scene_h);
}

void d3d8_display_output_shape(UINT scene_w, UINT scene_h,
                               UINT *shape_w, UINT *shape_h)
{
    if (d3d8_display_wide_now()) {
        /* The frame is anamorphic: the title squeezed a 16:9 view into
         * whatever buffer it renders to, and the display is meant to
         * stretch it back. Presenting it at its own shape would be the
         * squeeze left in. */
        if (shape_w) *shape_w = 16;
        if (shape_h) *shape_h = 9;
    } else {
        if (shape_w) *shape_w = scene_w;
        if (shape_h) *shape_h = scene_h;
    }
}

/* The widescreen setting, not d3d8_display_wide_now: a window lasts the
 * whole run, and the screens a title calls 4:3 are shown in it between
 * bars. */
void xbox_D3D8DefaultWindowSize(UINT guest_w, UINT guest_h, UINT *width, UINT *height)
{
    int w, h;

    recomp_window_size((int)guest_w, (int)guest_h, d3d8_display_policy()->widescreen,
                       &w, &h);
    if (width)  *width = (UINT)w;
    if (height) *height = (UINT)h;
}

D3D8DisplayFit d3d8_display_fit(UINT shape_w, UINT shape_h, UINT bb_w, UINT bb_h)
{
    D3D8DisplayFit f;

    f.x = f.y = 0;
    f.w = bb_w;
    f.h = bb_h;
    if (!shape_w || !shape_h || !bb_w || !bb_h)
        return f;

    /* Compare shapes in integers: shape_w/shape_h against bb_w/bb_h. */
    if ((uint64_t)shape_w * bb_h > (uint64_t)bb_w * shape_h) {
        /* The window is taller than the picture: bars above and below. */
        f.h = (UINT)(((uint64_t)bb_w * shape_h) / shape_w);
        if (!f.h) f.h = 1;
        f.y = (bb_h - f.h) / 2;
    } else if ((uint64_t)shape_w * bb_h < (uint64_t)bb_w * shape_h) {
        /* The window is wider: bars to the left and right. */
        f.w = (UINT)(((uint64_t)bb_h * shape_w) / shape_h);
        if (!f.w) f.w = 1;
        f.x = (bb_w - f.w) / 2;
    }
    return f;
}

/* ================================================================
 * Resolve
 * ================================================================ */

/* origin: where the picture starts inside the back buffer, subtracted
 * because SV_Position counts from the buffer's corner and not the
 * viewport's. ratio: scene texels per output pixel. texel: one over the
 * scene size, for normalised sampling.
 *
 * TAPS x TAPS bilinear samples spread across each output pixel's
 * footprint. Bilinear rather than Load so a ratio that is not a whole
 * number -- which is most window sizes -- still resolves smoothly, and so
 * a window larger than the scene magnifies cleanly instead of blocking
 * up. At a whole-number ratio with taps to match, this is the box filter
 * that makes the supersampling exact. */
typedef struct {
    float ndc_x0, ndc_y0, ndc_x1, ndc_y1;     /* p: fit rect in logical NDC */
    float ratio_x, ratio_y, texel_x, texel_y; /* q: scene/fit ratio, 1/scene_wh */
    float inv_taps, gamma, rot, pad;          /* r: 1/(TAPS*TAPS), gamma_on, rot_deg */
} ResolveConstants;

static const char kSource[] =
    "cbuffer Resolve : register(b7) { float4 p; float4 q; float4 r; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VSOut vs_main(uint id : SV_VertexID) {\n"
    "    float2 c = float2(id & 1, id >> 1);\n"
    "    float2 lp = float2(lerp(p.x, p.z, c.x), lerp(p.y, p.w, c.y));\n"
    "    float2 rp = lp;\n"
    "    if (r.z > 45.0 && r.z < 135.0)       rp = float2( lp.y, -lp.x);\n"
    "    else if (r.z > 135.0 && r.z < 225.0) rp = float2(-lp.x, -lp.y);\n"
    "    else if (r.z > 225.0)                rp = float2(-lp.y,  lp.x);\n"
    "    VSOut o;\n"
    "    o.pos = float4(rp, 0, 1);\n"
    "    o.uv  = c;\n"
    "    return o;\n"
    "}\n"
    "Texture2D<float4> scene : register(t9);\n"
    "Texture2D<float4> ramp : register(t10);\n"
    "SamplerState smp : register(s9);\n"
    "float4 ps_main(VSOut i) : SV_Target {\n"
    "#if TAPS == 1\n"
    "    float4 c = scene.SampleLevel(smp, i.uv, 0);\n"
    "#else\n"
    "    float2 base = i.uv / q.zw - 0.5 * q.xy;\n"
    "    float2 step = q.xy / TAPS;\n"
    "    float4 sum = 0;\n"
    "    [unroll] for (int y = 0; y < TAPS; y++)\n"
    "        [unroll] for (int x = 0; x < TAPS; x++)\n"
    "            sum += scene.SampleLevel(smp,\n"
    "                       (base + (float2(x, y) + 0.5) * step) * q.zw, 0);\n"
    "    float4 c = sum * r.x;\n"
    "#endif\n"
    /* The title's gamma ramp (d3d8_display_set_gamma), as the console's DAC
     * applies it at scan-out: each channel looked up in its own column. */
    "    if (r.y > 0.5) {\n"
    "        int3 k = int3(saturate(c.rgb) * 255.0 + 0.5);\n"
    "        c.rgb = float3(ramp.Load(int3(k.r, 0, 0)).r, ramp.Load(int3(k.g, 0, 0)).g,\n"
    "                       ramp.Load(int3(k.b, 0, 0)).b);\n"
    "    }\n"
    "    return c;\n"
    "}\n";

static struct {
    RhiShader      *vs;
    RhiShader      *ps;
    RhiBuffer      *cb;
    RhiBlendState  *blend;
    RhiDepthState  *depth;
    RhiRasterState *raster;
    RhiSampler     *sampler;
    RhiImage       *ramp_img;           /* 256x1: the gamma ramp, R G B in place */
    RhiView        *ramp_view;
    UINT            taps;                /* what the shaders were built for */
    int             tried, failed;
} g;

/* The title's gamma ramp (D3DDevice_SetGammaRamp, hle_d3d8.c). The console
 * applies it in the DAC as each frame is scanned out, so nothing drawn
 * shows it and only the present can; an identity ramp costs nothing. */
static struct {
    uint8_t rgba[256 * 4];
    int     on, dirty;
} g_gamma;

void d3d8_display_set_gamma(const uint8_t red[256], const uint8_t green[256],
                            const uint8_t blue[256])
{
    int i, identity = 1;

    for (i = 0; i < 256; i++) {
        g_gamma.rgba[i * 4 + 0] = red[i];
        g_gamma.rgba[i * 4 + 1] = green[i];
        g_gamma.rgba[i * 4 + 2] = blue[i];
        g_gamma.rgba[i * 4 + 3] = 0xFF;
        if (red[i] != i || green[i] != i || blue[i] != i)
            identity = 0;
    }
    g_gamma.on = !identity;
    g_gamma.dirty = 1;
}

/* The ramp as a texture the resolve reads, made and refilled here, on the
 * thread that presents. 1 when it should be applied. */
static int gamma_ready(void)
{
    if (!g_gamma.on)
        return 0;
    if (!g.ramp_img) {
        RhiImageDesc d;
        memset(&d, 0, sizeof d);
        d.type = RHI_IMAGE_2D;
        d.width = 256;
        d.height = 1;
        d.depth = 1;
        d.mip_levels = 1;
        d.format = RHI_FORMAT_R8G8B8A8_UNORM;
        d.samples = 1;
        d.usage = RHI_USAGE_DEFAULT;
        d.bind = RHI_BIND_SAMPLED;
        if (!(g.ramp_img = rhi_image_create(&d, NULL)) ||
            !(g.ramp_view = rhi_view_create(g.ramp_img, RHI_VIEW_SAMPLED, NULL))) {
            g_gamma.on = 0;
            return 0;
        }
        g_gamma.dirty = 1;
    }
    if (g_gamma.dirty) {
        rhi_image_update(g.ramp_img, 0, NULL, g_gamma.rgba, 256 * 4, 256 * 4);
        g_gamma.dirty = 0;
    }
    return 1;
}

static void fail(const char *what)
{
    g.failed = 1;
    fprintf(stderr, "D3D8 display: %s failed; the scene cannot be "
            "resolved and the window will stay blank\n", what);
    fflush(stderr);
}

static RhiShader *compile_one(uint32_t stage, const char *entry, const char *target,
                              const RhiMacro *macros)
{
    RhiShaderSource src;
    RhiShader *s;
    char err[2048];

    memset(&src, 0, sizeof src);
    src.hlsl = kSource;
    src.len = sizeof kSource - 1;
    src.name = "display_resolve";
    src.macros = macros;
    src.entry = entry;
    src.target = target;
    s = rhi_shader_create(stage, &src, err, sizeof err);
    if (!s) {
        if (err[0])
            fprintf(stderr, "D3D8 display: %s\n", err);
        fail("shader creation");
    }
    return s;
}

static int create(UINT taps)
{
    RhiMacro macros[2];
    char taps_text[16];
    RhiBufferDesc bd;
    RhiBlendDesc bl;
    RhiDepthDesc ds;
    RhiRasterDesc rd;
    RhiSamplerDesc sm;

    if (g.failed) return 0;
    if (g.tried && g.taps == taps) return g.ps != NULL;
    if (!rhi_device_ready()) { g.failed = 1; return 0; }

    /* The tap count follows the window, not the scale: a window of a
     * different shape from the scene gets a different ratio, and one
     * that is resized gets a new one mid-run. Rebuild the two shaders
     * for it and keep everything else. */
    if (g.tried) {
        rhi_shader_destroy(g.vs); g.vs = NULL;
        rhi_shader_destroy(g.ps); g.ps = NULL;
    }
    g.tried = 1;
    g.taps = taps;

    snprintf(taps_text, sizeof taps_text, "%u", taps);
    macros[0].name = "TAPS";
    macros[0].value = taps_text;
    macros[1].name = NULL;
    macros[1].value = NULL;

    if (!(g.vs = compile_one(RHI_STAGE_VERTEX, "vs_main", "vs_4_0", macros))) return 0;
    if (!(g.ps = compile_one(RHI_STAGE_PIXEL, "ps_main", "ps_4_0", macros))) return 0;

    if (g.cb)
        return 1;                       /* rebuild: the rest already exists */

    memset(&bd, 0, sizeof bd);
    bd.size = sizeof(ResolveConstants);
    bd.usage = RHI_USAGE_DYNAMIC;
    bd.bind = RHI_BIND_UNIFORM;
    bd.cpu_access = RHI_CPU_WRITE;
    if (!(g.cb = rhi_buffer_create(&bd, NULL))) { fail("CreateBuffer"); return 0; }

    /* Opaque, depthless, unculled: this pass replaces the target. */
    memset(&bl, 0, sizeof bl);
    bl.write_mask = RHI_WRITE_ALL;
    if (!(g.blend = rhi_blend_state_create(&bl))) { fail("CreateBlendState"); return 0; }

    memset(&ds, 0, sizeof ds);
    if (!(g.depth = rhi_depth_state_create(&ds))) { fail("CreateDepthStencilState"); return 0; }

    memset(&rd, 0, sizeof rd);
    rd.fill = RHI_FILL_SOLID;
    rd.cull = RHI_CULL_NONE;
    rd.depth_clip = 1;
    if (!(g.raster = rhi_raster_state_create(&rd))) { fail("CreateRasterizerState"); return 0; }

    memset(&sm, 0, sizeof sm);
    sm.filter = RHI_FILTER_LINEAR;
    sm.address_u = sm.address_v = sm.address_w = RHI_ADDRESS_CLAMP;
    sm.compare = RHI_CMP_NEVER;
    sm.max_lod = 3.402823466e+38f;          /* D3D11_FLOAT32_MAX */
    if (!(g.sampler = rhi_sampler_create(&sm))) { fail("CreateSamplerState"); return 0; }

    return 1;
}

HRESULT d3d8_display_resolve(RhiView *scene, UINT scene_w, UINT scene_h,
                             RhiView *out, D3D8DisplayFit fit)
{
    RhiOutputState saved;
    RhiViewport vp;
    RhiImageDesc out_desc;
    float blend_factor[4] = { 1, 1, 1, 1 };
    UINT taps;
    uint32_t rot, phys_w, phys_h, log_w, log_h;
    int full_cover;
    void *mapped;

    if (!scene || !out || !fit.w || !fit.h || !scene_h)
        return E_INVALIDARG;

    /* Square taps, from the vertical ratio: the horizontal one is the
     * same whenever the fit preserved the scene's shape, which it does,
     * and averaging a non-square block would soften one axis more than
     * the other. Rounded rather than truncated so a ratio just under a
     * whole number keeps the taps that ratio deserves. */
    taps = (scene_h + fit.h / 2) / fit.h;
    if (taps < 1) taps = 1;
    if (taps > 8) taps = 8;
    if (!create(taps)) return E_FAIL;

    rot = rhi_swapchain_transform();
    rhi_image_get_desc(rhi_view_image(out), &out_desc);
    phys_w = out_desc.width  ? out_desc.width  : (fit.x * 2 + fit.w);
    phys_h = out_desc.height ? out_desc.height : (fit.y * 2 + fit.h);
    log_w  = (rot == 90u || rot == 270u) ? phys_h : phys_w;
    log_h  = (rot == 90u || rot == 270u) ? phys_w : phys_h;
    if (!log_w) log_w = fit.w;
    if (!log_h) log_h = fit.h;
    full_cover = (fit.x == 0 && fit.y == 0 && fit.w >= log_w && fit.h >= log_h);

    rhi_output_save(&saved);

    if ((mapped = rhi_buffer_map(g.cb, RHI_MAP_WRITE_DISCARD)) != NULL) {
        ResolveConstants c;
        c.ndc_x0  = -1.0f + 2.0f * (float)fit.x / (float)log_w;
        c.ndc_y0  =  1.0f - 2.0f * (float)fit.y / (float)log_h;
        c.ndc_x1  = -1.0f + 2.0f * (float)(fit.x + fit.w) / (float)log_w;
        c.ndc_y1  =  1.0f - 2.0f * (float)(fit.y + fit.h) / (float)log_h;
        c.ratio_x = (float)scene_w / (float)fit.w;
        c.ratio_y = (float)scene_h / (float)fit.h;
        c.texel_x = 1.0f / (float)scene_w;
        c.texel_y = 1.0f / (float)scene_h;
        c.inv_taps = 1.0f / (float)(taps * taps);
        c.gamma   = gamma_ready() ? 1.0f : 0.0f;
        c.rot     = (float)rot;
        c.pad     = 0.0f;
        memcpy(mapped, &c, sizeof c);
        rhi_buffer_unmap(g.cb);
    }

    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = (float)phys_w;
    vp.height = (float)phys_h;
    vp.min_depth = 0.0f;
    vp.max_depth = 1.0f;
    rhi_set_render_target(out, NULL);
    /* Clear only when pillarbox/letterbox bars are visible; full-screen 16:9
     * frames overwrite every swapchain pixel and use LOAD_OP_DONT_CARE. */
    if (!full_cover) {
        float black[4] = { 0, 0, 0, 1 };
        rhi_clear_color(out, black);
    }
    rhi_set_viewports(1, &vp);
    rhi_set_vertex_layout(NULL);
    rhi_set_topology(RHI_TOPOLOGY_TRIANGLE_STRIP);
    rhi_set_shader(RHI_STAGE_VERTEX, g.vs);
    rhi_set_shader(RHI_STAGE_PIXEL, g.ps);
    rhi_set_uniform_buffers(RHI_STAGE_VERTEX, 7, 1, &g.cb);
    rhi_set_uniform_buffers(RHI_STAGE_PIXEL, 7, 1, &g.cb);
    rhi_set_textures(9, 1, &scene);
    rhi_set_textures(10, 1, g_gamma.on ? &g.ramp_view : &scene);   /* bound either way */
    rhi_set_samplers(9, 1, &g.sampler);
    rhi_set_blend_state(g.blend, blend_factor, 0xFFFFFFFF);
    rhi_set_depth_state(g.depth, 0);
    rhi_set_raster_state(g.raster);
    rhi_draw(4, 0);

    /* The scene must not stay bound as a shader input: it is the render
     * target again as soon as the next frame starts. */
    {
        RhiView *none = NULL;
        rhi_set_textures(9, 1, &none);
        rhi_set_textures(10, 1, &none);
    }
    rhi_output_restore(&saved);
    return S_OK;
}

void d3d8_display_shutdown(void)
{
    rhi_shader_destroy(g.vs);            g.vs = NULL;
    rhi_shader_destroy(g.ps);            g.ps = NULL;
    rhi_buffer_destroy(g.cb);            g.cb = NULL;
    rhi_blend_state_destroy(g.blend);    g.blend = NULL;
    rhi_depth_state_destroy(g.depth);    g.depth = NULL;
    rhi_raster_state_destroy(g.raster);  g.raster = NULL;
    rhi_sampler_destroy(g.sampler);      g.sampler = NULL;
    rhi_view_destroy(g.ramp_view);       g.ramp_view = NULL;
    rhi_image_destroy(g.ramp_img);       g.ramp_img = NULL;
    g.tried = 0;
    g.failed = 0;
}

