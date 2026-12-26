/* Freestanding x86 payload v3:
 *  - Per-Monitor V2 DPI awareness + scaled window startup
 *  - D3D9 GPU filter locked to Sharp Super-xBR (no CAS, controlled by native Options HD toggle)
 *  - 5-row native options menu (encounter grace + upscale toggles, both default ON)
 *  - Fix scene 288 (NanShao outskirts) two foreground grass-bush Z-order bugs
 *  - Opaque-weighted RGB565 bilinear scaled RLE sprite blit (0x0048ba20 -> HookScaledRleBlit)
 */
typedef unsigned char  uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int   uint32_t;
typedef short          int16_t;
typedef int            int32_t;
typedef int            intptr_t;
int _fltused = 0x9875;
#include "gpu_compositor_shaders_v1.h"
#ifdef V2_MAP_BRIDGE_VA
#include "map_hd_shaders_v1.h"
#include "v2_map_gpu_bridge.h"
#endif

#define DLLEXPORT __declspec(dllexport)

typedef void* (__stdcall *FnGetModuleHandleW)(const uint16_t* name);
typedef void* (__stdcall *FnSetProcessDpiAwarenessContext)(void* value);
typedef int (__stdcall *FnSetProcessDPIAware)(void);
typedef unsigned int (__stdcall *FnGetDpiForSystem)(void);
typedef short (__stdcall *FnGetAsyncKeyState)(int vKey);
typedef void* (__stdcall *FnGetForegroundWindow)(void);
typedef int (__stdcall *DevTestCoopFn)(void* dev);

typedef void* (__cdecl *FnSdlCreateWindow)(const char*, int, int, int, int, uint32_t);
typedef int (__cdecl *FnSdlRenderCopy)(void*, void*, const void*, const void*);
typedef int (__cdecl *FnSdlRenderClear)(void*);
typedef int (__cdecl *FnSdlSetRenderTarget)(void*, void*);
typedef int (__cdecl *FnSdlGetRendererOutputSize)(void*, int*, int*);
typedef void (__cdecl *FnSdlRenderGetLogicalSize)(void*, int*, int*);
typedef void* (__cdecl *FnSdlCreateTexture)(void*, uint32_t, int, int, int);
typedef void (__cdecl *FnSdlDestroyTexture)(void*);
typedef void* (__cdecl *FnSdlRenderGetD3D9Device)(void*);
typedef void* (__cdecl *FnSdlGetKeyboardFocus)(void);
typedef uint32_t (__cdecl *FnSdlGetMouseState)(int*, int*);
typedef int (__cdecl *FnSdlGetWindowGrab)(void*);
typedef void (__cdecl *FnSdlSetWindowGrab)(void*, int);
typedef const char* (__cdecl *FnSdlGetHint)(const char*);
typedef void (__cdecl *FnSdlGetWindowSize)(void*, int*, int*);

/* IDirect3DDevice9 COM vtable methods (verified against Win10 SDK d3d9.h) */
typedef uint32_t (__stdcall *ComReleaseFn)(void* self);
typedef int (__stdcall *DevSetRenderTargetFn)(void* dev, uint32_t idx, void* surf);
typedef int (__stdcall *DevGetRenderTargetFn)(void* dev, uint32_t idx, void** psurf);
typedef int (__stdcall *DevSetViewportFn)(void* dev, const void* vp);
typedef int (__stdcall *DevSetRenderStateFn)(void* dev, uint32_t state, uint32_t val);
typedef int (__stdcall *DevCreateStateBlockFn)(void* dev, uint32_t type, void** psb);
typedef int (__stdcall *DevSetTextureFn)(void* dev, uint32_t stage, void* tex);
typedef int (__stdcall *DevSetSamplerStateFn)(void* dev, uint32_t stage, uint32_t type, uint32_t val);
typedef int (__stdcall *DevDrawPrimitiveUPFn)(void* dev, uint32_t type, uint32_t count, const void* data, uint32_t stride);
typedef int (__stdcall *DevSetFvfFn)(void* dev, uint32_t fvf);
typedef int (__stdcall *DevSetVertexShaderFn)(void* dev, void* vs);
typedef int (__stdcall *DevCreatePixelShaderFn)(void* dev, const void* func, void** pps);
typedef int (__stdcall *DevSetPixelShaderFn)(void* dev, void* ps);
typedef int (__stdcall *DevSetPixelShaderConstFFn)(void* dev, uint32_t reg, const float* data, uint32_t vec4s);
typedef int (__stdcall *SurfGetContainerFn)(void* surf, const void* riid, void** ppv);
typedef int (__stdcall *SbOpFn)(void* sb);

typedef void* (__stdcall *FnVirtualAlloc)(void* addr, uint32_t size, uint32_t flAllocType, uint32_t flProtect);
typedef int (__cdecl *FnSdlUpdateTexture)(void*, const void*, const void*, int);
typedef int (__cdecl *FnSdlSetTextureBlendMode)(void*, int);
typedef int (__stdcall *DevSetScissorRectFn)(void* dev, const void* rect);
typedef struct { int32_t x, y, w, h; } SdlRect;
typedef struct { int32_t left, top, right, bottom; } WinRect;

typedef struct {
    uint32_t X, Y, Width, Height;
    float MinZ, MaxZ;
} D3DViewport9;

/* Mutable globals in merged .text (ERW section) */
static uint32_t g_duration = 10000;
static uint32_t g_xbr_enabled = 1;
static uint32_t g_filter_mode = 2; /* locked to 2=Sharp Super-xBR (no CAS) */
static uint32_t g_f9_prev = 0;
static uint32_t g_loaded = 0;
static uint32_t g_save_error = 0;
static uint32_t g_widgets_loaded = 0;
static uint32_t g_dpi_initialized = 0;
static int32_t  g_row_ids[5] = { -1, -1, -1, -1, -1 };
static int32_t  g_sw_ids[4]  = { -1, -1, -1, -1 };

static uint32_t g_apis_resolved = 0;
static FnGetAsyncKeyState         g_fnGetAsyncKeyState = 0;
static FnGetForegroundWindow      g_fnGetForegroundWindow = 0;
static FnSdlRenderGetD3D9Device   g_fnGetD3D9Device = 0;
static FnSdlSetRenderTarget       g_fnSetRenderTarget = 0;
static FnSdlGetRendererOutputSize g_fnGetOutputSize = 0;
static FnSdlRenderGetLogicalSize g_fnGetLogicalSize = 0;
static FnSdlCreateTexture         g_fnCreateTexture = 0;
static FnSdlRenderClear           g_fnRenderClear = 0;
static FnSdlDestroyTexture        g_fnDestroyTexture = 0;
static uint32_t                   g_inp_apis_resolved = 0;
static FnSdlGetKeyboardFocus      g_fnGetKeyboardFocus = 0;
static FnSdlGetMouseState         g_fnGetMouseState = 0;
static FnSdlGetWindowGrab         g_fnGetWindowGrab = 0;
static FnSdlSetWindowGrab         g_fnSetWindowGrab = 0;
static FnSdlGetHint               g_fnGetHint = 0;
static FnSdlGetWindowSize         g_fnGetWindowSize = 0;
static void*                      g_grab_owned = 0;
static int                        g_grab_prior = 0;
static volatile uint32_t g_in_map_objs = 0;
static volatile uint32_t g_map_frame_open = 0;
static volatile uint32_t g_gpu_frame_active = 0;
static volatile uint32_t g_gpu_frame_abort = 0;
static volatile uint32_t g_last_boost = 0;
static volatile uint32_t g_mirror_to_mid = 0;
static int32_t g_screen_tint_r = 0;
static int32_t g_screen_tint_g = 0;
static int32_t g_screen_tint_b = 0;
static uint32_t g_screen_ripple_active = 0;
static uint32_t g_screen_ripple_phase = 0;
static uint32_t g_night_711_drawn_early = 0;
typedef struct {
    void* self;
    void* surf;
    int32_t x, y, w, h;
    int32_t ax, ay;
    uint8_t layer;
    uint8_t pad0, pad1, pad2;
} SurfCmd;
static SurfCmd  g_surf_cmds[64];
static uint32_t g_surf_count = 0;
static int32_t  g_heap_ready = 0;

typedef struct {
    const uint8_t* src;
    int32_t x, y, w, h;
    uint32_t flags;
    int32_t piv_x, piv_y, scale_x, scale_y, skew;
    int32_t tint_r, tint_g, tint_b, alpha_lvl;
    int32_t clip_x, clip_y, clip_w, clip_h;
    uint32_t boost;
    uint32_t fp0, fp1, fp2;
    uint8_t is_scaled, is_tint, is_alpha, blend_mode;
    uint8_t wave_mode, wave_phase, wave_pad0, wave_pad1;
} SpriteCmd;

typedef struct {
    const uint8_t* src;
    uint32_t fp0, fp1, fp2;
    int32_t ax, ay, w, h;
} AtlasEntry;

static uint8_t*    g_bg_640 = 0;
static uint8_t*    g_mid_640 = 0;
static uint8_t*    g_rgba_tmp = 0;
static uint8_t*    g_rgba_dil = 0;
static SpriteCmd*  g_cmds = 0;
static uint32_t    g_cmd_count = 0;
static AtlasEntry* g_atlas = 0;
static AtlasEntry* g_atlas_xbr = 0;
static int32_t*    g_cmd_ax = 0;
static int32_t*    g_cmd_ay = 0;
static int32_t*    g_cmd_ax2 = 0;
static int32_t*    g_cmd_ay2 = 0;
static uint8_t*    g_cmd_xbr_dirty = 0;
static uint32_t    g_atlas_count = 0;
static int32_t     g_shelf_x = 0, g_shelf_y = 0, g_shelf_h = 0;
static int32_t     g_atlas_needs_clear = 1;
static uint32_t    g_atlas_xbr_count = 0;
static int32_t     g_shelf2_x = 0, g_shelf2_y = 0, g_shelf2_h = 0;
static int32_t     g_atlas_xbr_needs_clear = 1;
static uint32_t    g_atlas_xbr_mode = 0xffffffffu;

static FnSdlUpdateTexture       g_fnUpdateTexture = 0;
static FnSdlSetTextureBlendMode g_fnSetBlendMode = 0;
static void* g_tex_bg_s = 0;
static void* g_tex_bg = 0;
static void* g_tex_mid_s = 0;
static void* g_tex_mid = 0;
static void* g_tex_atlas_s = 0;
static void* g_tex_atlas = 0;
static void* g_tex_atlas_xbr = 0;
static void* g_tex_surf_s = 0;
static void* g_tex_surf = 0;
static void* g_ps_sprite = 0;
static void* g_ps_overlay = 0;
static void* g_ps_spr_xbr1 = 0;
static void* g_ps_spr_xbr2 = 0;
static void* g_ps_bg_cas = 0;
static void* g_ps_tint = 0;
static void* g_ps_ripple = 0;
static void* g_ps_ov_extract = 0;
static void* g_ps_surf = 0;
static void* g_ps_vanilla_alpha = 0;
static void* g_tex_post = 0;
static int32_t g_post_ow = 0;
static int32_t g_post_oh = 0;
static uint32_t g_atlas_lost = 0;
static uint32_t g_last_scene_id = 0xffffffffu;
static void* g_last_d3d_atl = 0;
static void* g_last_d3d_atlx = 0;
static int32_t g_last_ow = 0;
static int32_t g_last_oh = 0;
static void* g_last_fg_hwnd = 0;


static void* g_cached_ren = 0;
static void* g_tex_src = 0;
static void* g_tex_p1 = 0;
static void* g_tex_p2 = 0;
static void* g_cached_dev = 0;
static void* g_ps1 = 0;
static void* g_ps2 = 0;
static void* g_ps3 = 0;
#ifdef V2_MAP_BRIDGE_VA
typedef struct {
    void*    tex_hd;
    void*    surf_ptr;
    uint16_t w, h;
    void*    tex_fog;
    uint16_t fw, fh;
    uint32_t fog_gen;
    uint16_t flags;
    uint16_t pad;
} MapGpuSlot;

static void*      g_ps_map_copy = 0;
static void*      g_ps_map_fog  = 0;
static MapGpuSlot g_map_slots[V2_MAX_DRAW_CMDS];
static uint32_t   g_map_gpu_page_gen = 0xffffffffu;
static uint32_t   g_map_gpu_lost = 0u;
static uint8_t*   g_map_conv_buf = 0;
static int32_t    g_map_last_ow = 0;
static int32_t    g_map_last_oh = 0;
static void*      g_map_last_fg_hwnd = 0;
#endif

static const uint16_t kUser32W[] = { 'u','s','e','r','3','2','.','d','l','l', 0 };
static const uint16_t kSdl2W[]   = { 'S','D','L','2','.','d','l','l', 0 };
static const uint16_t kK32W[]    = { 'k','e','r','n','e','l','3','2','.','d','l','l', 0 };

static const uint8_t kIidIDirect3DTexture9[16] = {
    0x27, 0x12, 0xc3, 0x85, 0xe5, 0x3d, 0x00, 0x4f,
    0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5
};

static const float kQuad1280[24] = {
     -0.5f,   -0.5f, 0.0f, 1.0f, 0.0f, 0.0f,
    1279.5f,  -0.5f, 0.0f, 1.0f, 1.0f, 0.0f,
     -0.5f,  959.5f, 0.0f, 1.0f, 0.0f, 1.0f,
    1279.5f, 959.5f, 0.0f, 1.0f, 1.0f, 1.0f,
};

static const float kConstP1Base[8] = {
     640.0f, 480.0f, 1.0f /  640.0f, 1.0f / 480.0f,
    1280.0f, 960.0f, 1.0f / 1280.0f, 1.0f / 960.0f,
};

static const float kConstP2Base[4] = {
    1280.0f, 960.0f, 1.0f / 1280.0f, 1.0f / 960.0f,
};

static const float kParamSoftP1[4]  = { 0.50f, 0.06f,     0.30f, 0.0f };
static const float kParamSoftP2[4]  = { 0.50f, 0.09f,     0.30f, 0.0f };
static const float kParamSharpP1[4] = { 0.08f, 0.129633f, 0.00f, 0.0f };
static const float kParamSharpP2[4] = { 0.08f, 0.175068f, 0.00f, 0.0f };

static const char* const kRowNames[5] = {
    "np_opt5_row_0.png",
    "np_opt5_row_1.png",
    "np_opt5_row_2.png",
    "np_opt5_row_3.png",
    "np_opt5_row_4.png",
};

static const char* const kSwNames[4] = {
    "np_opt5_on_n.png",
    "np_opt5_on_s.png",
    "np_opt5_off_n.png",
    "np_opt5_off_s.png",
};

static int str_eq_a(const char* a, const char* b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == *b;
}

static void* find_pe_export(void* mod, const char* target) {
    const uint8_t* base = (const uint8_t*)mod;
    uint32_t e_lfanew;
    const uint8_t* nt;
    uint32_t exp_rva, exp_sz;
    const uint8_t* exp;
    uint32_t num_names, fn_rva, nm_rva, ord_rva;
    const uint32_t *fns, *nms;
    const uint16_t *ords;
    uint32_t i;

    if (!base) return 0;
    if (base[0] != 'M' || base[1] != 'Z') return 0;
    e_lfanew = *(const uint32_t*)(base + 0x3c);
    nt = base + e_lfanew;
    if (*(const uint32_t*)nt != 0x00004550u) return 0;
    if (*(const uint16_t*)(nt + 0x18) != 0x010bu) return 0;
    exp_rva = *(const uint32_t*)(nt + 0x78);
    exp_sz  = *(const uint32_t*)(nt + 0x7c);
    if (!exp_rva || !exp_sz) return 0;

    exp = base + exp_rva;
    num_names = *(const uint32_t*)(exp + 0x18);
    fn_rva    = *(const uint32_t*)(exp + 0x1c);
    nm_rva    = *(const uint32_t*)(exp + 0x20);
    ord_rva   = *(const uint32_t*)(exp + 0x24);
    fns  = (const uint32_t*)(base + fn_rva);
    nms  = (const uint32_t*)(base + nm_rva);
    ords = (const uint16_t*)(base + ord_rva);

    for (i = 0; i < num_names; i++) {
        const char* sym = (const char*)(base + nms[i]);
        if (str_eq_a(sym, target)) {
            uint32_t rva = fns[ords[i]];
            if (rva >= exp_rva && rva < exp_rva + exp_sz) return 0;
            return (void*)(base + rva);
        }
    }
    return 0;
}

static void* vt_at(void* obj, uint32_t idx) {
    void** vtbl = *(void***)obj;
    return vtbl[idx];
}

static void* open_patch_file(uint32_t is_write) {
    typedef const char* (__fastcall *PathFn)(void*, uint32_t, const char*);
    typedef void* (__cdecl *OpenFn)(const char*, uint32_t, uint32_t, uint32_t, uint32_t);
    const char* path = ((PathFn)0x458d40)((void*)0x5352e0, 0u, "newpal_patch.dat");
    return ((OpenFn)0x458f60)(
        path,
        is_write ? 0x40000000u : 0x80000000u,
        0,
        0,
        is_write ? 2u : 3u
    );
}

static void mirror_legacy_globals(void) {
    *(uint32_t*)0x5e8700 = g_duration;
    *(uint32_t*)0x5e8704 = g_loaded;
}

static void opt5_load(void) {
    typedef void (__cdecl *ReadFn)(void*, void*, uint32_t, uint32_t*);
    typedef uint32_t (__cdecl *CloseFn)(void*);
    void* fp;
    uint32_t buf[4];
    uint32_t count = 0;

    if (g_loaded != 0) return;
    if (*(volatile uint8_t*)0x536ae0 == 0) return;

    g_loaded = 1;
    fp = open_patch_file(0);
    if (!fp) {
        mirror_legacy_globals();
        return;
    }

    buf[0] = 0; buf[1] = 0; buf[2] = 0; buf[3] = 0;
    ((ReadFn)0x459110)(fp, buf, 13, &count);
    ((CloseFn)0x458f40)(fp);

    if (count == 8 && buf[0] == 0x314f504eu) {
        if (buf[1] == 0u || buf[1] == 10000u) {
            g_duration = buf[1];
        }
    } else if (count == 12 && buf[0] == 0x324f504eu) {
        if ((buf[1] == 0u || buf[1] == 10000u) && (buf[2] <= 1u)) {
            g_duration = buf[1];
            g_xbr_enabled = buf[2];
        }
    }
    mirror_legacy_globals();
}

static void opt5_save(void) {
    typedef void (__cdecl *WriteFn)(void*, const void*, uint32_t, uint32_t*);
    typedef uint8_t (__cdecl *CloseFn)(void*);
    void* fp;
    uint32_t buf[3];
    uint32_t count = 0;
    uint8_t ok;

    g_save_error = 1;
    mirror_legacy_globals();
    fp = open_patch_file(1);
    if (!fp) return;

    buf[0] = 0x324f504eu;
    buf[1] = g_duration;
    buf[2] = g_xbr_enabled;
    ((WriteFn)0x459190)(fp, buf, 12, &count);
    ok = ((CloseFn)0x458f40)(fp);
    if (ok && count == 12) {
        g_save_error = 0;
    }
}

DLLEXPORT int __cdecl Opt5Disabled(void) {
    opt5_load();
    if (g_duration == 0u) return 1;
    if (*(uint32_t*)0x56f338 != 4996u) return 0;
    if (!(*(uint8_t*)0x56f7aa & 1u)) return 0;
    if (*(int32_t*)0x56f334 < 0) return 0;
    return 1;
}

/* Fix two grass-bush clumps in scene 288 (NanShao outskirts) placed on foreground layer 2
 * so they sort by Y coordinate with Li Xiaoyao (layer 1) instead of covering his head. */
DLLEXPORT int __cdecl HookMapObjectInsert(void* actor, uint32_t group) {
    typedef int (__cdecl *FnInsert)(void*, uint32_t);
    if (actor && *(uint32_t*)0x53d064 == 288u && group == 1u) {
        uint16_t ax  = *(uint16_t*)((uint8_t*)actor + 4);
        uint16_t ay  = *(uint16_t*)((uint8_t*)actor + 6);
        uint16_t sid = *(uint16_t*)((uint8_t*)actor + 0x42);
        if ((ax == 656u && ay == 671u && sid == 7u) ||
            (ax == 400u && ay == 687u && sid == 9u)) {
            *(uint32_t*)((uint8_t*)actor + 0x0c) &= ~3u;
            group = 0u;
        }
    }
    return ((FnInsert)0x466da0)(actor, group);
}

/* Opaque-weighted RGB565 bilinear RLE scaler state (replaces 0x0048ba20 nearest-neighbor). */
static const uint16_t* g_rle_rows[512];
static uint16_t g_rle_rgb[2][640];
static uint8_t  g_rle_opa[2][640];

static void decode_rle_row(const uint16_t* wp, int32_t w, int slot) {
    volatile uint8_t* opa = g_rle_opa[slot];
    int32_t i, x = 0;
    for (i = 0; i < w; i++) opa[i] = 0;
    while (*wp != 0u) {
        uint16_t cmd = *wp++;
        int32_t span = (int32_t)(cmd & 0x3fffu);
        if ((cmd & 0xc000u) != 0u) {
            x += span;
        } else {
            int32_t end = x + span;
            while (x < end) {
                uint16_t px = *wp++;
                if (x >= 0 && x < w) {
                    g_rle_rgb[slot][x] = px;
                    opa[x] = 1u;
                }
                x++;
            }
        }
    }
}

DLLEXPORT void __cdecl HookScaledRleBlit(int32_t param_1, int32_t param_2, int32_t param_3, int32_t param_4, uint32_t* param_5) {
    typedef void (__cdecl *OrigScaledBlitFn)(int32_t, int32_t, int32_t, int32_t, uint32_t*);
    const uint8_t* src  = *(const uint8_t**)0x00579338;
    uint32_t is_pal8    = *(uint32_t*)0x0057933c;
    uint8_t* fb         = *(uint8_t**)0x00579334;
    int32_t pitch_bytes = *(int32_t*)0x0052daec;
    int32_t clip_x      = *(int32_t*)0x005792f8;
    int32_t clip_y      = *(int32_t*)0x005792fc;
    int32_t clip_w      = *(int32_t*)0x00579300;
    int32_t clip_h      = *(int32_t*)0x00579304;
    int32_t g_piv_x     = *(int32_t*)0x00574e58;
    int32_t g_piv_y     = *(int32_t*)0x00574e5c;
    int32_t scale_x     = *(int32_t*)0x0052d308;
    int32_t scale_y     = *(int32_t*)0x0052d30c;
    int32_t skew        = *(int32_t*)0x00574e54;
    uint32_t boost      = *(volatile uint8_t*)0x005de3f0;

    int32_t flip_x, flip_y, piv_x, piv_y, py, dst_x0, dst_y0, dw, dh;
    int32_t sx_min, sx_max, sy_min, sy_max, num_rows, r;
    const uint8_t* p;
    int32_t cache_y[2];
    int next_slot = 0;
    int32_t sy, sx;

    g_last_boost = boost;

    if (!src || !fb || !param_5 || is_pal8 != 0u || skew != 0 ||
        *(const uint16_t*)src != 0xffffu ||
        scale_x <= 0 || scale_y <= 0 || (scale_x == 1024 && scale_y == 1024) ||
        param_3 <= 0 || param_3 > 640 || param_4 <= 0 || param_4 > 512 || pitch_bytes <= 0) {
        ((OrigScaledBlitFn)0x0048ba20)(param_1, param_2, param_3, param_4, param_5);
        return;
    }

    flip_x = (*param_5 & 1u) ? 1 : 0;
    flip_y = (*param_5 & 2u) ? 1 : 0;
    piv_x = flip_x ? (param_3 - g_piv_x) : g_piv_x;
    piv_y = flip_y ? (param_4 - g_piv_y) : g_piv_y;
    py = flip_y ? ((g_piv_y * 2 - param_4) + param_2) : param_2;
    dst_x0 = (param_1 + piv_x) - ((piv_x * scale_x) / 1024);
    dst_y0 = (py + piv_y)      - ((piv_y * scale_y) / 1024);
    dw = (param_3 * scale_x) / 1024;
    dh = (param_4 * scale_y) / 1024;
    if (dw <= 0 || dh <= 0 || dw > 2048 || dh > 2048) {
        ((OrigScaledBlitFn)0x0048ba20)(param_1, param_2, param_3, param_4, param_5);
        return;
    }

    sx_min = dst_x0 > clip_x ? dst_x0 : clip_x;
    sx_max = (dst_x0 + dw) < (clip_x + clip_w) ? (dst_x0 + dw) : (clip_x + clip_w);
    sy_min = dst_y0 > clip_y ? dst_y0 : clip_y;
    sy_max = (dst_y0 + dh) < (clip_y + clip_h) ? (dst_y0 + dh) : (clip_y + clip_h);
    if (sx_min >= sx_max || sy_min >= sy_max) return;

    p = src + 8;
    num_rows = 0;
    for (r = 0; r < param_4; r++) {
        uint16_t rh = *(const uint16_t*)p;
        uint32_t rb;
        if (rh == 0u) break;
        rb = (uint32_t)(rh & 0x7fffu);
        if (rb < 2u) break;
        g_rle_rows[r] = (const uint16_t*)(p + 2);
        p += rb;
        num_rows++;
    }
    if (num_rows <= 0) {
        ((OrigScaledBlitFn)0x0048ba20)(param_1, param_2, param_3, param_4, param_5);
        return;
    }

    cache_y[0] = -1;
    cache_y[1] = -1;

    for (sy = sy_min; sy < sy_max; sy++) {
        int32_t dy = flip_y ? (dst_y0 + dh - 1 - sy) : (sy - dst_y0);
        int32_t fy = ((dy * 2 + 1) * 131072) / scale_y - 128;
        int32_t iy = fy >> 8;
        uint32_t wy1 = (uint32_t)(fy & 255);
        uint32_t wy0 = 256u - wy1;
        int32_t y0 = iy < 0 ? 0 : (iy >= num_rows ? num_rows - 1 : iy);
        int32_t y1 = (iy + 1) < 0 ? 0 : ((iy + 1) >= num_rows ? num_rows - 1 : (iy + 1));
        int s0, s1;
        uint16_t* dst_row;

        if (cache_y[0] == y0) { s0 = 0; }
        else if (cache_y[1] == y0) { s0 = 1; }
        else {
            s0 = (cache_y[0] == y1) ? 1 : (cache_y[1] == y1 ? 0 : next_slot);
            next_slot = s0 ^ 1;
            decode_rle_row(g_rle_rows[y0], param_3, s0);
            cache_y[s0] = y0;
        }
        if (y1 == y0) { s1 = s0; }
        else if (cache_y[0] == y1) { s1 = 0; }
        else if (cache_y[1] == y1) { s1 = 1; }
        else {
            s1 = s0 ^ 1;
            next_slot = s1 ^ 1;
            decode_rle_row(g_rle_rows[y1], param_3, s1);
            cache_y[s1] = y1;
        }

        dst_row = (uint16_t*)(fb + sy * pitch_bytes);
        for (sx = sx_min; sx < sx_max; sx++) {
            int32_t dx = flip_x ? (dst_x0 + dw - 1 - sx) : (sx - dst_x0);
            int32_t fx = ((dx * 2 + 1) * 131072) / scale_x - 128;
            int32_t ix = fx >> 8;
            uint32_t wx1 = (uint32_t)(fx & 255);
            uint32_t wx0 = 256u - wx1;
            int32_t x0 = ix < 0 ? 0 : (ix >= param_3 ? param_3 - 1 : ix);
            int32_t x1 = (ix + 1) < 0 ? 0 : ((ix + 1) >= param_3 ? param_3 - 1 : (ix + 1));
            uint32_t w00 = g_rle_opa[s0][x0] ? (wx0 * wy0) : 0u;
            uint32_t w10 = g_rle_opa[s0][x1] ? (wx1 * wy0) : 0u;
            uint32_t w01 = g_rle_opa[s1][x0] ? (wx0 * wy1) : 0u;
            uint32_t w11 = g_rle_opa[s1][x1] ? (wx1 * wy1) : 0u;
            uint32_t wt = w00 + w10 + w01 + w11;

            if (wt >= 32768u) {
                uint32_t c00 = g_rle_rgb[s0][x0];
                uint32_t c10 = g_rle_rgb[s0][x1];
                uint32_t c01 = g_rle_rgb[s1][x0];
                uint32_t c11 = g_rle_rgb[s1][x1];
                uint32_t half = wt >> 1;
                uint32_t r = (w00 * (c00 >> 11) + w10 * (c10 >> 11) + w01 * (c01 >> 11) + w11 * (c11 >> 11) + half) / wt;
                uint32_t g = (w00 * ((c00 >> 5) & 63u) + w10 * ((c10 >> 5) & 63u) + w01 * ((c01 >> 5) & 63u) + w11 * ((c11 >> 5) & 63u) + half) / wt;
                uint32_t b = (w00 * (c00 & 31u) + w10 * (c10 & 31u) + w01 * (c01 & 31u) + w11 * (c11 & 31u) + half) / wt;
                if (boost != 0u) {
                    uint32_t br = boost * 3u;
                    r += br; if (r > 31u) r = 31u;
                    g += br * 2u; if (g > 63u) g = 63u;
                    b += br; if (b > 31u) b = 31u;
                }
                dst_row[sx] = (uint16_t)((r << 11) | (g << 5) | b);
            }
        }
    }
}

static void ensure_dpi_aware(void) {
    void* user32;
    FnSetProcessDpiAwarenessContext fnCtx;
    FnSetProcessDPIAware fnLegacy;

    if (g_dpi_initialized) return;
    g_dpi_initialized = 1;
    user32 = (*(FnGetModuleHandleW*)0x50d030)(kUser32W);
    if (!user32) return;
    fnCtx = (FnSetProcessDpiAwarenessContext)find_pe_export(user32, "SetProcessDpiAwarenessContext");
    if (fnCtx) {
        fnCtx((void*)(intptr_t)-4);
        return;
    }
    fnLegacy = (FnSetProcessDPIAware)find_pe_export(user32, "SetProcessDPIAware");
    if (fnLegacy) fnLegacy();
}

DLLEXPORT void __cdecl HookGetDesktopSize(int* out_w, int* out_h) {
    ensure_dpi_aware();
    ((void (__cdecl*)(int*, int*))0x004aab30)(out_w, out_h);
}

DLLEXPORT void __cdecl ComputePhysicalViewport(int32_t ow, int32_t oh, int32_t lw, int32_t lh, const SdlRect* dr, SdlRect* out) {
    int32_t vx = 0, vy = 0, vw = ow, vh = oh;
    if (lw > 0 && lh > 0) {
        float scale, vp_x, vp_y, vp_w, vp_h;
        if ((double)ow * (double)lh > (double)oh * (double)lw) {
            scale = (float)oh / (float)lh;
            vp_h = (float)oh;
            vp_w = (float)lw * scale;
            vp_x = ((float)ow - vp_w) * 0.5f;
            vp_y = 0.0f;
        } else {
            scale = (float)ow / (float)lw;
            vp_w = (float)ow;
            vp_h = (float)lh * scale;
            vp_x = 0.0f;
            vp_y = ((float)oh - vp_h) * 0.5f;
        }
        if (dr) {
            vx = (int32_t)(vp_x + (float)dr->x * scale + 0.5f);
            vy = (int32_t)(vp_y + (float)dr->y * scale + 0.5f);
            vw = (int32_t)((float)dr->w * scale + 0.5f);
            vh = (int32_t)((float)dr->h * scale + 0.5f);
        } else {
            vx = (int32_t)(vp_x + 0.5f);
            vy = (int32_t)(vp_y + 0.5f);
            vw = (int32_t)(vp_w + 0.5f);
            vh = (int32_t)(vp_h + 0.5f);
        }
    } else if (dr) {
        vx = dr->x; vy = dr->y; vw = dr->w; vh = dr->h;
    }
    if (vw <= 0 || vh <= 0) { vx = 0; vy = 0; vw = ow; vh = oh; }
    out->x = vx; out->y = vy; out->w = vw; out->h = vh;
}

DLLEXPORT void* __cdecl HookCreateWindow(const char* title, int x, int y, int w, int h, uint32_t flags) {
    void* user32;
    FnGetDpiForSystem fnGetDpi;
    unsigned int dpi;

    ensure_dpi_aware();
    if (!(flags & 1u) && w == 640 && h == 480) {
        user32 = (*(FnGetModuleHandleW*)0x50d030)(kUser32W);
        if (user32) {
            fnGetDpi = (FnGetDpiForSystem)find_pe_export(user32, "GetDpiForSystem");
            if (fnGetDpi) {
                dpi = fnGetDpi();
                if (dpi > 96u) {
                    w = (int)((640u * dpi + 48u) / 96u);
                    h = (int)((480u * dpi + 48u) / 96u);
                }
            }
        }
    }
    return ((FnSdlCreateWindow)0x509d19)(title, x, y, w, h, flags);
}

static int ensure_sdl_d3d9_apis(void) {
    void* sdl2;
    if (g_apis_resolved) {
        return g_fnGetD3D9Device && g_fnSetRenderTarget && g_fnGetOutputSize &&
               g_fnCreateTexture && g_fnRenderClear && g_fnDestroyTexture &&
               g_fnUpdateTexture && g_fnSetBlendMode;
    }
    g_apis_resolved = 1;
    {
        void* user32 = (*(FnGetModuleHandleW*)0x50d030)(kUser32W);
        if (user32) {
            g_fnGetAsyncKeyState    = (FnGetAsyncKeyState)   find_pe_export(user32, "GetAsyncKeyState");
            g_fnGetForegroundWindow = (FnGetForegroundWindow)find_pe_export(user32, "GetForegroundWindow");
        }
    }
    sdl2 = (*(FnGetModuleHandleW*)0x50d030)(kSdl2W);
    if (!sdl2) return 0;
    g_fnGetD3D9Device   = (FnSdlRenderGetD3D9Device)  find_pe_export(sdl2, "SDL_RenderGetD3D9Device");
    g_fnSetRenderTarget = (FnSdlSetRenderTarget)      find_pe_export(sdl2, "SDL_SetRenderTarget");
    g_fnGetOutputSize   = (FnSdlGetRendererOutputSize)find_pe_export(sdl2, "SDL_GetRendererOutputSize");
    g_fnGetLogicalSize  = (FnSdlRenderGetLogicalSize) find_pe_export(sdl2, "SDL_RenderGetLogicalSize");
    g_fnCreateTexture   = (FnSdlCreateTexture)        find_pe_export(sdl2, "SDL_CreateTexture");
    g_fnRenderClear     = (FnSdlRenderClear)          find_pe_export(sdl2, "SDL_RenderClear");
    g_fnDestroyTexture  = (FnSdlDestroyTexture)       find_pe_export(sdl2, "SDL_DestroyTexture");
    g_fnUpdateTexture   = (FnSdlUpdateTexture)        find_pe_export(sdl2, "SDL_UpdateTexture");
    g_fnSetBlendMode    = (FnSdlSetTextureBlendMode)  find_pe_export(sdl2, "SDL_SetTextureBlendMode");
    return g_fnGetD3D9Device && g_fnSetRenderTarget && g_fnGetOutputSize &&
           g_fnCreateTexture && g_fnRenderClear && g_fnDestroyTexture &&
           g_fnUpdateTexture && g_fnSetBlendMode;
}

static int bind_and_get_surface(void* ren, void* dev, void* sdl_tex, int do_clear, void** psurf, void** pd3dtex) {
    int hr;
    *psurf = 0;
    *pd3dtex = 0;
    if (g_fnSetRenderTarget(ren, sdl_tex) != 0) return 0;
    if (do_clear) g_fnRenderClear(ren);
    hr = ((DevGetRenderTargetFn)vt_at(dev, 38))(dev, 0, psurf);
    if (hr != 0 || !*psurf) return 0;
    hr = ((SurfGetContainerFn)vt_at(*psurf, 11))(*psurf, kIidIDirect3DTexture9, pd3dtex);
    if (hr != 0 || !*pd3dtex) return 0;
    return 1;
}

static int ensure_gpu_bufs(void) {
    void* k32;
    FnVirtualAlloc fnVA;
    uint8_t* block;
    if (g_heap_ready != 0) return g_heap_ready > 0;
    k32 = (*(FnGetModuleHandleW*)0x50d030)(kK32W);
    if (!k32) { g_heap_ready = -1; return 0; }
    fnVA = (FnVirtualAlloc)find_pe_export(k32, "VirtualAlloc");
    if (!fnVA) { g_heap_ready = -1; return 0; }
    block = (uint8_t*)fnVA(0, 0x460000u, 0x3000u, 0x04u);
    if (!block) { g_heap_ready = -1; return 0; }
    g_bg_640        = block;
    g_mid_640       = block + 0x96000u;
    g_rgba_tmp      = block + 0x12C000u;
    g_rgba_dil      = block + 0x27C000u;
    g_cmds          = (SpriteCmd*)(block + 0x3CC000u);
    g_atlas         = (AtlasEntry*)(block + 0x3EC000u);
    g_atlas_xbr     = (AtlasEntry*)(block + 0x3FC000u);
    g_cmd_ax        = (int32_t*)(block + 0x40C000u);
    g_cmd_ay        = (int32_t*)(block + 0x40C800u);
    g_cmd_ax2       = (int32_t*)(block + 0x40D000u);
    g_cmd_ay2       = (int32_t*)(block + 0x40D800u);
    g_cmd_xbr_dirty = (uint8_t*)(block + 0x40E000u);
    g_heap_ready = 1;
    return 1;
}

static void copy_fb_640(void* dst, const void* src) {
    uint32_t* d = (uint32_t*)dst;
    const uint32_t* s = (const uint32_t*)src;
    uint32_t i;
    for (i = 0; i < (0x96000u / 4u); i++) {
        d[i] = s[i];
    }
}

static void compute_rle_fingerprint(const uint8_t* src, int32_t w, int32_t h, uint32_t* out_fp1, uint32_t* out_fp2) {
    uint32_t h1 = 0x811c9dc5u;
    uint32_t h2 = 0x9e3779b9u;
    uint32_t max_rb = (uint32_t)w * 4u + 16u;
    const uint8_t* p = src + 8;
    int32_t r;
    for (r = 0; r < h; r++) {
        uint16_t rh = *(const uint16_t*)p;
        uint32_t rb;
        if (rh == 0u) break;
        rb = (uint32_t)(rh & 0x7fffu);
        if (rb < 2u || rb > max_rb) break;
        h1 = (h1 ^ (((uint32_t)r << 16) | rb)) * 0x01000193u;
        if (rb > 6u) {
            uint32_t w0 = *(const uint32_t*)(p + 2);
            uint32_t wm = *(const uint32_t*)(p + ((rb - 4u) >> 1));
            uint32_t w1 = *(const uint32_t*)(p + rb - 4u);
            h1 = (h1 ^ w0) * 0x01000193u;
            h2 = (h2 ^ wm ^ ((uint32_t)r * 0x45d9f3bu)) * 0x01000193u;
            h2 = (h2 ^ w1) * 0x01000193u;
        }
        p += rb;
    }
    h2 = (h2 ^ (uint32_t)(p - src)) * 0x01000193u;
    *out_fp1 = h1;
    *out_fp2 = h2;
}

static void __declspec(naked) orig_draw_sprite(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t flags, uint32_t p6) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x10
        push 0x00476546
        ret
    }
}

DLLEXPORT void __cdecl HookDrawSprite(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t flags, uint32_t p6) {
    SpriteCmd* recorded_cmd = 0;
    uint32_t recorded_mode = 0;
    if (g_in_map_objs && !g_gpu_frame_abort) {
        const uint8_t* src = *(const uint8_t**)0x00579338;
        uint32_t is_pal8 = *(uint32_t*)0x0057933c;
        uint32_t alpha_mask = *(uint32_t*)0x0059c4f8;
        if (is_pal8 != 0u) {
            g_gpu_frame_abort = 1u;
        } else if (src != 0) {
            uint32_t eff_flags = flags;
            uint32_t mode;
            int is_add, is_sub, can_rec;
            int32_t tint_r, tint_g, tint_b;
            uint32_t wave_mode;
            if (*(const int16_t*)src == -1) eff_flags |= 0x80000000u;
            mode = eff_flags & 0x3ffffffcu;
            is_add = (mode == 0x04u || mode == 0x84u) ? 1 : 0;
            is_sub = (mode == 0x2cu || mode == 0xacu) ? 1 : 0;
            tint_r = *(int32_t*)0x00579368;
            tint_g = *(int32_t*)0x0057936c;
            tint_b = *(int32_t*)0x00579370;
            wave_mode = *(uint32_t*)0x00579348;
            can_rec = (alpha_mask == 0u &&
                *(const uint16_t*)src == 0xffffu &&
                w > 0 && w <= 640 && h > 0 && h <= 512 &&
                g_cmd_count < 512u &&
                (mode == 0x00u || mode == 0x80u || mode == 0x88u ||
                 mode == 0x10u || mode == 0x90u || mode == 0x14u || mode == 0x94u ||
                 is_add || is_sub)) ? 1 : 0;
            if (!can_rec) {
                uint8_t* fb_now = *(uint8_t**)0x00579334;
                if (!g_mirror_to_mid && g_mid_640 && fb_now && fb_now != g_mid_640) {
                    copy_fb_640(g_mid_640, fb_now);
                    g_mirror_to_mid = 1u;
                }
            } else {
                uint8_t is_alpha = ((mode & 0x3cu) == 0x14u) ? 1u : 0u;
                int32_t alpha_lvl = *(int32_t*)0x0057934c;
                if (is_alpha && alpha_lvl < 1) {
                    /* invisible: skip recording */
                } else {
                    SpriteCmd* cmd = &g_cmds[g_cmd_count++];
                    uint8_t is_scaled = (mode >= 0x80u) ? 1u : 0u;
                    if (is_alpha && alpha_lvl > 15) is_alpha = 0u;
                    cmd->src = src;
                    cmd->x = x; cmd->y = y; cmd->w = w; cmd->h = h;
                    cmd->flags = eff_flags;
                    cmd->is_scaled = is_scaled;
                    cmd->is_tint = ((mode & 0x3cu) == 0x10u) ? 1u : 0u;
                    cmd->is_alpha = is_alpha;
                    cmd->blend_mode = is_add ? 1u : (is_sub ? 2u : 0u);
                    cmd->wave_mode = (!is_scaled && wave_mode >= 1u && wave_mode <= 15u) ? (uint8_t)wave_mode : 0u;
                    cmd->wave_phase = (cmd->wave_mode != 0u) ? (uint8_t)(((*(uint32_t*)0x00579344) >> 2) % 33u) : 0u;
                    cmd->wave_pad0 = 0u;
                    cmd->wave_pad1 = 0u;
                    cmd->piv_x = is_scaled ? *(int32_t*)0x00574e58 : 0;
                    cmd->piv_y = is_scaled ? *(int32_t*)0x00574e5c : 0;
                    cmd->scale_x = is_scaled ? *(int32_t*)0x0052d308 : 1024;
                    cmd->scale_y = is_scaled ? *(int32_t*)0x0052d30c : 1024;
                    cmd->skew = is_scaled ? *(int32_t*)0x00574e54 : 0;
                    cmd->tint_r = tint_r;
                    cmd->tint_g = tint_g;
                    cmd->tint_b = tint_b;
                    cmd->alpha_lvl = alpha_lvl;
                    cmd->clip_x = *(int32_t*)0x005792f8;
                    cmd->clip_y = *(int32_t*)0x005792fc;
                    cmd->clip_w = *(int32_t*)0x00579300;
                    cmd->clip_h = *(int32_t*)0x00579304;
                    cmd->boost = *(volatile uint8_t*)0x005de3f0;
                    cmd->fp0 = ((uint32_t)w & 0xffffu) | (((uint32_t)h & 0xffffu) << 16);
                    compute_rle_fingerprint(src, w, h, &cmd->fp1, &cmd->fp2);
                    recorded_cmd = cmd;
                    recorded_mode = mode;
                }
            }
        }
    }
    if (recorded_cmd && recorded_mode == 0x88u) g_last_boost = 0u;
    {
        typedef void (__cdecl *FnOrigDrawSprite)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t);
        FnOrigDrawSprite volatile fn_orig = orig_draw_sprite;
        int do_mirror = (recorded_cmd && g_mirror_to_mid && g_mid_640) ? 1 : 0;
        uint32_t sv_378 = 0, sv_370 = 0, sv_36c = 0, sv_368 = 0;
        uint32_t sv_a98 = 0, sv_358 = 0, sv_35c = 0, sv_34c = 0, sv_344 = 0;
        if (do_mirror) {
            sv_378 = *(uint32_t*)0x00579378;
            sv_370 = *(uint32_t*)0x00579370;
            sv_36c = *(uint32_t*)0x0057936c;
            sv_368 = *(uint32_t*)0x00579368;
            sv_a98 = *(uint32_t*)0x00579a98;
            sv_358 = *(uint32_t*)0x00579358;
            sv_35c = *(uint32_t*)0x0057935c;
            sv_34c = *(uint32_t*)0x0057934c;
            sv_344 = *(uint32_t*)0x00579344;
        }
        fn_orig(x, y, w, h, flags, p6);
        if (recorded_cmd && recorded_mode == 0x88u) recorded_cmd->boost = g_last_boost;
        if (do_mirror) {
            uint32_t post_344 = *(uint32_t*)0x00579344;
            uint8_t* saved_fb = *(uint8_t**)0x00579334;
            if (saved_fb && saved_fb != g_mid_640) {
                *(uint32_t*)0x00579378 = sv_378;
                *(uint32_t*)0x00579370 = sv_370;
                *(uint32_t*)0x0057936c = sv_36c;
                *(uint32_t*)0x00579368 = sv_368;
                *(uint32_t*)0x00579a98 = sv_a98;
                *(uint32_t*)0x00579358 = sv_358;
                *(uint32_t*)0x0057935c = sv_35c;
                *(uint32_t*)0x0057934c = sv_34c;
                *(uint32_t*)0x00579344 = sv_344;
                *(uint8_t**)0x00579334 = g_mid_640;
                fn_orig(x, y, w, h, flags, p6);
                *(uint8_t**)0x00579334 = saved_fb;
                *(uint32_t*)0x00579344 = post_344;
            }
        }
    }
}

DLLEXPORT int __fastcall HookShouldDrawActorShadow(const uint8_t* actor) {
    const uint8_t* ext;
    if (!actor) return 0;
    if ((*(const uint32_t*)(actor + 0x0c) & 0x100u) != 0u) return 1;
    if (*(const uint16_t*)(actor + 0x20) == 0xffffu) return 0;
    ext = *(const uint8_t* const*)(actor + 0x3c);
    if (!ext) return 0;
    return (*(const uint32_t*)ext == 33u) ? 1 : 0;
}

DLLEXPORT void __cdecl HookDrawActorShadow(
    const uint8_t* actor, void* frame, int32_t x, int32_t y,
    int32_t shadow_dir, int32_t darkness, int32_t scale)
{
    typedef void (__cdecl *OrigShadowFn)(const void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t);
    int32_t fy_dir = (shadow_dir - 1) & 3;
    if (fy_dir >= 2 && actor) {
        const uint8_t* ext = *(const uint8_t* const*)(actor + 0x3c);
        if (ext) {
            uint32_t tw = *(const uint32_t*)ext;
            if (tw == 93u || tw == 288u) {
                x += (shadow_dir & 1) ? -3 : 3;
                y -= 3;
            }
        }
    }
    if (darkness == 0 && actor && (*(const uint32_t*)(actor + 0x0c) & 0x100u) == 0u) {
        darkness = -8;
    }
    ((OrigShadowFn)0x004707f0)(actor, frame, x, y, shadow_dir, darkness, scale);
}

static void __declspec(naked) __fastcall orig_draw_surface(void* self, uint32_t unused_edx, int32_t x, int32_t y, void* surf) {
    (void)self; (void)unused_edx; (void)x; (void)y; (void)surf;
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x14
        push 0x004aa196
        ret
    }
}

static void replay_queued_surfaces_to_fb(void) {
    typedef void (__fastcall *FnOrigDrawSurf)(void*, uint32_t, int32_t, int32_t, void*);
    FnOrigDrawSurf volatile fn_orig = orig_draw_surface;
    uint32_t i;
    for (i = 0; i < g_surf_count; i++) {
        fn_orig(g_surf_cmds[i].self, 0u, g_surf_cmds[i].x, g_surf_cmds[i].y, g_surf_cmds[i].surf);
    }
    g_surf_count = 0u;
}

DLLEXPORT void __fastcall HookDrawSurface(void* self, uint32_t unused_edx, int32_t x, int32_t y, void* surf) {
    typedef void (__fastcall *FnOrigDrawSurf)(void*, uint32_t, int32_t, int32_t, void*);
    FnOrigDrawSurf volatile fn_orig = orig_draw_surface;
    (void)unused_edx;
    if (self == (void*)0x00581280u &&
        surf != 0 &&
        g_map_frame_open &&
        !g_gpu_frame_abort &&
        g_xbr_enabled != 0u &&
        (g_last_ow == 0 || g_last_ow > 640 || g_last_oh > 480)) {
        const uint8_t* s = (const uint8_t*)surf;
        const uint8_t* fmt = *(const uint8_t* const*)(s + 4);
        int32_t w = *(const int32_t*)(s + 8);
        int32_t h = *(const int32_t*)(s + 12);
        const uint8_t* px = *(const uint8_t* const*)(s + 0x14);
        if (fmt && fmt[9] == 4u && *(const uint32_t*)(fmt + 0x18) != 0u &&
            px && w > 0 && w <= 640 && h > 0 && h <= 480 && g_surf_count < 64u) {
            SurfCmd* c = &g_surf_cmds[g_surf_count++];
            c->self = self;
            c->surf = surf;
            c->x = x; c->y = y; c->w = w; c->h = h;
            c->ax = -1; c->ay = -1;
            c->layer = g_in_map_objs ? 0u : 1u;
            c->pad0 = c->pad1 = c->pad2 = 0u;
            return;
        }
    }
    fn_orig(self, 0u, x, y, surf);
}

DLLEXPORT void __cdecl HookRenderMapObjects(void) {
    uint8_t* fb = *(uint8_t**)0x00579334;
    opt5_load();
    if (g_xbr_enabled != 0u &&
        fb != 0 &&
        *(uint32_t*)0x0057019c == 0u &&
        (*(uint32_t*)0x0053b8fc & 1u) == 0u &&
        *(uint32_t*)0x0057933c == 0u &&
        *(int32_t*)0x0052daec == 1280 &&
        (g_last_ow == 0 || g_last_ow > 640 || g_last_oh > 480) &&
        ensure_gpu_bufs()) {
        copy_fb_640(g_bg_640, fb);
        g_cmd_count = 0;
        g_gpu_frame_abort = 0;
        g_mirror_to_mid = 0;
        g_screen_tint_r = 0;
        g_screen_tint_g = 0;
        g_screen_tint_b = 0;
        g_screen_ripple_active = 0u;
        g_night_711_drawn_early = 0u;
        g_surf_count = 0u;
        g_map_frame_open = 1u;
        g_in_map_objs = 1;
        ((void (__cdecl*)(void))0x00471b60)();
        g_in_map_objs = 0;
        if (!g_gpu_frame_abort) {
            if (!g_mirror_to_mid) {
                copy_fb_640(g_mid_640, fb);
            }
            g_mirror_to_mid = 0;
            g_gpu_frame_active = 1;
        } else {
            g_mirror_to_mid = 0;
            g_gpu_frame_active = 0;
            g_map_frame_open = 0u;
            replay_queued_surfaces_to_fb();
        }
        return;
    }
    g_mirror_to_mid = 0;
    g_screen_tint_r = 0;
    g_screen_tint_g = 0;
    g_screen_tint_b = 0;
    g_screen_ripple_active = 0u;
    g_night_711_drawn_early = 0u;
    g_surf_count = 0u;
    g_map_frame_open = 0u;
    g_gpu_frame_active = 0;
    ((void (__cdecl*)(void))0x00471b60)();
}

DLLEXPORT void __cdecl HookPostMapEffect(void* list) {
    typedef void (__cdecl *FnEffect)(void*);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnEffect)0x004740d0)(list);
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnEffect)0x004740d0)(list);
    }
}

DLLEXPORT void __cdecl HookPostMapParticles(void) {
    typedef void (__cdecl *FnVoid)(void);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnVoid)0x00470b30)();
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnVoid)0x00470b30)();
    }
}

DLLEXPORT void __cdecl HookPostMapBirds(void) {
    typedef void (__cdecl *FnVoid)(void);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnVoid)0x0046e770)();
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnVoid)0x0046e770)();
    }
}

DLLEXPORT void __cdecl HookPostMapClouds(void) {
    typedef void (__cdecl *FnVoid)(void);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnVoid)0x0046eb50)();
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnVoid)0x0046eb50)();
    }
}

DLLEXPORT void __cdecl HookPostMapLantern(void) {
    typedef void (__cdecl *FnVoid)(void);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnVoid)0x00470900)();
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnVoid)0x00470900)();
    }
}

static void draw_single_overlay_slot(void* obj, int32_t x, int32_t y) {
    typedef void (__cdecl *FnOverlay)(void*, int32_t, int32_t);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        g_mirror_to_mid = 1u;
        g_in_map_objs = 1u;
        ((FnOverlay)0x00467930)(obj, x, y);
        g_in_map_objs = 0u;
        g_mirror_to_mid = 0u;
        if (g_gpu_frame_abort) g_gpu_frame_active = 0u;
    } else {
        ((FnOverlay)0x00467930)(obj, x, y);
    }
}

DLLEXPORT void __cdecl HookMainLoopOverlay(void* obj, int32_t x, int32_t y) {
    if (g_night_711_drawn_early && obj && *(uint32_t*)obj == 711u) {
        return;
    }
    draw_single_overlay_slot(obj, x, y);
}

DLLEXPORT void __cdecl HookPostMapRipple(void) {
    typedef int (__cdecl *FnFlag)(int);
    typedef void (__cdecl *FnVoid)(void);
    if (g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        if (((FnFlag)0x00468bb0)(7) != 0) {
            uint16_t ph = (uint16_t)(*(uint16_t*)0x0053b62c + 1u);
            *(uint16_t*)0x0053b62c = ph;
            g_screen_ripple_active = 1u;
            g_screen_ripple_phase = (uint32_t)ph;
        }
        return;
    }
    ((FnVoid)0x004710e0)();
}

DLLEXPORT void __cdecl HookApplyScreenTint(int32_t param_1) {
    typedef void (__cdecl *OrigTintFn)(int32_t);
    typedef void (__cdecl *ApplyRgbFn)(void*, int32_t, int32_t, int32_t, int32_t);
    int will_tint;
    {
        int slot;
        for (slot = 0; slot < 10; slot++) {
            uint8_t* obj = (uint8_t*)(0x00570b78u + (uint32_t)slot * 0xa4u);
            if (*(uint32_t*)obj == 711u) {
                int32_t ox = *(int32_t*)(0x005711e0u + (uint32_t)slot * 4u);
                int32_t oy = *(int32_t*)(0x00571208u + (uint32_t)slot * 4u);
                draw_single_overlay_slot(obj, ox, oy);
                g_night_711_drawn_early = 1u;
            }
        }
    }
    will_tint = (*(float*)0x0053b928 != 0.0f ||
                 *(float*)0x0053b92c != 0.0f ||
                 *(float*)0x0053b930 != 0.0f) ? 1 : 0;
    ((OrigTintFn)0x00470fc0)(param_1);
    if (will_tint && g_gpu_frame_active && !g_gpu_frame_abort && g_mid_640) {
        int32_t tr = (int32_t)(*(float*)0x0053b910);
        int32_t tg = (int32_t)(*(float*)0x0053b914);
        int32_t tb = (int32_t)(*(float*)0x0053b918);
        g_screen_tint_r = tr;
        g_screen_tint_g = tg;
        g_screen_tint_b = tb;
        if (tr != 0 || tg != 0 || tb != 0) {
            ((ApplyRgbFn)0x0048c690)(g_mid_640, 0x4b000, tr, tg, tb);
        }
    }
}

static uint32_t mask_to_shift(uint32_t m) {
    uint32_t sh = 0u;
    if (!m) return 0u;
    while ((m & 1u) == 0u) { m >>= 1; sh++; }
    return sh;
}

static void convert_sdl_surf_to_premul_bgra(const void* surf, uint8_t* out_bgra) {
    const uint8_t* s = (const uint8_t*)surf;
    const uint8_t* fmt = *(const uint8_t* const*)(s + 4);
    int32_t w = *(const int32_t*)(s + 8);
    int32_t h = *(const int32_t*)(s + 12);
    int32_t pitch = *(const int32_t*)(s + 0x10);
    const uint8_t* px = *(const uint8_t* const*)(s + 0x14);
    uint32_t rsh = mask_to_shift(*(const uint32_t*)(fmt + 0x0c));
    uint32_t gsh = mask_to_shift(*(const uint32_t*)(fmt + 0x10));
    uint32_t bsh = mask_to_shift(*(const uint32_t*)(fmt + 0x14));
    uint32_t ash = mask_to_shift(*(const uint32_t*)(fmt + 0x18));
    int32_t pw = w + 2, ph = h + 2, x, y;
    volatile uint32_t* clr = (volatile uint32_t*)out_bgra;
    for (x = 0; x < pw * ph; x++) clr[x] = 0u;
    for (y = 0; y < h; y++) {
        const uint32_t* row = (const uint32_t*)(px + y * pitch);
        uint8_t* dst = out_bgra + (uint32_t)((y + 1) * pw + 1) * 4u;
        for (x = 0; x < w; x++) {
            uint32_t v = row[x];
            uint32_t a = (v >> ash) & 0xffu;
            uint32_t r = (((v >> rsh) & 0xffu) * a + 127u) / 255u;
            uint32_t g = (((v >> gsh) & 0xffu) * a + 127u) / 255u;
            uint32_t b = (((v >> bsh) & 0xffu) * a + 127u) / 255u;
            dst[0] = (uint8_t)b;
            dst[1] = (uint8_t)g;
            dst[2] = (uint8_t)r;
            dst[3] = (uint8_t)a;
            dst += 4;
        }
    }
}

static void reset_xbr_atlas_cache(uint32_t mode) {
    g_atlas_xbr_count = 0;
    g_shelf2_x = 0;
    g_shelf2_y = 0;
    g_shelf2_h = 0;
    g_atlas_xbr_needs_clear = 1;
    g_atlas_xbr_mode = mode;
}

static void dilate_bgra_pass(const uint8_t* src_buf, uint8_t* dst_buf, int32_t pw, int32_t ph, uint8_t out_dil_alpha) {
    int32_t x, y, dx, dy;
    for (y = 0; y < ph; y++) {
        for (x = 0; x < pw; x++) {
            uint32_t idx = (uint32_t)(y * pw + x) * 4u;
            uint8_t a = src_buf[idx + 3];
            if (a != 0u) {
                dst_buf[idx + 0] = src_buf[idx + 0];
                dst_buf[idx + 1] = src_buf[idx + 1];
                dst_buf[idx + 2] = src_buf[idx + 2];
                dst_buf[idx + 3] = (a == 255u) ? 255u : out_dil_alpha;
            } else {
                uint32_t sb = 0, sg = 0, sr = 0, cnt = 0;
                for (dy = -1; dy <= 1; dy++) {
                    int32_t ny = y + dy;
                    if (ny < 0 || ny >= ph) continue;
                    for (dx = -1; dx <= 1; dx++) {
                        int32_t nx = x + dx;
                        uint32_t nidx;
                        if (nx < 0 || nx >= pw) continue;
                        nidx = (uint32_t)(ny * pw + nx) * 4u;
                        if (src_buf[nidx + 3] != 0u) {
                            sb += src_buf[nidx + 0];
                            sg += src_buf[nidx + 1];
                            sr += src_buf[nidx + 2];
                            cnt++;
                        }
                    }
                }
                if (cnt > 0u) {
                    dst_buf[idx + 0] = (uint8_t)(sb / cnt);
                    dst_buf[idx + 1] = (uint8_t)(sg / cnt);
                    dst_buf[idx + 2] = (uint8_t)(sr / cnt);
                    dst_buf[idx + 3] = out_dil_alpha;
                } else {
                    dst_buf[idx + 0] = 0u;
                    dst_buf[idx + 1] = 0u;
                    dst_buf[idx + 2] = 0u;
                    dst_buf[idx + 3] = 0u;
                }
            }
        }
    }
}

static void decode_rle_to_bgra(const uint8_t* src, int32_t w, int32_t h, uint8_t* out_bgra) {
    int32_t pw = w + 4;
    int32_t ph = h + 4;
    volatile uint32_t* clr = (volatile uint32_t*)out_bgra;
    int32_t i, r;
    const uint8_t* p = src + 8;
    for (i = 0; i < pw * ph; i++) clr[i] = 0u;
    for (r = 0; r < h; r++) {
        uint16_t rh = *(const uint16_t*)p;
        uint32_t rb;
        const uint16_t* wp;
        int32_t x = 0;
        if (rh == 0u) break;
        rb = (uint32_t)(rh & 0x7fffu);
        if (rb < 2u) break;
        wp = (const uint16_t*)(p + 2);
        while (*wp != 0u) {
            uint16_t cmd = *wp++;
            int32_t span = (int32_t)(cmd & 0x3fffu);
            if ((cmd & 0xc000u) != 0u) {
                x += span;
            } else {
                int32_t end = x + span;
                while (x < end) {
                    uint16_t c = *wp++;
                    if (x >= 0 && x < w) {
                        uint32_t idx = (uint32_t)((r + 2) * pw + (x + 2)) * 4u;
                        uint32_t r5 = (c >> 11) & 31u;
                        uint32_t g6 = (c >> 5) & 63u;
                        uint32_t b5 = c & 31u;
                        out_bgra[idx + 0] = (uint8_t)((b5 * 255u + 15u) / 31u);
                        out_bgra[idx + 1] = (uint8_t)((g6 * 255u + 31u) / 63u);
                        out_bgra[idx + 2] = (uint8_t)((r5 * 255u + 15u) / 31u);
                        out_bgra[idx + 3] = 255u;
                    }
                    x++;
                }
            }
        }
        p += rb;
    }
    if (g_rgba_dil) {
        dilate_bgra_pass(out_bgra, g_rgba_dil, pw, ph, 1u);
        dilate_bgra_pass(g_rgba_dil, out_bgra, pw, ph, 0u);
    }
}

static int find_or_alloc_atlas(void* ren, const SpriteCmd* cmd, int32_t* out_ax, int32_t* out_ay, int* atlas_bound, int* did_wrap) {
    uint32_t i;
    int32_t pw = cmd->w + 4, ph = cmd->h + 4;
    SdlRect sub;
    for (i = 0; i < g_atlas_count; i++) {
        if (g_atlas[i].src == cmd->src &&
            g_atlas[i].fp0 == cmd->fp0 &&
            g_atlas[i].fp1 == cmd->fp1 &&
            g_atlas[i].fp2 == cmd->fp2) {
            *out_ax = g_atlas[i].ax;
            *out_ay = g_atlas[i].ay;
            return 1;
        }
    }
    {
        int32_t next_y = (g_shelf_x + pw > 2048) ? (g_shelf_y + g_shelf_h) : g_shelf_y;
        if (g_atlas_count >= 1024u || next_y + ph > 2048) {
            g_atlas_count = 0;
            g_shelf_x = 0;
            g_shelf_y = 0;
            g_shelf_h = 0;
            g_atlas_needs_clear = 1;
            reset_xbr_atlas_cache(g_atlas_xbr_mode);
            *atlas_bound = 0;
            *did_wrap = 1;
            return 0;
        }
    }
    if (g_shelf_x + pw > 2048) {
        g_shelf_x = 0;
        g_shelf_y += g_shelf_h;
        g_shelf_h = 0;
    }
    if (g_shelf_y + ph > 2048 || pw > 2048 || ph > 2048) return 0;

    if (!*atlas_bound) {
        if (g_fnSetRenderTarget(ren, g_tex_atlas) != 0) return 0;
        if (g_atlas_needs_clear) {
            g_fnRenderClear(ren);
            g_atlas_needs_clear = 0;
        }
        *atlas_bound = 1;
    }
    decode_rle_to_bgra(cmd->src, cmd->w, cmd->h, g_rgba_tmp);
    sub.x = g_shelf_x; sub.y = g_shelf_y; sub.w = pw; sub.h = ph;
    g_fnUpdateTexture(g_tex_atlas_s, &sub, g_rgba_tmp, pw * 4);
    ((FnSdlRenderCopy)0x509c5f)(ren, g_tex_atlas_s, &sub, &sub);

    g_atlas[g_atlas_count].src = cmd->src;
    g_atlas[g_atlas_count].fp0 = cmd->fp0;
    g_atlas[g_atlas_count].fp1 = cmd->fp1;
    g_atlas[g_atlas_count].fp2 = cmd->fp2;
    g_atlas[g_atlas_count].ax  = g_shelf_x;
    g_atlas[g_atlas_count].ay  = g_shelf_y;
    g_atlas[g_atlas_count].w   = cmd->w;
    g_atlas[g_atlas_count].h   = cmd->h;
    g_atlas_count++;

    *out_ax = g_shelf_x;
    *out_ay = g_shelf_y;
    g_shelf_x += pw;
    if (ph > g_shelf_h) g_shelf_h = ph;
    return 1;
}

static int find_or_alloc_atlas_xbr(const SpriteCmd* cmd, int32_t* out_ax, int32_t* out_ay, uint8_t* out_dirty) {
    uint32_t i;
    int32_t pw2 = (cmd->w + 4) * 2;
    int32_t ph2 = (cmd->h + 4) * 2;
    if (!g_atlas_xbr || pw2 > 1280 || ph2 > 960) return 0;
    for (i = 0; i < g_atlas_xbr_count; i++) {
        if (g_atlas_xbr[i].src == cmd->src &&
            g_atlas_xbr[i].fp0 == cmd->fp0 &&
            g_atlas_xbr[i].fp1 == cmd->fp1 &&
            g_atlas_xbr[i].fp2 == cmd->fp2) {
            *out_ax = g_atlas_xbr[i].ax;
            *out_ay = g_atlas_xbr[i].ay;
            *out_dirty = 0u;
            return 1;
        }
    }
    if (g_atlas_xbr_count >= 1024u) return 0;
    if (g_shelf2_x + pw2 > 2048) {
        g_shelf2_x = 0;
        g_shelf2_y += g_shelf2_h;
        g_shelf2_h = 0;
    }
    if (g_shelf2_y + ph2 > 2048) return 0;
    g_atlas_xbr[g_atlas_xbr_count].src = cmd->src;
    g_atlas_xbr[g_atlas_xbr_count].fp0 = cmd->fp0;
    g_atlas_xbr[g_atlas_xbr_count].fp1 = cmd->fp1;
    g_atlas_xbr[g_atlas_xbr_count].fp2 = cmd->fp2;
    g_atlas_xbr[g_atlas_xbr_count].ax  = g_shelf2_x;
    g_atlas_xbr[g_atlas_xbr_count].ay  = g_shelf2_y;
    g_atlas_xbr[g_atlas_xbr_count].w   = cmd->w;
    g_atlas_xbr[g_atlas_xbr_count].h   = cmd->h;
    g_atlas_xbr_count++;
    *out_ax = g_shelf2_x;
    *out_ay = g_shelf2_y;
    *out_dirty = 1u;
    g_shelf2_x += pw2;
    if (ph2 > g_shelf2_h) g_shelf2_h = ph2;
    return 1;
}


static void init_d3d9_2d_state(void* dev) {
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 7u,   0u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 22u,  1u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 15u,  0u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  0u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 0u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 194u, 0u);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 168u, 0xFu);

    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 1u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 2u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u,  1u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u,  1u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 7u,  0u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 11u, 0u);

    ((DevSetFvfFn)vt_at(dev, 89))(dev, 0x104u);
    ((DevSetVertexShaderFn)vt_at(dev, 92))(dev, 0);
}

static void run_sprite_xbr(void* dev, void* d3d_atl, void* surf_p1, void* d3d_p1, void* surf_atlx,
                           int32_t ax, int32_t ay, int32_t w, int32_t h, int32_t ax2, int32_t ay2, uint32_t mode) {
    static const float kAtlConst[4] = { 2048.0f, 2048.0f, 1.0f / 2048.0f, 1.0f / 2048.0f };
    static const float kScrConst[4] = { 1280.0f,  960.0f, 1.0f / 1280.0f, 1.0f /  960.0f };
    static const float kSprSoft1[4]  = { 0.14f, 0.11f,     0.0f, 0.0f };
    static const float kSprSoft2[4]  = { 0.14f, 0.15f,     0.0f, 0.0f };
    static const float kSprSharp1[4] = { 0.06f, 0.129633f, 0.0f, 0.0f };
    static const float kSprSharp2[4] = { 0.06f, 0.175068f, 0.0f, 0.0f };
    int32_t pw = w + 4, ph = h + 4;
    float w2 = (float)(pw * 2), h2 = (float)(ph * 2);
    float q1[24], q2[24], c3[4];
    D3DViewport9 vp;
    const float* p1_param = (mode != 0u) ? kSprSharp1 : kSprSoft1;
    const float* p2_param = (mode != 0u) ? kSprSharp2 : kSprSoft2;

    init_d3d9_2d_state(dev);

    vp.X = 0; vp.Y = 0; vp.Width = 1280; vp.Height = 960; vp.MinZ = 0.0f; vp.MaxZ = 1.0f;
    ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp);
    ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_p1);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kAtlConst, 1u);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, p1_param, 1u);
    c3[0] = (float)ax; c3[1] = (float)ay; c3[2] = (float)(ax + pw - 1); c3[3] = (float)(ay + ph - 1);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, c3, 1u);
    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_spr_xbr1);
    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_atl);
    q1[0]  = -0.5f;     q1[1]  = -0.5f;     q1[2]  = 0.0f; q1[3]  = 1.0f; q1[4]  = 0.0f; q1[5]  = 0.0f;
    q1[6]  = w2 - 0.5f; q1[7]  = -0.5f;     q1[8]  = 0.0f; q1[9]  = 1.0f; q1[10] = w2;   q1[11] = 0.0f;
    q1[12] = -0.5f;     q1[13] = h2 - 0.5f; q1[14] = 0.0f; q1[15] = 1.0f; q1[16] = 0.0f; q1[17] = h2;
    q1[18] = w2 - 0.5f; q1[19] = h2 - 0.5f; q1[20] = 0.0f; q1[21] = 1.0f; q1[22] = w2;   q1[23] = h2;
    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, q1, 24u);

    vp.Width = 2048; vp.Height = 2048;
    ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp);
    ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_atlx);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kScrConst, 1u);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, p2_param, 1u);
    c3[0] = 0.0f; c3[1] = 0.0f; c3[2] = w2 - 1.0f; c3[3] = h2 - 1.0f;
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, c3, 1u);
    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_spr_xbr2);
    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p1);
    q2[0]  = (float)ax2 - 0.5f;      q2[1]  = (float)ay2 - 0.5f;      q2[2]  = 0.0f; q2[3]  = 1.0f; q2[4]  = 0.0f; q2[5]  = 0.0f;
    q2[6]  = (float)ax2 + w2 - 0.5f; q2[7]  = (float)ay2 - 0.5f;      q2[8]  = 0.0f; q2[9]  = 1.0f; q2[10] = w2;   q2[11] = 0.0f;
    q2[12] = (float)ax2 - 0.5f;      q2[13] = (float)ay2 + h2 - 0.5f; q2[14] = 0.0f; q2[15] = 1.0f; q2[16] = 0.0f; q2[17] = h2;
    q2[18] = (float)ax2 + w2 - 0.5f; q2[19] = (float)ay2 + h2 - 0.5f; q2[20] = 0.0f; q2[21] = 1.0f; q2[22] = w2;   q2[23] = h2;
    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, q2, 24u);
}

static void run_base_upscaler(void* dev, void* d3d_in, void* surf_p1, void* d3d_p1, void* surf_p2) {
    D3DViewport9 vp;
    const float* p1_param = (g_filter_mode == 2u) ? kParamSharpP1 : kParamSoftP1;
    const float* p2_param = (g_filter_mode == 2u) ? kParamSharpP2 : kParamSoftP2;
    init_d3d9_2d_state(dev);

    vp.X = 0; vp.Y = 0; vp.Width = 1280; vp.Height = 960; vp.MinZ = 0.0f; vp.MaxZ = 1.0f;
    ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp);

    ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_p1);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP1Base, 2u);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, p1_param, 1u);
    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps1);
    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_in);
    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, kQuad1280, 24u);

    ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_p2);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP2Base, 1u);
    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, p2_param, 1u);
    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps2);
    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p1);
    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, kQuad1280, 24u);
}

static uint32_t is_map_frame_still_valid(void) {
    const uint16_t* fb;
    const uint16_t* mid;
    uint32_t k, matches = 0;
    if (!g_gpu_frame_active || !g_mid_640) return 0u;
    if (*(uint32_t*)0x0057019c != 0u || (*(uint32_t*)0x0053b8fc & 1u) != 0u || *(uint32_t*)0x0057933c != 0u) {
        g_gpu_frame_active = 0u;
        return 0u;
    }
    fb = *(const uint16_t**)0x00579334;
    if (!fb) { g_gpu_frame_active = 0u; return 0u; }
    mid = (const uint16_t*)g_mid_640;
    for (k = 0; k < 64u; k++) {
        uint32_t idx = (k * 4799u + 137u) % 307200u;
        if (fb[idx] == mid[idx]) matches++;
    }
    if (matches < 16u) {
        g_gpu_frame_active = 0u;
        return 0u;
    }
    return 1u;
}

#ifdef V2_MAP_BRIDGE_VA
typedef struct {
    uint32_t format;
    void*    palette;
    uint8_t  BitsPerPixel;
    uint8_t  BytesPerPixel;
    uint8_t  padding[2];
    uint32_t Rmask, Gmask, Bmask, Amask;
    uint8_t  Rloss, Gloss, Bloss, Aloss;
    uint8_t  Rshift, Gshift, Bshift, Ashift;
} MapSdlPixelFormat;

typedef struct {
    uint32_t           flags;
    MapSdlPixelFormat* format;
    int32_t            w, h, pitch;
    uint8_t*           pixels;
} MapSdlSurface;

static void destroy_map_gpu_slots(int destroy_all) {
    uint32_t i;
    for (i = 0; i < V2_MAX_DRAW_CMDS; i++) {
        if (!destroy_all && (g_map_slots[i].flags & V2_CMD_FLAG_SHARED)) continue;
        if (g_map_slots[i].tex_hd)  { g_fnDestroyTexture(g_map_slots[i].tex_hd);  g_map_slots[i].tex_hd = 0; }
        if (g_map_slots[i].tex_fog) { g_fnDestroyTexture(g_map_slots[i].tex_fog); g_map_slots[i].tex_fog = 0; }
        g_map_slots[i].surf_ptr = 0;
        g_map_slots[i].w = 0; g_map_slots[i].h = 0;
        g_map_slots[i].fw = 0; g_map_slots[i].fh = 0;
        g_map_slots[i].fog_gen = 0u;
        g_map_slots[i].flags = 0u;
    }
}

static int ensure_map_conv_buf(void) {
    if (g_map_conv_buf) return 1;
    g_map_conv_buf = (uint8_t*)(*(FnVirtualAlloc*)0x0050d014)(0, 1280u * 960u * 4u, 0x3000u, 0x04u);
    return g_map_conv_buf != 0;
}

static int upload_bgra_to_target(void* ren, const uint8_t* bgra, int32_t w, int32_t h, void** ptarget, uint16_t* pw, uint16_t* ph) {
    void* stg;
    if (w <= 0 || h <= 0 || w > 1280 || h > 960) return 0;
    if (!*ptarget || (int32_t)(*pw) != w || (int32_t)(*ph) != h) {
        if (*ptarget) { g_fnDestroyTexture(*ptarget); *ptarget = 0; }
        *ptarget = g_fnCreateTexture(ren, 0x16362004u, 2, w, h);
        if (!*ptarget) return 0;
        *pw = (uint16_t)w;
        *ph = (uint16_t)h;
    }
    stg = g_fnCreateTexture(ren, 0x16362004u, 1, w, h);
    if (!stg) return 0;
    g_fnSetBlendMode(stg, 0);
    g_fnUpdateTexture(stg, 0, bgra, w * 4);
    if (g_fnSetRenderTarget(ren, *ptarget) != 0) {
        g_fnDestroyTexture(stg);
        return 0;
    }
    ((FnSdlRenderCopy)0x509c5f)(ren, stg, 0, 0);
    g_fnDestroyTexture(stg);
    return 1;
}

static int ensure_map_slot_uploaded(void* ren, const V2DrawCmd* cmd) {
    typedef int  (__cdecl *FnLock)(void*);
    typedef void (__cdecl *FnUnlock)(void*);
    uint32_t s = cmd->cache_slot;
    MapGpuSlot* sl;
    if (s >= V2_MAX_DRAW_CMDS || !ensure_map_conv_buf()) return 0;
    sl = &g_map_slots[s];

    if (!sl->tex_hd || sl->surf_ptr != cmd->sdl_surf || sl->w != cmd->dst_w || sl->h != cmd->dst_h) {
        MapSdlSurface* surf = (MapSdlSurface*)cmd->sdl_surf;
        uint32_t ro, go, bo, ao;
        int32_t y, x, w = (int32_t)cmd->dst_w, h = (int32_t)cmd->dst_h;
        if (!surf || !surf->format || surf->format->BytesPerPixel != 4u || w > 1280 || h > 960) return 0;
        ro = surf->format->Rshift >> 3u;
        go = surf->format->Gshift >> 3u;
        bo = surf->format->Bshift >> 3u;
        ao = surf->format->Ashift >> 3u;
        if ((*(FnLock*)0x0050d180)(surf) != 0) return 0;
        for (y = 0; y < h; y++) {
            const uint8_t* srow = surf->pixels + y * surf->pitch;
            uint8_t* drow = g_map_conv_buf + y * w * 4;
            for (x = 0; x < w; x++) {
                const uint8_t* sp = srow + x * 4;
                uint8_t* dp = drow + x * 4;
                dp[0] = sp[bo];
                dp[1] = sp[go];
                dp[2] = sp[ro];
                dp[3] = sp[ao];
            }
        }
        (*(FnUnlock*)0x0050d09c)(surf);
        if (!upload_bgra_to_target(ren, g_map_conv_buf, w, h, &sl->tex_hd, &sl->w, &sl->h)) return 0;
        sl->surf_ptr = cmd->sdl_surf;
        sl->flags = cmd->flags;
    }

    if (cmd->fog_mask && cmd->fog_w > 0u && cmd->fog_h > 0u) {
        if (!sl->tex_fog || sl->fw != cmd->fog_w || sl->fh != cmd->fog_h || sl->fog_gen != cmd->fog_gen) {
            uint32_t cnt = (uint32_t)cmd->fog_w * (uint32_t)cmd->fog_h;
            uint32_t k;
            uint32_t* dst32 = (uint32_t*)g_map_conv_buf;
            if (cnt > 1280u * 960u) return 0;
            for (k = 0; k < cnt; k++) {
                dst32[k] = ((uint32_t)cmd->fog_mask[k] << 24u) | 0x00ffffffu;
            }
            if (!upload_bgra_to_target(ren, g_map_conv_buf, (int32_t)cmd->fog_w, (int32_t)cmd->fog_h, &sl->tex_fog, &sl->fw, &sl->fh)) return 0;
            sl->fog_gen = cmd->fog_gen;
        }
    }
    return 1;
}

static int render_v2_hd_map(void* ren, void* dev, int32_t ow, int32_t oh, const SdlRect* phys, const V2MapGpuBridge* br) {
    void* surf_bb = 0;
    void* sb = 0;
    void* s_hd[V2_MAX_DRAW_CMDS];
    void* d_hd[V2_MAX_DRAW_CMDS];
    void* s_fg[V2_MAX_DRAW_CMDS];
    void* d_fg[V2_MAX_DRAW_CMDS];
    uint32_t i, cnt;
    float sx, sy;
    D3DViewport9 vp_out;
    void* fg_now = g_fnGetForegroundWindow ? g_fnGetForegroundWindow() : 0;

    if (!g_ps_map_copy || !g_ps_map_fog || br->cmd_count == 0u || br->canvas_w == 0u || br->canvas_h == 0u) return 0;
    cnt = br->cmd_count;
    if (cnt > V2_MAX_DRAW_CMDS) cnt = V2_MAX_DRAW_CMDS;

    if (g_map_gpu_lost || ow != g_map_last_ow || oh != g_map_last_oh ||
        (fg_now != 0 && g_map_last_fg_hwnd != 0 && fg_now != g_map_last_fg_hwnd)) {
        destroy_map_gpu_slots(1);
        g_map_gpu_lost = 0u;
        g_atlas_lost = 1u;
    } else if (g_map_gpu_page_gen != br->page_gen) {
        destroy_map_gpu_slots(0);
    }
    g_map_gpu_page_gen = br->page_gen;
    g_map_last_ow = ow; g_map_last_oh = oh;
    if (fg_now) g_map_last_fg_hwnd = fg_now;

    for (i = 0; i < cnt; i++) {
        s_hd[i] = 0; d_hd[i] = 0; s_fg[i] = 0; d_fg[i] = 0;
        if (!ensure_map_slot_uploaded(ren, &br->cmds[i])) goto map_fail;
    }

    /* Resolve all D3D9 texture pointers BEFORE capturing StateBlock */
    for (i = 0; i < cnt; i++) {
        const V2DrawCmd* cmd = &br->cmds[i];
        MapGpuSlot* sl = &g_map_slots[cmd->cache_slot];
        if (!sl->tex_hd) continue;
        if (!bind_and_get_surface(ren, dev, sl->tex_hd, 0, &s_hd[i], &d_hd[i])) goto map_fail;
        if (cmd->fog_mask && sl->tex_fog) {
            if (!bind_and_get_surface(ren, dev, sl->tex_fog, 0, &s_fg[i], &d_fg[i])) goto map_fail;
        }
    }

    if (g_fnSetRenderTarget(ren, 0) != 0) goto map_fail;
    if (((DevGetRenderTargetFn)vt_at(dev, 38))(dev, 0, &surf_bb) != 0 || !surf_bb) goto map_fail;
    if (((DevCreateStateBlockFn)vt_at(dev, 59))(dev, 1u, &sb) != 0 || !sb) goto map_fail;
    ((SbOpFn)vt_at(sb, 4))(sb);

    init_d3d9_2d_state(dev);
    ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bb);
    vp_out.X = 0; vp_out.Y = 0; vp_out.Width = (uint32_t)ow; vp_out.Height = (uint32_t)oh;
    vp_out.MinZ = 0.0f; vp_out.MaxZ = 1.0f;
    ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 0u); /* SCISSORTESTENABLE = 0 */
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  1u); /* ALPHABLENDENABLE = 1 */
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u); /* BLENDOP = ADD */
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u); /* SRCBLEND = SRCALPHA */
    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  6u); /* DESTBLEND = INVSRCALPHA */
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 1u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 2u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u,  2u); /* LINEAR */
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u,  2u); /* LINEAR */
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 7u,  0u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 1u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 2u,  3u);
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 5u,  2u); /* LINEAR */
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 6u,  2u); /* LINEAR */
    ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 7u,  0u);

    sx = (float)phys->w / (float)br->canvas_w;
    sy = (float)phys->h / (float)br->canvas_h;

    for (i = 0; i < cnt; i++) {
        const V2DrawCmd* cmd = &br->cmds[i];
        float q[24], x0, y0, x1, y1;
        if (!d_hd[i]) continue;
        ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d_hd[i]);
        if (d_fg[i]) {
            ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, d_fg[i]);
            ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_map_fog);
        } else {
            ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, 0);
            ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_map_copy);
        }
        x0 = (float)phys->x + (float)cmd->dst_x * sx - 0.5f;
        y0 = (float)phys->y + (float)cmd->dst_y * sy - 0.5f;
        x1 = x0 + (float)cmd->dst_w * sx;
        y1 = y0 + (float)cmd->dst_h * sy;
        q[0]  = x0; q[1]  = y0; q[2]  = 0.0f; q[3]  = 1.0f; q[4]  = 0.0f; q[5]  = 0.0f;
        q[6]  = x1; q[7]  = y0; q[8]  = 0.0f; q[9]  = 1.0f; q[10] = 1.0f; q[11] = 0.0f;
        q[12] = x0; q[13] = y1; q[14] = 0.0f; q[15] = 1.0f; q[16] = 0.0f; q[17] = 1.0f;
        q[18] = x1; q[19] = y1; q[20] = 0.0f; q[21] = 1.0f; q[22] = 1.0f; q[23] = 1.0f;
        ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, q, 24u);
    }

    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, 0);
    ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, 0);
    ((SbOpFn)vt_at(sb, 5))(sb);

    for (i = 0; i < cnt; i++) {
        if (d_fg[i]) ((ComReleaseFn)vt_at(d_fg[i], 2))(d_fg[i]);
        if (s_fg[i]) ((ComReleaseFn)vt_at(s_fg[i], 2))(s_fg[i]);
        if (d_hd[i]) ((ComReleaseFn)vt_at(d_hd[i], 2))(d_hd[i]);
        if (s_hd[i]) ((ComReleaseFn)vt_at(s_hd[i], 2))(s_hd[i]);
    }
    ((ComReleaseFn)vt_at(sb, 2))(sb);
    ((ComReleaseFn)vt_at(surf_bb, 2))(surf_bb);
    g_fnSetRenderTarget(ren, 0);
    return 1;

map_fail:
    for (i = 0; i < cnt; i++) {
        if (d_fg[i]) ((ComReleaseFn)vt_at(d_fg[i], 2))(d_fg[i]);
        if (s_fg[i]) ((ComReleaseFn)vt_at(s_fg[i], 2))(s_fg[i]);
        if (d_hd[i]) ((ComReleaseFn)vt_at(d_hd[i], 2))(d_hd[i]);
        if (s_hd[i]) ((ComReleaseFn)vt_at(s_hd[i], 2))(s_hd[i]);
    }
    if (sb)      ((ComReleaseFn)vt_at(sb, 2))(sb);
    if (surf_bb) ((ComReleaseFn)vt_at(surf_bb, 2))(surf_bb);
    g_fnSetRenderTarget(ren, 0);
    return 0;
}
#endif

DLLEXPORT int __cdecl HookRenderCopy(void* ren, void* tex, const void* srcrect, const void* dstrect) {
    int ow = 0, oh = 0;
    int lw = 0, lh = 0;
    SdlRect phys;
    void* dev = 0;
    void* surf_src = 0, *d3d_src = 0;
    void* surf_p1  = 0, *d3d_p1  = 0;
    void* surf_p2  = 0, *d3d_p2  = 0;
    void* surf_bg  = 0, *d3d_bg  = 0;
    void* surf_mid = 0, *d3d_mid = 0;
    void* surf_atl = 0, *d3d_atl = 0;
    void* surf_atlx = 0, *d3d_atlx = 0;
    void* surf_surf = 0, *d3d_surf = 0;
    void* surf_post = 0, *d3d_post = 0;
    void* surf_bb  = 0;
    void* sb = 0;
    int rc = -1;
    uint32_t want_gpu_comp;
    uint32_t want_xbr;

    opt5_load();
    g_night_711_drawn_early = 0u;
    g_map_frame_open = 0u;
    want_gpu_comp = is_map_frame_still_valid();

    if (!ren || !tex || srcrect != 0 || !ensure_sdl_d3d9_apis()) {
        return ((FnSdlRenderCopy)0x509c5f)(ren, tex, srcrect, dstrect);
    }

    want_xbr = g_xbr_enabled ? 1u : 0u;
    if (!want_xbr) {
#ifdef V2_MAP_BRIDGE_VA
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->gpu_hd_ready = 0u;
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->frame_active = 0u;
#endif
        return ((FnSdlRenderCopy)0x509c5f)(ren, tex, srcrect, dstrect);
    }
    if (g_fnGetOutputSize(ren, &ow, &oh) != 0 || ow <= 0 || oh <= 0 || (ow <= 640 && oh <= 480)) {
        if (ow > 0 && oh > 0) { g_last_ow = ow; g_last_oh = oh; }
        g_surf_count = 0u;
#ifdef V2_MAP_BRIDGE_VA
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->gpu_hd_ready = 0u;
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->frame_active = 0u;
#endif
        return ((FnSdlRenderCopy)0x509c5f)(ren, tex, srcrect, dstrect);
    }
    if (g_fnGetLogicalSize) g_fnGetLogicalSize(ren, &lw, &lh);

    dev = g_fnGetD3D9Device(ren);
    if (!dev) {
#ifdef V2_MAP_BRIDGE_VA
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->gpu_hd_ready = 0u;
        ((V2MapGpuBridge*)(V2_MAP_BRIDGE_VA))->frame_active = 0u;
#endif
        return ((FnSdlRenderCopy)0x509c5f)(ren, tex, srcrect, dstrect);
    }
    ComputePhysicalViewport(ow, oh, lw, lh, (const SdlRect*)dstrect, &phys);

    if (g_cached_ren != ren) {
        if (g_cached_ren != 0) {
#ifdef V2_MAP_BRIDGE_VA
            destroy_map_gpu_slots(1);
#endif
            if (g_tex_post)      { g_fnDestroyTexture(g_tex_post); g_tex_post = 0; }
            g_post_ow = 0; g_post_oh = 0;
            if (g_tex_surf)      { g_fnDestroyTexture(g_tex_surf); g_tex_surf = 0; }
            if (g_tex_surf_s)    { g_fnDestroyTexture(g_tex_surf_s); g_tex_surf_s = 0; }
            if (g_tex_atlas_xbr) g_fnDestroyTexture(g_tex_atlas_xbr);
            if (g_tex_atlas)     g_fnDestroyTexture(g_tex_atlas);
            if (g_tex_atlas_s)   g_fnDestroyTexture(g_tex_atlas_s);
            if (g_tex_mid)       g_fnDestroyTexture(g_tex_mid);
            if (g_tex_mid_s)     g_fnDestroyTexture(g_tex_mid_s);
            if (g_tex_bg)        g_fnDestroyTexture(g_tex_bg);
            if (g_tex_bg_s)      g_fnDestroyTexture(g_tex_bg_s);
            if (g_tex_p2)        g_fnDestroyTexture(g_tex_p2);
            if (g_tex_p1)        g_fnDestroyTexture(g_tex_p1);
            if (g_tex_src)       g_fnDestroyTexture(g_tex_src);
        }
        g_cached_ren = ren;
        g_tex_src       = g_fnCreateTexture(ren, 0x16362004u, 2,  640,  480);
        g_tex_p1        = g_fnCreateTexture(ren, 0x16362004u, 2, 1280,  960);
        g_tex_p2        = g_fnCreateTexture(ren, 0x16362004u, 2, 1280,  960);
        g_tex_bg_s      = g_fnCreateTexture(ren, 0x15151002u, 1,  640,  480);
        g_tex_bg        = g_fnCreateTexture(ren, 0x16362004u, 2,  640,  480);
        g_tex_mid_s     = g_fnCreateTexture(ren, 0x15151002u, 1,  640,  480);
        g_tex_mid       = g_fnCreateTexture(ren, 0x16362004u, 2,  640,  480);
        g_tex_atlas_s   = g_fnCreateTexture(ren, 0x16362004u, 1, 2048, 2048);
        g_tex_atlas     = g_fnCreateTexture(ren, 0x16362004u, 2, 2048, 2048);
        g_tex_atlas_xbr = g_fnCreateTexture(ren, 0x16362004u, 2, 2048, 2048);
        g_tex_surf_s    = g_fnCreateTexture(ren, 0x16362004u, 1, 1024,  512);
        g_tex_surf      = g_fnCreateTexture(ren, 0x16362004u, 2, 1024,  512);
        if (g_tex_bg_s)    g_fnSetBlendMode(g_tex_bg_s, 0);
        if (g_tex_mid_s)   g_fnSetBlendMode(g_tex_mid_s, 0);
        if (g_tex_atlas_s) g_fnSetBlendMode(g_tex_atlas_s, 0);
        if (g_tex_surf_s)  g_fnSetBlendMode(g_tex_surf_s, 0);
        g_atlas_count = 0; g_shelf_x = 0; g_shelf_y = 0; g_shelf_h = 0; g_atlas_needs_clear = 1;
        reset_xbr_atlas_cache((g_filter_mode == 2u) ? 1u : 0u);
        g_atlas_lost = 0u;
        g_last_scene_id = 0xffffffffu;
        g_last_d3d_atl = 0;
        g_last_d3d_atlx = 0;
    }

    if (g_cached_dev != dev) {
        if (g_ps1)        { ((ComReleaseFn)vt_at(g_ps1, 2))(g_ps1); g_ps1 = 0; }
        if (g_ps2)        { ((ComReleaseFn)vt_at(g_ps2, 2))(g_ps2); g_ps2 = 0; }
        if (g_ps3)        { ((ComReleaseFn)vt_at(g_ps3, 2))(g_ps3); g_ps3 = 0; }
        if (g_ps_sprite)  { ((ComReleaseFn)vt_at(g_ps_sprite, 2))(g_ps_sprite); g_ps_sprite = 0; }
        if (g_ps_overlay) { ((ComReleaseFn)vt_at(g_ps_overlay, 2))(g_ps_overlay); g_ps_overlay = 0; }
        if (g_ps_spr_xbr1){ ((ComReleaseFn)vt_at(g_ps_spr_xbr1, 2))(g_ps_spr_xbr1); g_ps_spr_xbr1 = 0; }
        if (g_ps_spr_xbr2){ ((ComReleaseFn)vt_at(g_ps_spr_xbr2, 2))(g_ps_spr_xbr2); g_ps_spr_xbr2 = 0; }
        if (g_ps_bg_cas)  { ((ComReleaseFn)vt_at(g_ps_bg_cas, 2))(g_ps_bg_cas); g_ps_bg_cas = 0; }
        if (g_ps_tint)       { ((ComReleaseFn)vt_at(g_ps_tint, 2))(g_ps_tint); g_ps_tint = 0; }
        if (g_ps_ripple)        { ((ComReleaseFn)vt_at(g_ps_ripple, 2))(g_ps_ripple); g_ps_ripple = 0; }
        if (g_ps_ov_extract)    { ((ComReleaseFn)vt_at(g_ps_ov_extract, 2))(g_ps_ov_extract); g_ps_ov_extract = 0; }
        if (g_ps_surf)          { ((ComReleaseFn)vt_at(g_ps_surf, 2))(g_ps_surf); g_ps_surf = 0; }
        if (g_ps_vanilla_alpha) { ((ComReleaseFn)vt_at(g_ps_vanilla_alpha, 2))(g_ps_vanilla_alpha); g_ps_vanilla_alpha = 0; }
#ifdef V2_MAP_BRIDGE_VA
        if (g_ps_map_copy){ ((ComReleaseFn)vt_at(g_ps_map_copy, 2))(g_ps_map_copy); g_ps_map_copy = 0; }
        if (g_ps_map_fog) { ((ComReleaseFn)vt_at(g_ps_map_fog, 2))(g_ps_map_fog); g_ps_map_fog = 0; }
#endif
        g_cached_dev = dev;
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSuperXbrP1V2, &g_ps1);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSuperXbrP2V2, &g_ps2);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kBicubicCasV2, &g_ps3);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSpriteBicubicPs, &g_ps_sprite);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kOverlayDiffPs, &g_ps_overlay);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSpriteXbrP1Ps, &g_ps_spr_xbr1);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSpriteXbrP2Ps, &g_ps_spr_xbr2);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kBgCasPs, &g_ps_bg_cas);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSolidTintPs, &g_ps_tint);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kRipplePs, &g_ps_ripple);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kOverlayExtractPs, &g_ps_ov_extract);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kSurfCopyPs, &g_ps_surf);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kVanillaAlphaPs, &g_ps_vanilla_alpha);
#ifdef V2_MAP_BRIDGE_VA
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kMapCopyPs, &g_ps_map_copy);
        ((DevCreatePixelShaderFn)vt_at(dev, 106))(dev, kMapFogPs,  &g_ps_map_fog);
#endif
    }

    if (((DevTestCoopFn)vt_at(dev, 3))(dev) != 0) {
        g_atlas_lost = 1u;
#ifdef V2_MAP_BRIDGE_VA
        g_map_gpu_lost = 1u;
#endif
        goto fail_restore;
    }

#ifdef V2_MAP_BRIDGE_VA
    {
        V2MapGpuBridge* br = (V2MapGpuBridge*)(V2_MAP_BRIDGE_VA);
        br->gpu_hd_ready = (g_ps_map_copy && g_ps_map_fog) ? 1u : 0u;
        if (br->magic == V2_BRIDGE_MAGIC && br->frame_active != 0u) {
            br->frame_active = 0u;
            if (render_v2_hd_map(ren, dev, ow, oh, &phys, br)) {
                rc = 99;
                goto fail_restore;
            }
        }
    }
#endif

    if (!g_tex_src || !g_tex_p1 || !g_tex_p2 || !g_ps1 || !g_ps2 || !g_ps3) goto fail_restore;

    if (want_gpu_comp &&
        g_tex_bg_s && g_tex_bg && g_tex_mid_s && g_tex_mid && g_tex_atlas_s && g_tex_atlas &&
        g_ps_sprite && g_ps_overlay) {
        uint32_t i;
        uint32_t want_spr_sharp = (g_filter_mode == 2u) ? 1u : 0u;
        uint32_t use_spr_xbr = (want_xbr && g_tex_atlas_xbr && g_ps_spr_xbr1 && g_ps_spr_xbr2) ? 1u : 0u;
        uint32_t cur_scene = *(uint32_t*)0x0053d064;
        int atlas_bound = 0;
        int atlas_ok = 1;
        int atlas_retry = 0;
        void* probe_s_atl = 0, *probe_d_atl = 0;
        void* probe_s_atlx = 0, *probe_d_atlx = 0;
        void* fg_now = g_fnGetForegroundWindow ? g_fnGetForegroundWindow() : 0;

        if (!bind_and_get_surface(ren, dev, g_tex_atlas, 0, &probe_s_atl, &probe_d_atl)) {
            if (probe_d_atl) ((ComReleaseFn)vt_at(probe_d_atl, 2))(probe_d_atl);
            if (probe_s_atl) ((ComReleaseFn)vt_at(probe_s_atl, 2))(probe_s_atl);
            g_atlas_lost = 1u;
            goto fallback_v3;
        }
        if (use_spr_xbr) {
            if (!bind_and_get_surface(ren, dev, g_tex_atlas_xbr, 0, &probe_s_atlx, &probe_d_atlx)) {
                if (probe_d_atlx) { ((ComReleaseFn)vt_at(probe_d_atlx, 2))(probe_d_atlx); probe_d_atlx = 0; }
                if (probe_s_atlx) { ((ComReleaseFn)vt_at(probe_s_atlx, 2))(probe_s_atlx); probe_s_atlx = 0; }
                use_spr_xbr = 0u;
            }
        }
        if (g_atlas_lost ||
            cur_scene != g_last_scene_id ||
            probe_d_atl != g_last_d3d_atl ||
            ow != g_last_ow || oh != g_last_oh ||
            (fg_now != 0 && g_last_fg_hwnd != 0 && fg_now != g_last_fg_hwnd) ||
            (use_spr_xbr && probe_d_atlx != g_last_d3d_atlx)) {
            g_atlas_count = 0; g_shelf_x = 0; g_shelf_y = 0; g_shelf_h = 0; g_atlas_needs_clear = 1;
            reset_xbr_atlas_cache(want_spr_sharp);
            g_atlas_lost = 0u;
            g_last_scene_id = cur_scene;
        }
        g_last_d3d_atl = probe_d_atl;
        if (use_spr_xbr) {
            g_last_d3d_atlx = probe_d_atlx;
        }
        g_last_ow = ow; g_last_oh = oh;
        if (fg_now) g_last_fg_hwnd = fg_now;
        if (probe_d_atlx) ((ComReleaseFn)vt_at(probe_d_atlx, 2))(probe_d_atlx);
        if (probe_s_atlx) ((ComReleaseFn)vt_at(probe_s_atlx, 2))(probe_s_atlx);
        if (probe_d_atl)  ((ComReleaseFn)vt_at(probe_d_atl, 2))(probe_d_atl);
        if (probe_s_atl)  ((ComReleaseFn)vt_at(probe_s_atl, 2))(probe_s_atl);

        if (g_atlas_count + g_cmd_count > 1000u || g_shelf_y > 1536) {
            g_atlas_count = 0; g_shelf_x = 0; g_shelf_y = 0; g_shelf_h = 0; g_atlas_needs_clear = 1;
            reset_xbr_atlas_cache(want_spr_sharp);
        }
        if (use_spr_xbr && (g_atlas_xbr_mode != want_spr_sharp || g_atlas_xbr_count + g_cmd_count > 1000u || g_atlas_xbr_count > 768u || g_shelf2_y > 1536)) {
            reset_xbr_atlas_cache(want_spr_sharp);
        }
        for (atlas_retry = 0; atlas_retry < 2; atlas_retry++) {
            int did_wrap = 0;
            atlas_ok = 1;
            for (i = 0; i < g_cmd_count; i++) {
                if (!find_or_alloc_atlas(ren, &g_cmds[i], &g_cmd_ax[i], &g_cmd_ay[i], &atlas_bound, &did_wrap)) {
                    atlas_ok = 0;
                    break;
                }
                if (use_spr_xbr) {
                    if (!find_or_alloc_atlas_xbr(&g_cmds[i], &g_cmd_ax2[i], &g_cmd_ay2[i], &g_cmd_xbr_dirty[i])) {
                        g_cmd_ax2[i] = -1;
                        g_cmd_xbr_dirty[i] = 0u;
                    }
                } else {
                    g_cmd_ax2[i] = -1;
                    g_cmd_xbr_dirty[i] = 0u;
                }
            }
            if (atlas_ok || !did_wrap) break;
        }
        if (atlas_ok) {
            int32_t vx = phys.x, vy = phys.y, vw = phys.w, vh = phys.h;
            float sx_scale, sy_scale;
            float qfull[24];
            void* cur_atl = 0;
            void* scene_rt = 0;
            int use_ripple = 0;
            D3DViewport9 vp_out;
            static const float kAtlConst[4] = { 2048.0f, 2048.0f, 1.0f / 2048.0f, 1.0f / 2048.0f };
            static const float kOvConst[4]  = {  640.0f,  480.0f, 1.0f /  640.0f, 1.0f /  480.0f };

            g_fnUpdateTexture(g_tex_bg_s, 0, g_bg_640, 1280);
            g_fnUpdateTexture(g_tex_mid_s, 0, g_mid_640, 1280);

            if (!bind_and_get_surface(ren, dev, g_tex_atlas, 0, &surf_atl, &d3d_atl)) goto fallback_v3;
            if (use_spr_xbr) {
                int clr_xbr = g_atlas_xbr_needs_clear;
                if (!bind_and_get_surface(ren, dev, g_tex_atlas_xbr, clr_xbr, &surf_atlx, &d3d_atlx)) {
                    use_spr_xbr = 0u;
                } else if (clr_xbr) {
                    g_atlas_xbr_needs_clear = 0;
                }
            }
            if (!bind_and_get_surface(ren, dev, g_tex_bg,    1, &surf_bg,  &d3d_bg))  goto fallback_v3;
            ((FnSdlRenderCopy)0x509c5f)(ren, g_tex_bg_s, 0, 0);
            if (!bind_and_get_surface(ren, dev, g_tex_mid,   1, &surf_mid, &d3d_mid)) goto fallback_v3;
            ((FnSdlRenderCopy)0x509c5f)(ren, g_tex_mid_s, 0, 0);
            if (!bind_and_get_surface(ren, dev, g_tex_src,   1, &surf_src, &d3d_src)) goto fallback_v3;
            ((FnSdlRenderCopy)0x509c5f)(ren, tex, 0, 0);
            if (!bind_and_get_surface(ren, dev, g_tex_p1,    1, &surf_p1,  &d3d_p1))  goto fallback_v3;
            if (!bind_and_get_surface(ren, dev, g_tex_p2,    1, &surf_p2,  &d3d_p2))  goto fallback_v3;

            if (g_surf_count > 0u && g_tex_surf_s && g_tex_surf && g_ps_surf && g_rgba_tmp) {
                int32_t sx_p = 0, sy_p = 0, sh_p = 0;
                uint32_t si;
                int any_surf = 0;
                if (g_fnSetRenderTarget(ren, g_tex_surf) == 0) {
                    g_fnRenderClear(ren);
                    for (si = 0; si < g_surf_count; si++) {
                        int32_t pw = g_surf_cmds[si].w + 2;
                        int32_t ph = g_surf_cmds[si].h + 2;
                        SdlRect ssub;
                        if (pw > 1024 || ph > 512) continue;
                        if (sx_p + pw > 1024) { sx_p = 0; sy_p += sh_p; sh_p = 0; }
                        if (sy_p + ph > 512) break;
                        convert_sdl_surf_to_premul_bgra(g_surf_cmds[si].surf, g_rgba_tmp);
                        ssub.x = sx_p; ssub.y = sy_p; ssub.w = pw; ssub.h = ph;
                        g_fnUpdateTexture(g_tex_surf_s, &ssub, g_rgba_tmp, pw * 4);
                        ((FnSdlRenderCopy)0x509c5f)(ren, g_tex_surf_s, &ssub, &ssub);
                        g_surf_cmds[si].ax = sx_p;
                        g_surf_cmds[si].ay = sy_p;
                        sx_p += pw;
                        if (ph > sh_p) sh_p = ph;
                        any_surf = 1;
                    }
                    if (any_surf) {
                        if (!bind_and_get_surface(ren, dev, g_tex_surf, 0, &surf_surf, &d3d_surf)) {
                            if (d3d_surf)  { ((ComReleaseFn)vt_at(d3d_surf, 2))(d3d_surf);   d3d_surf = 0; }
                            if (surf_surf) { ((ComReleaseFn)vt_at(surf_surf, 2))(surf_surf); surf_surf = 0; }
                        }
                    }
                }
            }

            if (g_screen_ripple_active && g_ps_ripple) {
                if (!g_tex_post || g_post_ow != ow || g_post_oh != oh) {
                    if (g_tex_post) { g_fnDestroyTexture(g_tex_post); g_tex_post = 0; }
                    g_tex_post = g_fnCreateTexture(ren, 0x16362004u, 2, ow, oh);
                    g_post_ow = g_tex_post ? ow : 0;
                    g_post_oh = g_tex_post ? oh : 0;
                }
                if (g_tex_post) {
                    if (bind_and_get_surface(ren, dev, g_tex_post, 1, &surf_post, &d3d_post)) {
                        use_ripple = 1;
                    } else {
                        if (d3d_post)  { ((ComReleaseFn)vt_at(d3d_post, 2))(d3d_post);   d3d_post = 0; }
                        if (surf_post) { ((ComReleaseFn)vt_at(surf_post, 2))(surf_post); surf_post = 0; }
                    }
                }
            }

            if (g_fnSetRenderTarget(ren, 0) != 0) goto fallback_v3;
            if (((DevGetRenderTargetFn)vt_at(dev, 38))(dev, 0, &surf_bb) != 0 || !surf_bb) goto fallback_v3;
            if (((DevCreateStateBlockFn)vt_at(dev, 59))(dev, 1u, &sb) != 0 || !sb) goto fallback_v3;
            ((SbOpFn)vt_at(sb, 4))(sb);

            if (use_spr_xbr && surf_atlx) {
                for (i = 0; i < g_cmd_count; i++) {
                    if (g_cmd_xbr_dirty[i] && g_cmd_ax2[i] >= 0) {
                        run_sprite_xbr(dev, d3d_atl, surf_p1, d3d_p1, surf_atlx,
                                       g_cmd_ax[i], g_cmd_ay[i], g_cmds[i].w, g_cmds[i].h,
                                       g_cmd_ax2[i], g_cmd_ay2[i], want_spr_sharp);
                    }
                }
            }
            if (want_xbr) {
                run_base_upscaler(dev, d3d_bg, surf_p1, d3d_p1, surf_p2);
            } else {
                init_d3d9_2d_state(dev);
            }

            scene_rt = use_ripple ? surf_post : surf_bb;
            ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, scene_rt);
            vp_out.X = 0; vp_out.Y = 0; vp_out.Width = (uint32_t)ow; vp_out.Height = (uint32_t)oh;
            vp_out.MinZ = 0.0f; vp_out.MaxZ = 1.0f;
            ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);

            qfull[0]  = (float)vx - 0.5f;         qfull[1]  = (float)vy - 0.5f;         qfull[2]  = 0.0f; qfull[3]  = 1.0f; qfull[4]  = 0.0f; qfull[5]  = 0.0f;
            qfull[6]  = (float)(vx + vw) - 0.5f;  qfull[7]  = (float)vy - 0.5f;         qfull[8]  = 0.0f; qfull[9]  = 1.0f; qfull[10] = 1.0f; qfull[11] = 0.0f;
            qfull[12] = (float)vx - 0.5f;         qfull[13] = (float)(vy + vh) - 0.5f;  qfull[14] = 0.0f; qfull[15] = 1.0f; qfull[16] = 0.0f; qfull[17] = 1.0f;
            qfull[18] = (float)(vx + vw) - 0.5f;  qfull[19] = (float)(vy + vh) - 0.5f;  qfull[20] = 0.0f; qfull[21] = 1.0f; qfull[22] = 1.0f; qfull[23] = 1.0f;

            if (want_xbr && g_ps_bg_cas) {
                float cas_p[4];
                cas_p[0] = (g_filter_mode == 1u) ? 0.35f : 0.0f;
                cas_p[1] = 0.0f; cas_p[2] = 0.0f; cas_p[3] = 0.0f;
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_bg_cas);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP2Base, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, cas_p, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p2);
            } else {
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, 0);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, want_xbr ? d3d_p2 : d3d_bg);
            }
            ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 2u);
            ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 2u);
            ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qfull, 24u);

            sx_scale = (float)vw / 640.0f;
            sy_scale = (float)vh / 480.0f;
            ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  1u);
            ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 1u);
            ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 1u);
            ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 1u);
            ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_sprite);
            ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kAtlConst, 1u);

            {
                int pass;
                for (pass = 0; pass < 2; pass++) {
                    for (i = 0; i < g_cmd_count; i++) {
                        const SpriteCmd* cmd = &g_cmds[i];
                        int is_ground_sh = (cmd->is_tint && cmd->skew != 0 &&
                                            (cmd->tint_r < 0 || cmd->tint_g < 0 || cmd->tint_b < 0)) ? 1 : 0;
                        int32_t fx_b, fy_b, piv_x, piv_y, dx0, dy0;
                        int use_xbr_spr;
                        void* want_atl;
                        float fd_w, fd_h, qx0, qy0, qx1, qy1, top_sh, bot_sh;
                        float u0, v0, u1, v1, qspr[24], c1[4], c2[4], c3[4], c4[4];
                        WinRect sc;
                        if (pass == 0 && !is_ground_sh) continue;
                        if (pass == 1 &&  is_ground_sh) continue;
                        fx_b = (cmd->flags & 1u) ? 1 : 0;
                        fy_b = (cmd->flags & 2u) ? 1 : 0;
                        piv_x = fx_b ? (cmd->w - cmd->piv_x) : cmd->piv_x;
                        piv_y = fy_b ? (cmd->h - cmd->piv_y) : cmd->piv_y;
                        use_xbr_spr = (use_spr_xbr && d3d_atlx && g_cmd_ax2[i] >= 0) ? 1 : 0;
                        want_atl = use_xbr_spr ? d3d_atlx : d3d_atl;

                if (cur_atl != want_atl) {
                    ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, want_atl);
                    cur_atl = want_atl;
                }

                if (cmd->is_scaled) {
                    int32_t py = fy_b ? ((cmd->piv_y * 2 - cmd->h) + cmd->y) : cmd->y;
                    dx0 = (cmd->x + piv_x) - ((piv_x * cmd->scale_x) / 1024);
                    dy0 = (py + piv_y)     - ((piv_y * cmd->scale_y) / 1024);
                    if (cmd->skew != 0) {
                        fd_w = (float)((cmd->w * cmd->scale_x) / 1024);
                        fd_h = (float)((cmd->h * cmd->scale_y) / 1024);
                    } else {
                        fd_w = (float)(cmd->w * cmd->scale_x) / 1024.0f;
                        fd_h = (float)(cmd->h * cmd->scale_y) / 1024.0f;
                    }
                } else {
                    dx0 = cmd->x;
                    dy0 = cmd->y;
                    fd_w = (float)cmd->w;
                    fd_h = (float)cmd->h;
                }

                sc.left   = vx + (int32_t)((float)cmd->clip_x * sx_scale + 0.5f);
                sc.top    = vy + (int32_t)((float)cmd->clip_y * sy_scale + 0.5f);
                sc.right  = vx + (int32_t)((float)(cmd->clip_x + cmd->clip_w) * sx_scale + 0.5f);
                sc.bottom = vy + (int32_t)((float)(cmd->clip_y + cmd->clip_h) * sy_scale + 0.5f);
                if (sc.left < vx) sc.left = vx;
                if (sc.top < vy) sc.top = vy;
                if (sc.right > vx + vw) sc.right = vx + vw;
                if (sc.bottom > vy + vh) sc.bottom = vy + vh;
                if (sc.right <= sc.left || sc.bottom <= sc.top) continue;
                ((DevSetScissorRectFn)vt_at(dev, 75))(dev, &sc);

                qx0 = (float)vx + (float)dx0 * sx_scale - 0.5f;
                qy0 = (float)vy + (float)dy0 * sy_scale - 0.5f;
                qx1 = qx0 + fd_w * sx_scale;
                qy1 = qy0 + fd_h * sy_scale;
                top_sh = 0.0f; bot_sh = 0.0f;
                if (cmd->skew != 0) {
                    int32_t int_piv_y_s = (piv_y * cmd->scale_y) / 1024;
                    int32_t dh_i = (cmd->h * cmd->scale_y) / 1024;
                    float dir_y = fy_b ? -1.0f : 1.0f;
                    int32_t top_off = fy_b ? (int_piv_y_s - 1) : int_piv_y_s;
                    top_sh = ((float)top_off * (float)cmd->skew / 1024.0f) * dir_y * sx_scale;
                    bot_sh = ((float)(int_piv_y_s - dh_i) * (float)cmd->skew / 1024.0f) * dir_y * sx_scale;
                }

                if (use_xbr_spr) {
                    int32_t ax2 = g_cmd_ax2[i], ay2 = g_cmd_ay2[i];
                    u0 = ((float)(ax2 + 4) - 0.5f) / 2048.0f;
                    v0 = ((float)(ay2 + 4) - 0.5f) / 2048.0f;
                    u1 = ((float)(ax2 + 4 + cmd->w * 2) - 0.5f) / 2048.0f;
                    v1 = ((float)(ay2 + 4 + cmd->h * 2) - 0.5f) / 2048.0f;
                    c3[0] = (float)(ax2 + 2);
                    c3[1] = (float)(ay2 + 2);
                    c3[2] = (float)(ax2 + cmd->w * 2 + 5);
                    c3[3] = (float)(ay2 + cmd->h * 2 + 5);
                } else {
                    int32_t ax = g_cmd_ax[i], ay = g_cmd_ay[i];
                    u0 = (float)(ax + 2) / 2048.0f;
                    v0 = (float)(ay + 2) / 2048.0f;
                    u1 = (float)(ax + 2 + cmd->w) / 2048.0f;
                    v1 = (float)(ay + 2 + cmd->h) / 2048.0f;
                    c3[0] = (float)(ax + 1);
                    c3[1] = (float)(ay + 1);
                    c3[2] = (float)(ax + cmd->w + 2);
                    c3[3] = (float)(ay + cmd->h + 2);
                }
                if (cmd->wave_mode != 0u) {
                    float pad_log = (float)cmd->wave_mode + 1.0f;
                    float s_atl = use_xbr_spr ? 2.0f : 1.0f;
                    float du = (pad_log * s_atl) / 2048.0f;
                    qx0 -= pad_log * sx_scale;
                    qx1 += pad_log * sx_scale;
                    u0 -= du;
                    u1 += du;
                }
                if (fx_b) { float t = u0; u0 = u1; u1 = t; }
                if (fy_b) { float t = v0; v0 = v1; v1 = t; }

                if (cmd->wave_mode != 0u) {
                    float s_atl = use_xbr_spr ? 2.0f : 1.0f;
                    c4[0] = (fx_b ? -1.0f : 1.0f) * (float)cmd->wave_mode * s_atl;
                    c4[1] = (float)cmd->wave_phase * (6.2831853f / 33.0f);
                    c4[2] = (fy_b ? -1.0f : 1.0f) * (6.2831853f / (33.0f * s_atl));
                    c4[3] = v0 * 2048.0f - 0.5f;
                } else {
                    c4[0] = 0.0f; c4[1] = 0.0f; c4[2] = 0.0f; c4[3] = 0.0f;
                }

                qspr[0]  = qx0 + top_sh; qspr[1]  = qy0; qspr[2]  = 0.0f; qspr[3]  = 1.0f; qspr[4]  = u0; qspr[5]  = v0;
                qspr[6]  = qx1 + top_sh; qspr[7]  = qy0; qspr[8]  = 0.0f; qspr[9]  = 1.0f; qspr[10] = u1; qspr[11] = v0;
                qspr[12] = qx0 + bot_sh; qspr[13] = qy1; qspr[14] = 0.0f; qspr[15] = 1.0f; qspr[16] = u0; qspr[17] = v1;
                qspr[18] = qx1 + bot_sh; qspr[19] = qy1; qspr[20] = 0.0f; qspr[21] = 1.0f; qspr[22] = u1; qspr[23] = v1;

                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, c3, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 4u, c4, 1u);

                if (cmd->is_tint) {
                    c2[0] = 0.0f; c2[1] = 0.0f; c2[2] = 0.0f; c2[3] = 0.0f;
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, c2, 1u);
                    if (cmd->tint_r > 0 || cmd->tint_g > 0 || cmd->tint_b > 0) {
                        c1[0] = cmd->tint_r > 0 ? (float)cmd->tint_r / 31.0f : 0.0f;
                        c1[1] = cmd->tint_g > 0 ? (float)cmd->tint_g / 31.0f : 0.0f;
                        c1[2] = cmd->tint_b > 0 ? (float)cmd->tint_b / 31.0f : 0.0f;
                        if (c1[0] > 1.0f) c1[0] = 1.0f;
                        if (c1[1] > 1.0f) c1[1] = 1.0f;
                        if (c1[2] > 1.0f) c1[2] = 1.0f;
                        c1[3] = -1.0f;
                        ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, c1, 1u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                        ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qspr, 24u);
                    }
                    if (cmd->tint_r < 0 || cmd->tint_g < 0 || cmd->tint_b < 0) {
                        c1[0] = cmd->tint_r < 0 ? (float)(-cmd->tint_r) / 31.0f : 0.0f;
                        c1[1] = cmd->tint_g < 0 ? (float)(-cmd->tint_g) / 31.0f : 0.0f;
                        c1[2] = cmd->tint_b < 0 ? (float)(-cmd->tint_b) / 31.0f : 0.0f;
                        if (c1[0] > 1.0f) c1[0] = 1.0f;
                        if (c1[1] > 1.0f) c1[1] = 1.0f;
                        if (c1[2] > 1.0f) c1[2] = 1.0f;
                        c1[3] = -1.0f;
                        ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, c1, 1u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 3u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                        ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qspr, 24u);
                    }
                } else if (cmd->is_alpha && cmd->w >= 640 && cmd->h >= 480 && cmd->blend_mode == 0u && g_ps_vanilla_alpha && !use_xbr_spr) {
                    uint32_t al = (uint32_t)cmd->alpha_lvl;
                    uint32_t da = 15u - al;
                    float dst_loss = ((da & 8u) ? 0.25f : 0.0f) + ((da & 4u) ? 0.375f : 0.0f)
                                   + ((da & 2u) ? 0.4375f : 0.0f) + ((da & 1u) ? 0.46875f : 0.0f);
                    float fr = (float)da / 16.0f - dst_loss * 0.11f;
                    float fg = (float)da / 16.0f - dst_loss * 0.058f;
                    float fb_w = (float)da / 16.0f - dst_loss * 0.11f;
                    uint32_t r8, g8, b8, bf;
                    if (fr < 0.0f) fr = 0.0f; if (fr > 1.0f) fr = 1.0f;
                    if (fg < 0.0f) fg = 0.0f; if (fg > 1.0f) fg = 1.0f;
                    if (fb_w < 0.0f) fb_w = 0.0f; if (fb_w > 1.0f) fb_w = 1.0f;
                    r8 = (uint32_t)(int32_t)(fr * 255.0f + 0.5f);
                    g8 = (uint32_t)(int32_t)(fg * 255.0f + 0.5f);
                    b8 = (uint32_t)(int32_t)(fb_w * 255.0f + 0.5f);
                    bf = 0xff000000u | (r8 << 16) | (g8 << 8) | b8;
                    c1[0] = (al & 8u) ? 1.0f : 0.0f;
                    c1[1] = (al & 4u) ? 1.0f : 0.0f;
                    c1[2] = (al & 2u) ? 1.0f : 0.0f;
                    c1[3] = (al & 1u) ? 1.0f : 0.0f;
                    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_vanilla_alpha);
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, c1, 1u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 193u, bf); /* D3DRS_BLENDFACTOR */
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u); /* ADD */
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  2u); /* SRCBLEND = ONE */
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u, 14u); /* DESTBLEND = BLENDFACTOR */
                    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qspr, 24u);
                    ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_sprite);
                } else {
                    float a = cmd->is_alpha ? ((float)cmd->alpha_lvl / 16.0f) : 1.0f;
                    float br = (float)(cmd->boost * 3u) / 31.0f;
                    c1[0] = 0.0f; c1[1] = 0.0f; c1[2] = 0.0f; c1[3] = a;
                    if (cmd->blend_mode != 0u) {
                        c2[0] = (float)cmd->tint_r / 31.0f;
                        c2[1] = (float)cmd->tint_g / 31.0f;
                        c2[2] = (float)cmd->tint_b / 31.0f;
                        c2[3] = 0.0f;
                    } else {
                        c2[0] = br; c2[1] = br; c2[2] = br;
                        c2[3] = (use_xbr_spr && g_filter_mode == 1u) ? 0.24f : 0.0f;
                    }
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, c1, 1u);
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, c2, 1u);
                    if (cmd->blend_mode == 1u) {
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                    } else if (cmd->blend_mode == 2u) {
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 3u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                    } else {
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                        ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  6u);
                    }
                    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qspr, 24u);
                }
                    }
                }
            }

            ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 0u);
            if (g_ps_tint && (g_screen_tint_r != 0 || g_screen_tint_g != 0 || g_screen_tint_b != 0)) {
                float tc[4];
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_tint);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, 0);
                if (g_screen_tint_r > 0 || g_screen_tint_g > 0 || g_screen_tint_b > 0) {
                    tc[0] = g_screen_tint_r > 0 ? (float)g_screen_tint_r / 31.0f : 0.0f;
                    tc[1] = g_screen_tint_g > 0 ? (float)g_screen_tint_g / 31.0f : 0.0f;
                    tc[2] = g_screen_tint_b > 0 ? (float)g_screen_tint_b / 31.0f : 0.0f;
                    if (tc[0] > 1.0f) tc[0] = 1.0f;
                    if (tc[1] > 1.0f) tc[1] = 1.0f;
                    if (tc[2] > 1.0f) tc[2] = 1.0f;
                    tc[3] = 1.0f;
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, tc, 1u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  2u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qfull, 24u);
                }
                if (g_screen_tint_r < 0 || g_screen_tint_g < 0 || g_screen_tint_b < 0) {
                    tc[0] = g_screen_tint_r < 0 ? (float)(-g_screen_tint_r) / 31.0f : 0.0f;
                    tc[1] = g_screen_tint_g < 0 ? (float)(-g_screen_tint_g) / 31.0f : 0.0f;
                    tc[2] = g_screen_tint_b < 0 ? (float)(-g_screen_tint_b) / 31.0f : 0.0f;
                    if (tc[0] > 1.0f) tc[0] = 1.0f;
                    if (tc[1] > 1.0f) tc[1] = 1.0f;
                    if (tc[2] > 1.0f) tc[2] = 1.0f;
                    tc[3] = 1.0f;
                    ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, tc, 1u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 3u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  2u);
                    ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  2u);
                    ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qfull, 24u);
                }
            }
            if (use_ripple) {
                float ru0 = (float)vx / (float)ow;
                float rv0 = (float)vy / (float)oh;
                float ru1 = (float)(vx + vw) / (float)ow;
                float rv1 = (float)(vy + vh) / (float)oh;
                float rc0[4], rc1[4], qpost[24];
                rc0[0] = ru0; rc0[1] = rv0; rc0[2] = (float)vw / (float)ow; rc0[3] = (float)vh / (float)oh;
                rc1[0] = (float)g_screen_ripple_phase; rc1[1] = 0.5f / (float)ow; rc1[2] = 0.5f / (float)oh; rc1[3] = 0.0f;
                qpost[0]  = qfull[0];  qpost[1]  = qfull[1];  qpost[2]  = 0.0f; qpost[3]  = 1.0f; qpost[4]  = ru0; qpost[5]  = rv0;
                qpost[6]  = qfull[6];  qpost[7]  = qfull[7];  qpost[8]  = 0.0f; qpost[9]  = 1.0f; qpost[10] = ru1; qpost[11] = rv0;
                qpost[12] = qfull[12]; qpost[13] = qfull[13]; qpost[14] = 0.0f; qpost[15] = 1.0f; qpost[16] = ru0; qpost[17] = rv1;
                qpost[18] = qfull[18]; qpost[19] = qfull[19]; qpost[20] = 0.0f; qpost[21] = 1.0f; qpost[22] = ru1; qpost[23] = rv1;
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bb);
                ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u, 0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 1u, 3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 2u, 3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 2u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 2u);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_ripple);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, rc0, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, rc1, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_post);
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qpost, 24u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u, 1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 1u);
            }
            if (d3d_surf && g_surf_count > 0u && g_ps_surf) {
                uint32_t si, lp;
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bb);
                ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 0u); /* SCISSORTESTENABLE = 0 */
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  1u); /* ALPHABLENDENABLE = 1 */
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u); /* BLENDOP = ADD */
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  2u); /* SRCBLEND = ONE (premultiplied) */
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  6u); /* DESTBLEND = INVSRCALPHA */
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 1u, 3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 2u, 3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 2u); /* LINEAR */
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 2u); /* LINEAR */
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 7u, 0u);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_surf);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_surf);
                for (lp = 0; lp < 2u; lp++) {
                    for (si = 0; si < g_surf_count; si++) {
                        const SurfCmd* scmd = &g_surf_cmds[si];
                        float sq[24], x0, y0, x1, y1, su0, sv0, su1, sv1;
                        if (scmd->layer != (uint8_t)lp || scmd->ax < 0) continue;
                        x0 = (float)vx + (float)scmd->x * sx_scale - 0.5f;
                        y0 = (float)vy + (float)scmd->y * sy_scale - 0.5f;
                        x1 = x0 + (float)scmd->w * sx_scale;
                        y1 = y0 + (float)scmd->h * sy_scale;
                        su0 = (float)(scmd->ax + 1) / 1024.0f;
                        sv0 = (float)(scmd->ay + 1) /  512.0f;
                        su1 = (float)(scmd->ax + 1 + scmd->w) / 1024.0f;
                        sv1 = (float)(scmd->ay + 1 + scmd->h) /  512.0f;
                        sq[0]  = x0; sq[1]  = y0; sq[2]  = 0.0f; sq[3]  = 1.0f; sq[4]  = su0; sq[5]  = sv0;
                        sq[6]  = x1; sq[7]  = y0; sq[8]  = 0.0f; sq[9]  = 1.0f; sq[10] = su1; sq[11] = sv0;
                        sq[12] = x0; sq[13] = y1; sq[14] = 0.0f; sq[15] = 1.0f; sq[16] = su0; sq[17] = sv1;
                        sq[18] = x1; sq[19] = y1; sq[20] = 0.0f; sq[21] = 1.0f; sq[22] = su1; sq[23] = sv1;
                        ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, sq, 24u);
                    }
                }
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 1u);
            }
            if (want_xbr && g_ps_ov_extract && g_ps_spr_xbr1 && g_ps_spr_xbr2 && g_ps_sprite) {
                static const float kQuad640[24] = {
                     -0.5f,  -0.5f, 0.0f, 1.0f, 0.0f, 0.0f,
                    639.5f,  -0.5f, 0.0f, 1.0f, 1.0f, 0.0f,
                     -0.5f, 479.5f, 0.0f, 1.0f, 0.0f, 1.0f,
                    639.5f, 479.5f, 0.0f, 1.0f, 1.0f, 1.0f,
                };
                static const float kQuadPx1280[24] = {
                     -0.5f,  -0.5f, 0.0f, 1.0f,    0.0f,   0.0f,
                   1279.5f,  -0.5f, 0.0f, 1.0f, 1280.0f,   0.0f,
                     -0.5f, 959.5f, 0.0f, 1.0f,    0.0f, 960.0f,
                   1279.5f, 959.5f, 0.0f, 1.0f, 1280.0f, 960.0f,
                };
                static const float kOvXbr1[4]   = { 0.06f, 0.129633f, 0.0f, 0.0f };
                static const float kOvXbr2[4]   = { 0.06f, 0.175068f, 0.0f, 0.0f };
                static const float kOvBox640[4] = { 0.0f, 0.0f,  639.0f, 479.0f };
                static const float kOvBox1280[4]= { 0.0f, 0.0f, 1279.0f, 959.0f };
                static const float kOvC1[4]     = { 0.0f, 0.0f, 0.0f, 1.0f };
                static const float kOvZero[4]   = { 0.0f, 0.0f, 0.0f, 0.0f };
                D3DViewport9 vp_ov;
                float qov[24];
                float ou0 = -0.5f / 1280.0f, ov0 = -0.5f / 960.0f;
                float ou1 = 1279.5f / 1280.0f, ov1 = 959.5f / 960.0f;

                /* 3a: Extract diff overlay + 2-ring dilated RGB into 640x480 surf_bg */
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  0u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 174u, 0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 1u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 2u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 7u,  0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 11u, 0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 1u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 2u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 5u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 6u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 7u,  0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 11u, 0u);
                vp_ov.X = 0; vp_ov.Y = 0; vp_ov.Width = 640; vp_ov.Height = 480; vp_ov.MinZ = 0.0f; vp_ov.MaxZ = 1.0f;
                ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_ov);
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bg);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_ov_extract);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kOvConst, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_src);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, d3d_mid);
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, kQuad640, 24u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, 0);

                /* 3b: RGBA 2x Super-xBR Pass 1 (640x480 d3d_bg -> 1280x960 surf_p1) */
                vp_ov.Width = 1280; vp_ov.Height = 960;
                ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_ov);
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_p1);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_spr_xbr1);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kOvConst, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, kOvXbr1, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, kOvBox640, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_bg);
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, kQuadPx1280, 24u);

                /* 3c: RGBA 2x Super-xBR Pass 2 (1280x960 d3d_p1 -> 1280x960 surf_p2) */
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_p2);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_spr_xbr2);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP2Base, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, kOvXbr2, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, kOvBox1280, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p1);
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, kQuadPx1280, 24u);

                /* 3d: Composite 1280x960 Super-xBR overlay onto surf_bb via anti-ringing bicubic */
                ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bb);
                ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 27u,  1u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  6u);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_sprite);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP2Base, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, kOvC1, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 2u, kOvZero, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 3u, kOvBox1280, 1u);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 4u, kOvZero, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p2);
                qov[0]  = qfull[0];  qov[1]  = qfull[1];  qov[2]  = 0.0f; qov[3]  = 1.0f; qov[4]  = ou0; qov[5]  = ov0;
                qov[6]  = qfull[6];  qov[7]  = qfull[7];  qov[8]  = 0.0f; qov[9]  = 1.0f; qov[10] = ou1; qov[11] = ov0;
                qov[12] = qfull[12]; qov[13] = qfull[13]; qov[14] = 0.0f; qov[15] = 1.0f; qov[16] = ou0; qov[17] = ov1;
                qov[18] = qfull[18]; qov[19] = qfull[19]; qov[20] = 0.0f; qov[21] = 1.0f; qov[22] = ou1; qov[23] = ov1;
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qov, 24u);
            } else {
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 171u, 1u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 19u,  5u);
                ((DevSetRenderStateFn)vt_at(dev, 57))(dev, 20u,  6u);
                ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_overlay);
                ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kOvConst, 1u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_src);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, d3d_mid);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 1u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 2u,  3u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 5u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 6u,  1u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 7u,  0u);
                ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 1u, 11u, 0u);
                ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qfull, 24u);
                ((DevSetTextureFn)vt_at(dev, 65))(dev, 1u, 0);
            }

            ((SbOpFn)vt_at(sb, 5))(sb);
            rc = 99;
            goto fail_restore;
        }
    }

fallback_v3:
    if (!want_xbr) goto fail_restore;
    if (sb)       { ((ComReleaseFn)vt_at(sb, 2))(sb); sb = 0; }
    if (surf_bb)  { ((ComReleaseFn)vt_at(surf_bb, 2))(surf_bb); surf_bb = 0; }
    if (d3d_post) { ((ComReleaseFn)vt_at(d3d_post, 2))(d3d_post); d3d_post = 0; }
    if (surf_post){ ((ComReleaseFn)vt_at(surf_post, 2))(surf_post); surf_post = 0; }
    if (d3d_surf) { ((ComReleaseFn)vt_at(d3d_surf, 2))(d3d_surf); d3d_surf = 0; }
    if (surf_surf){ ((ComReleaseFn)vt_at(surf_surf, 2))(surf_surf); surf_surf = 0; }
    if (d3d_atlx)  { ((ComReleaseFn)vt_at(d3d_atlx, 2))(d3d_atlx); d3d_atlx = 0; }
    if (surf_atlx) { ((ComReleaseFn)vt_at(surf_atlx, 2))(surf_atlx); surf_atlx = 0; }
    if (d3d_atl)   { ((ComReleaseFn)vt_at(d3d_atl, 2))(d3d_atl); d3d_atl = 0; }
    if (surf_atl) { ((ComReleaseFn)vt_at(surf_atl, 2))(surf_atl); surf_atl = 0; }
    if (d3d_mid)  { ((ComReleaseFn)vt_at(d3d_mid, 2))(d3d_mid); d3d_mid = 0; }
    if (surf_mid) { ((ComReleaseFn)vt_at(surf_mid, 2))(surf_mid); surf_mid = 0; }
    if (d3d_bg)   { ((ComReleaseFn)vt_at(d3d_bg, 2))(d3d_bg); d3d_bg = 0; }
    if (surf_bg)  { ((ComReleaseFn)vt_at(surf_bg, 2))(surf_bg); surf_bg = 0; }
    if (d3d_src)  { ((ComReleaseFn)vt_at(d3d_src, 2))(d3d_src); d3d_src = 0; }
    if (surf_src) { ((ComReleaseFn)vt_at(surf_src, 2))(surf_src); surf_src = 0; }
    if (d3d_p1)   { ((ComReleaseFn)vt_at(d3d_p1, 2))(d3d_p1); d3d_p1 = 0; }
    if (surf_p1)  { ((ComReleaseFn)vt_at(surf_p1, 2))(surf_p1); surf_p1 = 0; }
    if (d3d_p2)   { ((ComReleaseFn)vt_at(d3d_p2, 2))(d3d_p2); d3d_p2 = 0; }
    if (surf_p2)  { ((ComReleaseFn)vt_at(surf_p2, 2))(surf_p2); surf_p2 = 0; }

    if (!bind_and_get_surface(ren, dev, g_tex_src, 1, &surf_src, &d3d_src)) goto fail_restore;
    ((FnSdlRenderCopy)0x509c5f)(ren, tex, 0, 0);
    if (!bind_and_get_surface(ren, dev, g_tex_p1,  1, &surf_p1,  &d3d_p1))  goto fail_restore;
    if (!bind_and_get_surface(ren, dev, g_tex_p2,  1, &surf_p2,  &d3d_p2))  goto fail_restore;
    if (g_ps_bg_cas) {
        if (g_fnSetRenderTarget(ren, 0) != 0) goto fail_restore;
        if (((DevGetRenderTargetFn)vt_at(dev, 38))(dev, 0, &surf_bb) != 0 || !surf_bb) goto fail_restore;
    }
    if (((DevCreateStateBlockFn)vt_at(dev, 59))(dev, 1u, &sb) != 0 || !sb) goto fail_restore;
    ((SbOpFn)vt_at(sb, 4))(sb);
    run_base_upscaler(dev, d3d_src, surf_p1, d3d_p1, surf_p2);
    if (g_ps_bg_cas && surf_bb) {
        int32_t vx = phys.x, vy = phys.y, vw = phys.w, vh = phys.h;
        float qfull[24], cas_p[4];
        D3DViewport9 vp_out;
        ((DevSetRenderTargetFn)vt_at(dev, 37))(dev, 0u, surf_bb);
        vp_out.X = 0; vp_out.Y = 0; vp_out.Width = (uint32_t)ow; vp_out.Height = (uint32_t)oh;
        vp_out.MinZ = 0.0f; vp_out.MaxZ = 1.0f;
        ((DevSetViewportFn)vt_at(dev, 47))(dev, &vp_out);
        qfull[0]  = (float)vx - 0.5f;         qfull[1]  = (float)vy - 0.5f;         qfull[2]  = 0.0f; qfull[3]  = 1.0f; qfull[4]  = 0.0f; qfull[5]  = 0.0f;
        qfull[6]  = (float)(vx + vw) - 0.5f;  qfull[7]  = (float)vy - 0.5f;         qfull[8]  = 0.0f; qfull[9]  = 1.0f; qfull[10] = 1.0f; qfull[11] = 0.0f;
        qfull[12] = (float)vx - 0.5f;         qfull[13] = (float)(vy + vh) - 0.5f;  qfull[14] = 0.0f; qfull[15] = 1.0f; qfull[16] = 0.0f; qfull[17] = 1.0f;
        qfull[18] = (float)(vx + vw) - 0.5f;  qfull[19] = (float)(vy + vh) - 0.5f;  qfull[20] = 0.0f; qfull[21] = 1.0f; qfull[22] = 1.0f; qfull[23] = 1.0f;
        cas_p[0] = (g_filter_mode == 1u) ? 0.35f : 0.0f;
        cas_p[1] = 0.0f; cas_p[2] = 0.0f; cas_p[3] = 0.0f;
        ((DevSetPixelShaderFn)vt_at(dev, 107))(dev, g_ps_bg_cas);
        ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 0u, kConstP2Base, 1u);
        ((DevSetPixelShaderConstFFn)vt_at(dev, 109))(dev, 1u, cas_p, 1u);
        ((DevSetTextureFn)vt_at(dev, 65))(dev, 0u, d3d_p2);
        ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 5u, 2u);
        ((DevSetSamplerStateFn)vt_at(dev, 69))(dev, 0u, 6u, 2u);
        ((DevDrawPrimitiveUPFn)vt_at(dev, 83))(dev, 5u, 2u, qfull, 24u);
        ((SbOpFn)vt_at(sb, 5))(sb);
        rc = 99;
    } else {
        ((SbOpFn)vt_at(sb, 5))(sb);
        rc = 0;
    }

fail_restore:
    g_surf_count = 0u;
    if (sb)       ((ComReleaseFn)vt_at(sb, 2))(sb);
    if (surf_bb)  ((ComReleaseFn)vt_at(surf_bb, 2))(surf_bb);
    if (d3d_post) ((ComReleaseFn)vt_at(d3d_post, 2))(d3d_post);
    if (surf_post)((ComReleaseFn)vt_at(surf_post, 2))(surf_post);
    if (d3d_surf) ((ComReleaseFn)vt_at(d3d_surf, 2))(d3d_surf);
    if (surf_surf)((ComReleaseFn)vt_at(surf_surf, 2))(surf_surf);
    if (d3d_atlx) ((ComReleaseFn)vt_at(d3d_atlx, 2))(d3d_atlx);
    if (surf_atlx)((ComReleaseFn)vt_at(surf_atlx, 2))(surf_atlx);
    if (d3d_atl)  ((ComReleaseFn)vt_at(d3d_atl, 2))(d3d_atl);
    if (surf_atl) ((ComReleaseFn)vt_at(surf_atl, 2))(surf_atl);
    if (d3d_mid)  ((ComReleaseFn)vt_at(d3d_mid, 2))(d3d_mid);
    if (surf_mid) ((ComReleaseFn)vt_at(surf_mid, 2))(surf_mid);
    if (d3d_bg)   ((ComReleaseFn)vt_at(d3d_bg, 2))(d3d_bg);
    if (surf_bg)  ((ComReleaseFn)vt_at(surf_bg, 2))(surf_bg);
    if (d3d_p2)   ((ComReleaseFn)vt_at(d3d_p2, 2))(d3d_p2);
    if (surf_p2)  ((ComReleaseFn)vt_at(surf_p2, 2))(surf_p2);
    if (d3d_p1)   ((ComReleaseFn)vt_at(d3d_p1, 2))(d3d_p1);
    if (surf_p1)  ((ComReleaseFn)vt_at(surf_p1, 2))(surf_p1);
    if (d3d_src)  ((ComReleaseFn)vt_at(d3d_src, 2))(d3d_src);
    if (surf_src) ((ComReleaseFn)vt_at(surf_src, 2))(surf_src);
    if (dev)      ((ComReleaseFn)vt_at(dev, 2))(dev);

    g_fnSetRenderTarget(ren, 0);
    if (rc == 99) return 0;
    if (rc == 0)  return ((FnSdlRenderCopy)0x509c5f)(ren, g_tex_p2, 0, dstrect);
    return ((FnSdlRenderCopy)0x509c5f)(ren, tex, srcrect, dstrect);
}

static int widget_slot_valid(int32_t id) {
    uint32_t cap = *(uint32_t*)0x570b3c;
    uint32_t* table = *(uint32_t**)0x570b38;
    uint32_t slot, surf;
    if (id < 0 || (uint32_t)id >= cap || !table) return 0;
    slot = table[id];
    if (!slot || *(uint8_t*)slot == 0) return 0;
    surf = *(uint32_t*)(slot + 4);
    if (!surf || *(uint32_t*)surf == 0) return 0;
    return 1;
}

static void load_opt5_widgets(void) {
    typedef int32_t (__fastcall *LoadWidgetFn)(void*, uint32_t, int, const char*, int);
    int i;
    if (g_widgets_loaded) return;
    g_widgets_loaded = 1;
    for (i = 0; i < 5; i++) {
        g_row_ids[i] = ((LoadWidgetFn)0x4af910)((void*)0x570b38, 0u, 0, kRowNames[i], 1);
    }
    for (i = 0; i < 4; i++) {
        g_sw_ids[i] = ((LoadWidgetFn)0x4af910)((void*)0x570b38, 0u, 0, kSwNames[i], 1);
    }
}

DLLEXPORT void __cdecl Opt5Draw(void) {
    typedef int (__fastcall *DrawWidgetFn)(void*, uint32_t, int32_t, int, int, int);
    uint32_t sel, ng_idx, xbr_idx;
    int i, ok = 1;
    int32_t* vol0, *vol1;

    opt5_load();
    load_opt5_widgets();

    for (i = 0; i < 5; i++) { if (!widget_slot_valid(g_row_ids[i])) ok = 0; }
    for (i = 0; i < 4; i++) { if (!widget_slot_valid(g_sw_ids[i])) ok = 0; }
    if (!ok) {
        uint32_t saved = *(uint32_t*)0x581494;
        if (saved >= 3u) *(uint32_t*)0x581494 = 2u;
        ((void (__cdecl*)(void))0x5e8600)();
        *(uint32_t*)0x581494 = saved;
        return;
    }

    sel = (*(uint32_t*)0x531b50 == 9u) ? 4u : (*(uint32_t*)0x581494 % 5u);
    ((DrawWidgetFn)0x4afa10)((void*)0x570b38, 0u, g_row_ids[sel], 0, 71, 50);

    ng_idx = (g_duration != 0u ? 0u : 2u) + (sel == 2u ? 1u : 0u);
    ((DrawWidgetFn)0x4afa10)((void*)0x570b38, 0u, g_sw_ids[ng_idx], 0, 203, 145);

    xbr_idx = (g_xbr_enabled != 0u ? 0u : 2u) + (sel == 3u ? 1u : 0u);
    ((DrawWidgetFn)0x4afa10)((void*)0x570b38, 0u, g_sw_ids[xbr_idx], 0, 203, 176);

    vol0 = *(int32_t**)0x5814a4;
    if (vol0) ((DrawWidgetFn)0x4afa10)((void*)0x570b38, 0u, 0x4f, 0, (*vol0 >> 1) + 0x99, 91);
    vol1 = *(int32_t**)0x5814a8;
    if (vol1) ((DrawWidgetFn)0x4afa10)((void*)0x570b38, 0u, 0x4f, 0, (*vol1 >> 1) + 0x99, 123);
}

static void adjust_volume(int row, int nv, int* pchanged) {
    typedef void (__cdecl *VolSetFn)(int);
    int32_t* pvol;
    if (nv < 0) nv = 0;
    if (nv > 127) nv = 127;
    pvol = ((int32_t**)0x5814a4)[row];
    if (!pvol || *pvol == nv) return;
    *pvol = nv;
    if (row == 0) ((VolSetFn)0x4c53f0)(nv);
    else ((VolSetFn)0x4c5410)(nv);
    *pchanged = 1;
}

static void set_duration_val(uint32_t v, int* pchanged) {
    if (g_duration == v) return;
    g_duration = v;
    opt5_save();
    *pchanged = 1;
}

static void set_xbr_val(uint32_t v, int* pchanged) {
    if (g_xbr_enabled == v) return;
    g_xbr_enabled = v;
    opt5_save();
    *pchanged = 1;
}

static void __cdecl opt5_input_impl(int* caller_redraw_flag) {
    typedef int (__cdecl *KeyFn)(void);
    int changed = 0;
    int activate = 0;
    uint32_t row;

    opt5_load();
    row = *(uint32_t*)0x581494 % 5u;
    *(uint32_t*)0x581494 = row;

    if (*(uint32_t*)0x580c88 == 2u) {
        int32_t mx = *(int32_t*)0x53b8c0;
        int32_t my = *(int32_t*)0x53b8c4;
        if (mx >= 95 && mx < 243 && my >= 88 && my < 244) {
            uint32_t hit = 4u;
            if (my < 119) hit = 0u;
            else if (my < 150) hit = 1u;
            else if (my < 181) hit = 2u;
            else if (my < 212) hit = 3u;
            if (hit != row) {
                row = hit;
                *(uint32_t*)0x581494 = row;
                changed = 1;
            }
            if (row < 2u) {
                uint8_t btn = *(uint8_t*)0x580dc0;
                if (btn == 1u || btn == 2u) {
                    if (btn == 2u) *(uint8_t*)0x580dc0 = 0;
                    if (mx >= 153) {
                        adjust_volume((int)row, (mx - 0xa5) * 2, &changed);
                    }
                }
            } else {
                if (*(uint8_t*)0x580dc0 == 2u) {
                    *(uint8_t*)0x580dc0 = 0;
                    activate = 1;
                }
            }
        }
    } else {
        if (((KeyFn)0x4e1e80)()) {
            row = (row + 4u) % 5u;
            *(uint32_t*)0x581494 = row;
            changed = 1;
        }
        if (((KeyFn)0x4e0c90)()) {
            row = (row + 1u) % 5u;
            *(uint32_t*)0x581494 = row;
            changed = 1;
        }
        if (((KeyFn)0x4e1740)()) {
            if (row < 2u) {
                int32_t* pvol = ((int32_t**)0x5814a4)[row];
                if (pvol) adjust_volume((int)row, *pvol - 13, &changed);
            } else if (row == 2u) {
                set_duration_val(0u, &changed);
            } else if (row == 3u) {
                set_xbr_val(0u, &changed);
            }
        }
        if (((KeyFn)0x4e1bc0)()) {
            if (row < 2u) {
                int32_t* pvol = ((int32_t**)0x5814a4)[row];
                if (pvol) adjust_volume((int)row, *pvol + 13, &changed);
            } else if (row == 2u) {
                set_duration_val(10000u, &changed);
            } else if (row == 3u) {
                set_xbr_val(1u, &changed);
            }
        }
    }

    if (((KeyFn)0x4e0a90)() || activate) {
        row = *(uint32_t*)0x581494;
        if (row == 2u) {
            set_duration_val(g_duration ^ 10000u, &changed);
            ((KeyFn)0x4e0a40)();
        } else if (row == 3u) {
            set_xbr_val(g_xbr_enabled ^ 1u, &changed);
            ((KeyFn)0x4e0a40)();
        } else if (row == 4u) {
            *(uint32_t*)0x531b50 = 9u;
            *(uint32_t*)0x581494 = 0u;
            *(uint32_t*)0x581498 = 1u;
            *(uint32_t*)0x58149c = 0u;
            changed = 1;
            ((KeyFn)0x4e0a40)();
        }
    }

    if (changed) {
        ((void (__cdecl*)(int32_t))0x4f3280)(*(int32_t*)0x5814c8);
        *caller_redraw_flag = 1;
    }
}

DLLEXPORT void __declspec(naked) Opt5Input(void) {
    __asm {
        pushfd
        pushad
        lea eax, [ebp - 0x10]
        push eax
        call opt5_input_impl
        add esp, 4
        popad
        popfd
        push 0x4bb1b7
        ret
    }
}

static int ensure_input_apis(void) {
    void* sdl2;
    if (g_inp_apis_resolved) {
        return g_fnGetKeyboardFocus && g_fnGetMouseState &&
               g_fnGetWindowGrab && g_fnSetWindowGrab && g_fnGetHint;
    }
    g_inp_apis_resolved = 1u;
    sdl2 = (*(FnGetModuleHandleW*)0x50d030)(kSdl2W);
    if (!sdl2) return 0;
    g_fnGetKeyboardFocus = (FnSdlGetKeyboardFocus)find_pe_export(sdl2, "SDL_GetKeyboardFocus");
    g_fnGetMouseState    = (FnSdlGetMouseState)   find_pe_export(sdl2, "SDL_GetMouseState");
    g_fnGetWindowGrab    = (FnSdlGetWindowGrab)   find_pe_export(sdl2, "SDL_GetWindowGrab");
    g_fnSetWindowGrab    = (FnSdlSetWindowGrab)   find_pe_export(sdl2, "SDL_SetWindowGrab");
    g_fnGetHint          = (FnSdlGetHint)         find_pe_export(sdl2, "SDL_GetHint");
    g_fnGetWindowSize    = (FnSdlGetWindowSize)   find_pe_export(sdl2, "SDL_GetWindowSize");
    return g_fnGetKeyboardFocus && g_fnGetMouseState &&
           g_fnGetWindowGrab && g_fnSetWindowGrab && g_fnGetHint;
}

static void clear_mouse_dir_slots(void) {
    static const uint32_t kDirSlots[4] = { 0x00580cd0u, 0x00580ce4u, 0x00580cf8u, 0x00580d0cu };
    int i;
    for (i = 0; i < 4; i++) {
        uint8_t* slot = (uint8_t*)kDirSlots[i];
        if (*(uint32_t*)(slot + 12) == 2u && *(uint32_t*)(slot + 16) == 0u) {
            *slot = 0u;
        }
    }
}

static void release_win_grab(void) {
    if (g_grab_owned && g_fnSetWindowGrab) {
        g_fnSetWindowGrab(g_grab_owned, g_grab_prior);
        g_grab_owned = 0;
    }
}

static void __cdecl input_frame_post_impl(void) {
    void* win;
    int mx = 0, my = 0;
    uint32_t buttons;

    /* Always clear stale mouse-synthesized direction slots (device==2, scancode==0)
       when LMB is no longer held so they can never fight keyboard movement keys. */
    if (*(uint8_t*)0x00580dc0 != 1u) {
        clear_mouse_dir_slots();
    }

    if (!ensure_input_apis()) {
        release_win_grab();
        return;
    }

    win = g_fnGetKeyboardFocus();
    if (!win) {
        if (*(uint32_t*)0x00580c88 == 2u && *(uint8_t*)0x00580dc0 == 1u) {
            *(uint8_t*)0x00580dc0 = 0u;
        }
        clear_mouse_dir_slots();
        release_win_grab();
        return;
    }

    if (g_grab_owned && g_grab_owned != win) {
        release_win_grab();
    }

    if (*(uint32_t*)0x00531b80 != 0u ||
        *(uint32_t*)0x0053b8d8 != 0u ||
        *(uint32_t*)0x0056ffc4 != 0u ||
        *(uint32_t*)0x0056ffc0 != 0u ||
        (*(uint32_t*)0x0053b628 & 0x40u) != 0u ||
        *(uint32_t*)0x00580c88 != 2u ||
        *(uint8_t*)0x00580dc0 != 1u) {
        if (g_grab_owned) {
            release_win_grab();
            clear_mouse_dir_slots();
        }
        return;
    }

    buttons = g_fnGetMouseState(&mx, &my);
    if ((buttons & 1u) == 0u) {
        *(uint8_t*)0x00580dc0 = 0u;
        clear_mouse_dir_slots();
        release_win_grab();
        return;
    }

    if (g_grab_owned) return;

    /* Never grab window on top-right MenuIcon click hotspot (x > 610, y < 50),
       and never wipe [0x580dc0] so the click cleanly completes on button-up. */
    if (*(int32_t*)0x0053b8c0 > 610 && *(int32_t*)0x0053b8c4 < 50) {
        return;
    }

    /* Compare raw SDL_GetMouseState window coordinates against the TRUE physical viewport
       (accounting for 16:9 fullscreen pillarbox and >100% DPI windowed scaling).
       If outside viewport, simply decline grab without wiping [0x580dc0]. */
    {
        int win_w = 0, win_h = 0;
        int32_t lw = *(int32_t*)0x005812dc;
        int32_t lh = *(int32_t*)0x005812e0;
        SdlRect vp;
        if (g_fnGetWindowSize) {
            g_fnGetWindowSize(win, &win_w, &win_h);
        }
        if (win_w > 0 && win_h > 0 && lw > 0 && lh > 0) {
            ComputePhysicalViewport(win_w, win_h, lw, lh, 0, &vp);
        } else {
            vp.x = *(int32_t*)0x005812d4;
            vp.y = *(int32_t*)0x005812d8;
            vp.w = lw;
            vp.h = lh;
        }
        if (mx < vp.x || mx >= vp.x + vp.w || my < vp.y || my >= vp.y + vp.h) {
            return;
        }
    }

    g_grab_prior = g_fnGetWindowGrab(win);
    if (g_grab_prior == 0) {
        const char* hint = g_fnGetHint("SDL_GRAB_KEYBOARD");
        if (hint && hint[0] == '1') return;
        g_fnSetWindowGrab(win, 1);
        if (g_fnGetWindowGrab(win) == 0) return;
    }
    g_grab_owned = win;
}

DLLEXPORT void __declspec(naked) HookInputFrame(void) {
    __asm {
        mov eax, 0x004a97c0
        call eax
        pushfd
        pushad
        call input_frame_post_impl
        popad
        popfd
        ret
    }
}

static void call_thiscall_i1(uint32_t fn, void* obj, int32_t a1) {
    __asm {
        push a1
        mov ecx, obj
        mov eax, fn
        call eax
    }
}

static int32_t call_thiscall_i1_ret(uint32_t fn, void* obj, int32_t a1) {
    int32_t r;
    __asm {
        push a1
        mov ecx, obj
        mov eax, fn
        call eax
        mov r, eax
    }
    return r;
}

static void call_thiscall_i2(uint32_t fn, void* obj, int32_t a1, int32_t a2) {
    __asm {
        push a2
        push a1
        mov ecx, obj
        mov eax, fn
        call eax
    }
}

static void call_thiscall_f2(uint32_t fn, void* obj, float a1, float a2) {
    __asm {
        push a2
        push a1
        mov ecx, obj
        mov eax, fn
        call eax
    }
}

static void __cdecl map_transition_exit_impl(int32_t eligible, uint32_t saved_ts) {
    void* win;
    int mx = 0, my = 0;
    int32_t lx, ly, gx, gy;
    uint32_t buttons;
    uint16_t enc;

    if (eligible != 1) return;
    if (*(uint32_t*)0x00531b80 != 0u ||
        *(uint32_t*)0x0053b8d8 != 0u ||
        *(uint32_t*)0x0056ffc4 != 0u ||
        *(uint32_t*)0x0056ffc0 != 0u ||
        *(uint32_t*)0x00580c88 != 2u ||
        (*(uint32_t*)0x0053b628 & 0x40u) != 0u) return;
    enc = *(uint16_t*)0x005628e8;
    if (enc != 0xffffu && enc != 0xfffdu) return;
    if (!ensure_input_apis()) return;
    win = g_fnGetKeyboardFocus();
    if (!win) return;
    buttons = g_fnGetMouseState(&mx, &my);
    if ((buttons & 1u) == 0u) return;

    {
        int win_w = 0, win_h = 0;
        int32_t lw = *(int32_t*)0x005812dc;
        int32_t lh = *(int32_t*)0x005812e0;
        SdlRect vp;
        if (g_fnGetWindowSize) {
            g_fnGetWindowSize(win, &win_w, &win_h);
        }
        if (win_w > 0 && win_h > 0 && lw > 0 && lh > 0) {
            ComputePhysicalViewport(win_w, win_h, lw, lh, 0, &vp);
            if (vp.w > 0 && vp.h > 0) {
                lx = (int32_t)((float)(mx - vp.x) * (float)lw / (float)vp.w + 0.5f);
                ly = (int32_t)((float)(my - vp.y) * (float)lh / (float)vp.h + 0.5f);
            } else {
                lx = mx; ly = my;
            }
        } else {
            lx = mx; ly = my;
        }
        if (lw > 0) {
            if (lx < 0) lx = 0;
            if (lx >= lw) lx = lw - 1;
        }
        if (lh > 0) {
            if (ly < 0) ly = 0;
            if (ly >= lh) ly = lh - 1;
        }
    }

    call_thiscall_i1(0x004adf60u, (void*)0x00580b38, 2);
    *(int32_t*)0x005811cc = lx;
    *(int32_t*)0x005811d0 = ly;
    gx = call_thiscall_i1_ret(0x004adfa0u, (void*)0x00581280, lx - *(int32_t*)0x005812d4);
    gy = call_thiscall_i1_ret(0x004adff0u, (void*)0x00581280, ly - *(int32_t*)0x005812d8);
    call_thiscall_f2(0x004a8850u, (void*)0x00580b38, (float)gx, (float)gy);
    call_thiscall_i2(0x004a9330u, (void*)0x00580b38, 0x0f, 1);
    *(uint32_t*)0x00580dc4 = saved_ts;
}

DLLEXPORT void __declspec(naked) HookMapTransitionExit(void) {
    __asm {
        pushfd
        pushad
        push dword ptr [ebp - 8]
        push dword ptr [ebp - 4]
        call map_transition_exit_impl
        add esp, 8
        popad
        popfd
        mov eax, 1
        mov esp, ebp
        pop ebp
        ret
    }
}
