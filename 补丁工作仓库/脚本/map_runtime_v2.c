/* Freestanding x86 V2 HD Map Runtime: Shared Parchment + Pure-Transparent Overlays
 *
 * Supports true 2x (1280x960, 32-bit RGBA) HD rendering directly via D3D9 GPU bridge
 * (V2MapBridge -> gpu_compositor_v1.c), plus automatic 2x->1x software fallback onto
 * 640x480 when HD mode is disabled or window <= 640x480.
 *
 * - Manifest: Resource\np_maps_v2.bin ('NPM2' v2)
 * - Fog masks & RLE save (np_maps_v2_%d.dat, 'NMV2') stay compact 1x logical coords,
 *   with automatic read-only import of legacy V1 sidecars (NMF2/NLR4/NLP1/NSP1).
 * - Active-page lazy loading & immediate SDL_FreeSurface on page switch (ZERO 0x570b38 slots).
 */

typedef unsigned char      uint8_t;
typedef signed char        int8_t;
typedef unsigned short     uint16_t;
typedef short              int16_t;
typedef unsigned int       uint32_t;
typedef int                int32_t;

#include "v2_map_gpu_bridge.h"

#define DLLEXPORT __declspec(dllexport)

/* ---- Native addresses (verified against v0.4.0 NewPAL_Release.exe) ---- */
#define ADDR_RESOURCE_PATH     0x00458c50u
#define ADDR_SAVE_PATH         0x00458cf0u
#define ADDR_PATH_MGR          0x005352e0u
#define ADDR_FILE_OPEN         0x00458f60u
#define ADDR_FILE_READ         0x00459110u
#define ADDR_FILE_WRITE        0x00459190u
#define ADDR_FILE_CLOSE        0x00458f40u
#define ADDR_SPRINTF           0x0041a240u
#define ADDR_LOAD_PNG          0x004ab550u
#define ADDR_BLIT_SURFACE      0x004aa190u
#define ADDR_SCREEN_MGR        0x00581280u
#define ADDR_READ_NATIVE_VAR   0x0049e2f0u
#define ADDR_NATIVE_FRAME      0x004653b0u
#define ADDR_NATIVE_LOAD       0x004c5c70u
#define ADDR_RESET_CONT        0x004691a6u
#define ADDR_MAP_OPEN          0x005ef000u
#define ADDR_MAP_CLOSE         0x005ed0afu
#define ADDR_WALK_SLOT         0x005f3004u
#define ADDR_WALK_HASH1        0x005f3008u
#define ADDR_WALK_HASH2        0x005f300cu
#define ADDR_WALK_TOTAL        0x005f3010u
#define ADDR_WALK_SIG_OK       0x005f3014u
#define ADDR_WALK_FINGERPRINT  0x005f0610u

/* IAT slots */
#define IAT_SDL_CREATE_SURF    0x0050d114u
#define IAT_SDL_FREE_SURFACE   0x0050d138u
#define IAT_SDL_LOCK_SURFACE   0x0050d180u
#define IAT_SDL_UNLOCK_SURFACE 0x0050d09cu
#define IAT_SDL_MALLOC         0x0050d0a0u
#define IAT_SDL_FREE           0x0050d24cu
#define IAT_STEAM_CALLBACKS    0x0050d4b8u

/* Native game globals */
#define G_PLAYER_IDX           0x0053a5fcu
#define G_ACTOR_COUNT          0x0052cda0u
#define G_ACTOR_TABLE          0x0053e8c8u
#define G_SCENE_ID             0x0053d064u
#define G_MAP_W                0x0053ccd0u
#define G_MAP_H                0x0053ccd4u
#define G_UI_OVERLAY_FLAG      0x0053b8d8u

/* ---- V2 Manifest ('NPM2' v2) & Save ('NMV2') definitions ---- */
#define NPM2_MAGIC             0x324d504eu  /* 'NPM2' */
#define NPM2_VERSION           2u
#define NMV2_MAGIC             0x32564d4eu  /* 'NMV2' */
#define NMV2_VERSION           1u

#define MAX_SCENES             512u
#define MAX_PAGES              128u
#define MAX_FAMILIES           32u
#define MAX_PAGE_SCENES        64u
#define MAX_PAGE_LINKS         48u
#define MAX_PAGE_PLATES        32u

#define PAGE_FLAG_DREAM_PLAYER 1u

#define SCENE_FLAG_EXCLUSIVE      1u
#define SCENE_FLAG_SAMPLE_EVENTS  2u
#define SCENE_FLAG_USE_LUT        4u
#define SCENE_FLAG_BRUSH_SMALL    8u

#define LINK_FLAG_VISITED_ONLY    1u
#define LINK_FLAG_EXCLUSIVE_MATCH 2u

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t canvas_w;       /* 1280 for 2x HD */
    uint16_t canvas_h;       /* 960  for 2x HD */
    uint16_t art_scale;      /* 2 */
    uint16_t reserved0;
    uint32_t page_count;
    uint32_t scene_count;
    uint32_t link_count;
    uint32_t plate_count;
    uint32_t family_count;
    uint32_t brush60_off;
    uint32_t brush30_off;
    uint32_t lut_off;
    uint32_t lut_bytes;
    uint32_t str_off;
    uint32_t str_bytes;
    uint32_t total_size;
    uint32_t checksum;
} MapV2Header;

typedef struct {
    uint16_t page_id;
    uint16_t dungeon_id;
    uint32_t flags;
    uint32_t title_str_off;
    int16_t  title_x, title_y;
    uint32_t leg_str_off;
    int16_t  leg_x, leg_y;
    uint32_t cap_str_off;
    int16_t  cap_x, cap_y;
} PageEntry;

typedef struct {
    uint16_t scene_id;
    uint16_t page_id;
    uint16_t family_id;
    uint16_t flags;
    uint32_t flag_addr;
    uint8_t  flag_mask;
    uint8_t  flag_expect;
    uint16_t native_w;
    uint16_t native_h;
    uint16_t num_y;          /* 0 = use numerator for Y; nonzero = separate Y numerator */
    int32_t  numerator;
    int32_t  tx;
    int32_t  ty;
    uint32_t lut_off;
    int16_t  fog_x, fog_y;     /* 1x logical 640x480 fog bbox */
    uint16_t fog_w, fog_h;
    int16_t  hd_x, hd_y;       /* 2x HD 1280x960 draw bbox (exact PNG dims) */
    uint16_t hd_w, hd_h;
    uint32_t terrain_str_off;
    uint32_t state_str_off;
    int16_t  state_x, state_y;
    uint32_t cap_str_off;
    int16_t  cap_x, cap_y;
} SceneEntry;

typedef struct {
    uint16_t page_id;
    uint16_t flags;
    uint16_t scene_a;
    uint16_t scene_b;
    int16_t  ax, ay;           /* 1x logical 640x480 fog test endpoints */
    int16_t  bx, by;
    int16_t  draw_x, draw_y;   /* 2x HD 1280x960 draw coords */
    uint32_t file_str_off;
    uint16_t active_actors[4];
    uint16_t cond_actor;
    uint16_t cond_param;
    int32_t  cond_value;
    uint32_t cond_value_is_true;
} LinkEntry;

typedef struct {
    uint16_t page_id;
    uint16_t unlock_count;
    uint16_t unlock_scenes[4];
    int16_t  draw_x, draw_y;   /* 2x HD 1280x960 draw coords */
    uint32_t file_str_off;
} NameplateEntry;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t slot;
    uint32_t hash1;
    uint32_t hash2;
    uint32_t total;
    uint32_t scene_chunk_count;
    uint32_t family_count;
    uint32_t payload_bytes;
    uint32_t checksum;
} SaveV2Header;
#pragma pack(pop)

/* ---- Minimal SDL_Surface / SDL_PixelFormat layouts ---- */
typedef struct {
    uint32_t format;
    void*    palette;
    uint8_t  BitsPerPixel;
    uint8_t  BytesPerPixel;
    uint8_t  padding[2];
    uint32_t Rmask;
    uint32_t Gmask;
    uint32_t Bmask;
    uint32_t Amask;
    uint8_t  Rloss, Gloss, Bloss, Aloss;
    uint8_t  Rshift, Gshift, Bshift, Ashift;
} SdlPixelFormat;

typedef struct {
    uint32_t        flags;
    SdlPixelFormat* format;
    int32_t         w;
    int32_t         h;
    int32_t         pitch;
    uint8_t*        pixels;
} SdlSurface;

/* ---- Function pointer types ---- */
typedef void*       (__cdecl *FnFileOpen)(const char*, uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint8_t     (__cdecl *FnFileRW)(void*, void*, uint32_t, uint32_t*);
typedef uint8_t     (__cdecl *FnFileClose)(void*);
typedef int         (__cdecl *FnSprintf)(char*, const char*, ...);
typedef SdlSurface* (__stdcall *FnLoadPng)(const char*);
typedef int         (__cdecl *FnReadVar)(uint32_t, uint32_t, uint32_t*, uint32_t);
typedef uint32_t    (__cdecl *FnNativeLoad)(uint32_t, uint32_t, uint32_t);
typedef void        (__cdecl *FnVoid)(void);
typedef SdlSurface* (__cdecl *FnSdlCreateSurf)(uint32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void        (__cdecl *FnSdlFreeSurf)(SdlSurface*);
typedef int         (__cdecl *FnSdlLockSurf)(SdlSurface*);
typedef void        (__cdecl *FnSdlUnlockSurf)(SdlSurface*);
typedef void*       (__cdecl *FnSdlMalloc)(uint32_t);
typedef void        (__cdecl *FnSdlFree)(void*);

static void* sdl_malloc(uint32_t n) { return (*(FnSdlMalloc*)IAT_SDL_MALLOC)(n); }
static void sdl_free(void* p) { if (p) (*(FnSdlFree*)IAT_SDL_FREE)(p); }
static void sdl_free_surface(SdlSurface* s) { if (s) (*(FnSdlFreeSurf*)IAT_SDL_FREE_SURFACE)(s); }
static int sdl_lock_surface(SdlSurface* s) { return (*(FnSdlLockSurf*)IAT_SDL_LOCK_SURFACE)(s); }
static void sdl_unlock_surface(SdlSurface* s) { (*(FnSdlUnlockSurf*)IAT_SDL_UNLOCK_SURFACE)(s); }

static const char* call_resource_path(const char* rel) {
    const char* res;
    __asm {
        push rel
        mov ecx, ADDR_PATH_MGR
        mov eax, ADDR_RESOURCE_PATH
        call eax
        mov res, eax
    }
    return res;
}
static const char* call_save_path(const char* rel) {
    const char* res;
    __asm {
        push rel
        mov ecx, ADDR_PATH_MGR
        mov eax, ADDR_SAVE_PATH
        call eax
        mov res, eax
    }
    return res;
}
static void call_blit_surface(int32_t x, int32_t y, SdlSurface* s) {
    if (!s) return;
    __asm {
        push s
        push y
        push x
        mov ecx, ADDR_SCREEN_MGR
        mov eax, ADDR_BLIT_SURFACE
        call eax
    }
}
static void call_walk_fingerprint(void) {
    __asm {
        pushad
        mov eax, ADDR_WALK_FINGERPRINT
        call eax
        popad
    }
}

static void zero_bytes(void* dst, uint32_t n) {
    volatile uint8_t* p = (volatile uint8_t*)dst;
    uint32_t i;
    for (i = 0; i < n; i++) p[i] = 0;
}
static void copy_bytes(void* dst, const void* src, uint32_t n) {
    volatile uint8_t* d = (volatile uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    uint32_t i;
    for (i = 0; i < n; i++) d[i] = s[i];
}
static uint32_t fnv1a_bytes(const uint8_t* data, uint32_t len, uint32_t h) {
    uint32_t i;
    for (i = 0; i < len; i++) { h ^= (uint32_t)data[i]; h *= 0x01000193u; }
    return h;
}
static uint32_t fnv1a_dwords(const uint32_t* data, uint32_t count, uint32_t h) {
    uint32_t i;
    for (i = 0; i < count; i++) { h ^= data[i]; h *= 0x01000193u; }
    return h;
}

/* ---- Exported GPU Bridge Global (accessed by gpu_compositor_v1.c) ---- */
DLLEXPORT V2MapGpuBridge V2MapBridge;

/* ---- Runtime Global State ---- */
static uint8_t*         g_manifest_buf = 0;
static uint32_t         g_manifest_tried = 0;
static uint32_t         g_manifest_ok = 0;
static MapV2Header*     g_hdr = 0;
static PageEntry*       g_pages = 0;
static SceneEntry*      g_scenes = 0;
static LinkEntry*       g_links = 0;
static NameplateEntry*  g_plates = 0;
static uint16_t*        g_family_defaults = 0;
static uint8_t*         g_brush60 = 0;
static uint8_t*         g_brush30 = 0;
static uint8_t*         g_lut_pool = 0;
static const char*      g_str_pool = 0;

/* Exploration state (up to 512 scenes) */
static uint32_t         g_visited[MAX_SCENES / 32u];
static uint8_t*         g_scene_mask[MAX_SCENES];
static uint32_t         g_scene_fog_gen[MAX_SCENES];
static uint16_t         g_family_active[MAX_FAMILIES + 1u];

/* Current frame selection */
static int32_t          g_cur_scene_idx = -1;
static int32_t          g_cur_page_id = -1;
static int32_t          g_cur_px = 0;       /* 1x 640x480 logical coords */
static int32_t          g_cur_py = 0;
static int32_t          g_cur_px_hd = 0;    /* 2x 1280x960 sub-pixel HD coords */
static int32_t          g_cur_py_hd = 0;
static uint32_t         g_cur_point = 0;
static uint32_t         g_last_point = 0xffffffffu;
static int32_t          g_last_scene_idx = -1;
static uint32_t         g_io_error = 0;
static uint32_t         g_save_matched = 0;

/* Shared permanent HD surfaces */
static uint32_t         g_shared_loaded = 0;
static SdlSurface*      g_surf_paper = 0;
static SdlSurface*      g_surf_player_lr = 0;
static SdlSurface*      g_surf_player_dm = 0;
static SdlSurface*      g_sw_fallback_surf = 0; /* 640x480 RGBA32 allocated only if HD OFF */

/* Active-page lazy HD surface cache */
static int32_t          g_loaded_page_id = -1;
static uint32_t         g_page_gen_seq = 1u;
static SdlSurface*      g_pg_title = 0;
static SdlSurface*      g_pg_leg = 0;
static SdlSurface*      g_pg_cap = 0;

static uint32_t         g_pg_scene_count = 0;
static uint16_t         g_pg_scene_idx[MAX_PAGE_SCENES];
static SdlSurface*      g_pg_scene_surf[MAX_PAGE_SCENES];

static uint32_t         g_pg_link_count = 0;
static uint16_t         g_pg_link_idx[MAX_PAGE_LINKS];
static SdlSurface*      g_pg_link_surf[MAX_PAGE_LINKS];

static uint32_t         g_pg_plate_count = 0;
static uint16_t         g_pg_plate_idx[MAX_PAGE_PLATES];
static SdlSurface*      g_pg_plate_surf[MAX_PAGE_PLATES];

static int32_t          g_loaded_caption_scene = -1;
static SdlSurface*      g_sc_state_surf = 0;
static SdlSurface*      g_sc_cap_surf = 0;

static char             g_name_buf[128];

/* ---- Helpers ---- */
static uint32_t is_visited(uint32_t idx) {
    if (idx >= MAX_SCENES) return 0u;
    return (g_visited[idx >> 5u] >> (idx & 31u)) & 1u;
}
static void set_visited(uint32_t idx) {
    if (idx < MAX_SCENES) g_visited[idx >> 5u] |= (1u << (idx & 31u));
}
static const char* str_at(uint32_t off) {
    if (!g_str_pool || off == 0xffffffffu || off >= g_hdr->str_bytes) return 0;
    return g_str_pool + off;
}
static SdlSurface* load_res_png(const char* relname) {
    const char* full;
    SdlSurface* res;
    if (!relname || relname[0] == '\0') return 0;
    full = call_resource_path(relname);
    if (!full) return 0;
    __asm {
        push full
        mov ecx, ADDR_SCREEN_MGR
        mov eax, ADDR_LOAD_PNG
        call eax
        mov res, eax
    }
    return res;
}

static void reset_family_defaults(void) {
    uint32_t f;
    zero_bytes(g_family_active, sizeof(g_family_active));
    if (g_hdr && g_family_defaults) {
        uint32_t fc = g_hdr->family_count;
        if (fc > MAX_FAMILIES) fc = MAX_FAMILIES;
        for (f = 1u; f <= fc; f++) g_family_active[f] = g_family_defaults[f - 1u];
    }
}

/* ---- Manifest Loader (Resource\np_maps_v2.bin) ---- */
static uint32_t ensure_manifest(void) {
    const char* full;
    void* fh;
    MapV2Header tmp;
    uint32_t nread = 0, off, calc, fam_pad;
    uint8_t ok;
    uint8_t* buf;

    if (g_manifest_tried) return g_manifest_ok;
    g_manifest_tried = 1u;
    g_manifest_ok = 0u;
    V2MapBridge.magic = V2_BRIDGE_MAGIC;

    full = call_resource_path("np_maps_v2.bin");
    if (!full) return 0u;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u);
    if (!fh) return 0u;

    ok = ((FnFileRW)ADDR_FILE_READ)(fh, &tmp, (uint32_t)sizeof(MapV2Header), &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (!ok || nread != (uint32_t)sizeof(MapV2Header) ||
        tmp.magic != NPM2_MAGIC || tmp.version != NPM2_VERSION ||
        tmp.total_size < (uint32_t)sizeof(MapV2Header) || tmp.total_size > (4u * 1024u * 1024u) ||
        tmp.page_count == 0u || tmp.page_count > MAX_PAGES ||
        tmp.scene_count == 0u || tmp.scene_count > MAX_SCENES ||
        tmp.family_count > MAX_FAMILIES ||
        (tmp.art_scale != 1u && tmp.art_scale != 2u)) {
        return 0u;
    }

    buf = (uint8_t*)sdl_malloc(tmp.total_size);
    if (!buf) return 0u;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u);
    if (!fh) { sdl_free(buf); return 0u; }
    nread = 0;
    ok = ((FnFileRW)ADDR_FILE_READ)(fh, buf, tmp.total_size, &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (!ok || nread != tmp.total_size) { sdl_free(buf); return 0u; }

    calc = fnv1a_bytes(buf + sizeof(MapV2Header), tmp.total_size - (uint32_t)sizeof(MapV2Header), 0x811c9dc5u);
    if (calc != tmp.checksum) { sdl_free(buf); return 0u; }

    off = (uint32_t)sizeof(MapV2Header);
    g_hdr = (MapV2Header*)buf;
    g_pages = (PageEntry*)(buf + off); off += tmp.page_count * (uint32_t)sizeof(PageEntry);
    g_scenes = (SceneEntry*)(buf + off); off += tmp.scene_count * (uint32_t)sizeof(SceneEntry);
    g_links = (LinkEntry*)(buf + off); off += tmp.link_count * (uint32_t)sizeof(LinkEntry);
    g_plates = (NameplateEntry*)(buf + off); off += tmp.plate_count * (uint32_t)sizeof(NameplateEntry);
    g_family_defaults = (uint16_t*)(buf + off);
    fam_pad = ((tmp.family_count * 2u) + 3u) & ~3u;
    off += fam_pad;

    if (off > tmp.total_size ||
        tmp.brush60_off + 121u * 121u > tmp.total_size ||
        tmp.brush30_off + 61u * 61u > tmp.total_size ||
        tmp.lut_off + tmp.lut_bytes > tmp.total_size ||
        tmp.str_off + tmp.str_bytes > tmp.total_size) {
        sdl_free(buf); g_hdr = 0; return 0u;
    }

    g_brush60 = buf + tmp.brush60_off;
    g_brush30 = buf + tmp.brush30_off;
    g_lut_pool = buf + tmp.lut_off;
    g_str_pool = (const char*)(buf + tmp.str_off);
    g_manifest_buf = buf;
    g_manifest_ok = 1u;
    V2MapBridge.canvas_w = tmp.canvas_w;
    V2MapBridge.canvas_h = tmp.canvas_h;
    reset_family_defaults();
    return 1u;
}

/* ---- Surface Cache ---- */
static void unload_caption_surfaces(void) {
    if (g_sc_state_surf || g_sc_cap_surf) g_page_gen_seq++;
    sdl_free_surface(g_sc_state_surf); g_sc_state_surf = 0;
    sdl_free_surface(g_sc_cap_surf);   g_sc_cap_surf = 0;
    g_loaded_caption_scene = -1;
}

static void unload_page_cache(void) {
    uint32_t i;
    unload_caption_surfaces();
    sdl_free_surface(g_pg_title); g_pg_title = 0;
    sdl_free_surface(g_pg_leg);   g_pg_leg = 0;
    sdl_free_surface(g_pg_cap);   g_pg_cap = 0;
    for (i = 0; i < g_pg_scene_count; i++) { sdl_free_surface(g_pg_scene_surf[i]); g_pg_scene_surf[i] = 0; }
    g_pg_scene_count = 0;
    for (i = 0; i < g_pg_link_count; i++) { sdl_free_surface(g_pg_link_surf[i]); g_pg_link_surf[i] = 0; }
    g_pg_link_count = 0;
    for (i = 0; i < g_pg_plate_count; i++) { sdl_free_surface(g_pg_plate_surf[i]); g_pg_plate_surf[i] = 0; }
    g_pg_plate_count = 0;
    g_loaded_page_id = -1;
    g_page_gen_seq++;
}

static uint32_t ensure_shared_surfaces(void) {
    if (!g_shared_loaded) {
        g_shared_loaded = 1u;
        g_surf_paper = load_res_png("np_map_paper_shared_hd.png");
        g_surf_player_lr = load_res_png("np_m2_player_lr_hd.png");
        g_surf_player_dm = load_res_png("np_m2_player_dm_hd.png");
    }
    return (g_surf_paper != 0 && g_surf_player_lr != 0) ? 1u : 0u;
}

static uint32_t ensure_page_loaded(uint16_t page_id) {
    PageEntry* pe;
    uint32_t i;
    if (g_loaded_page_id == (int32_t)page_id) return 1u;
    unload_page_cache();
    if (!g_hdr || page_id >= g_hdr->page_count) return 0u;
    pe = &g_pages[page_id];

    if (pe->title_str_off != 0xffffffffu) {
        g_pg_title = load_res_png(str_at(pe->title_str_off));
        if (!g_pg_title) return 0u;
    }
    if (pe->leg_str_off != 0xffffffffu) {
        g_pg_leg = load_res_png(str_at(pe->leg_str_off));
        if (!g_pg_leg) { unload_page_cache(); return 0u; }
    }
    if (pe->cap_str_off != 0xffffffffu) {
        g_pg_cap = load_res_png(str_at(pe->cap_str_off));
        if (!g_pg_cap) { unload_page_cache(); return 0u; }
    }

    for (i = 0; i < g_hdr->scene_count; i++) {
        SceneEntry* sc = &g_scenes[i];
        SdlSurface* s;
        if (sc->page_id != page_id) continue;
        if (g_pg_scene_count >= MAX_PAGE_SCENES) { unload_page_cache(); return 0u; }
        s = load_res_png(str_at(sc->terrain_str_off));
        if (!s) { unload_page_cache(); return 0u; }
        g_pg_scene_idx[g_pg_scene_count] = (uint16_t)i;
        g_pg_scene_surf[g_pg_scene_count] = s;
        g_pg_scene_count++;
    }

    for (i = 0; i < g_hdr->link_count; i++) {
        LinkEntry* lk = &g_links[i];
        SdlSurface* s;
        if (lk->page_id != page_id) continue;
        if (g_pg_link_count >= MAX_PAGE_LINKS) { unload_page_cache(); return 0u; }
        s = load_res_png(str_at(lk->file_str_off));
        if (!s) { unload_page_cache(); return 0u; }
        g_pg_link_idx[g_pg_link_count] = (uint16_t)i;
        g_pg_link_surf[g_pg_link_count] = s;
        g_pg_link_count++;
    }

    for (i = 0; i < g_hdr->plate_count; i++) {
        NameplateEntry* pl = &g_plates[i];
        SdlSurface* s;
        if (pl->page_id != page_id) continue;
        if (g_pg_plate_count >= MAX_PAGE_PLATES) { unload_page_cache(); return 0u; }
        s = load_res_png(str_at(pl->file_str_off));
        if (!s) { unload_page_cache(); return 0u; }
        g_pg_plate_idx[g_pg_plate_count] = (uint16_t)i;
        g_pg_plate_surf[g_pg_plate_count] = s;
        g_pg_plate_count++;
    }

    g_loaded_page_id = (int32_t)page_id;
    g_page_gen_seq++;
    return 1u;
}

static void ensure_scene_captions(uint32_t sidx) {
    SceneEntry* sc;
    if (g_loaded_caption_scene == (int32_t)sidx) return;
    unload_caption_surfaces();
    if (!g_hdr || sidx >= g_hdr->scene_count) return;
    sc = &g_scenes[sidx];
    if (sc->state_str_off != 0xffffffffu) g_sc_state_surf = load_res_png(str_at(sc->state_str_off));
    if (sc->cap_str_off != 0xffffffffu)   g_sc_cap_surf = load_res_png(str_at(sc->cap_str_off));
    g_loaded_caption_scene = (int32_t)sidx;
    g_page_gen_seq++;
}

/* ---- Scene Selection & Sub-Pixel HD Coordinate Transform ---- */
static uint32_t v2_select(void) {
    uint32_t p_idx, acnt, sid, mw, mh, wx, wy, i, scale;
    const uint8_t* actor;

    if (!ensure_manifest()) return 0u;
    p_idx = *(const uint32_t*)G_PLAYER_IDX;
    acnt  = *(const uint32_t*)G_ACTOR_COUNT;
    if (acnt == 0u || acnt > 0x800u || p_idx >= acnt) return 0u;

    actor = (const uint8_t*)(G_ACTOR_TABLE + p_idx * 0x48u);
    wx = (uint32_t)(*(const uint16_t*)(actor + 4u));
    wy = (uint32_t)(*(const uint16_t*)(actor + 6u));
    sid = *(const uint32_t*)G_SCENE_ID;
    mw  = *(const uint32_t*)G_MAP_W;
    mh  = *(const uint32_t*)G_MAP_H;
    scale = (uint32_t)g_hdr->art_scale;

    for (i = 0; i < g_hdr->scene_count; i++) {
        SceneEntry* sc = &g_scenes[i];
        int32_t px, py, px_hd, py_hd;
        if ((uint32_t)sc->scene_id != sid) continue;
        if (sc->flag_addr != 0u) {
            uint8_t v = (*(const uint8_t*)sc->flag_addr) & sc->flag_mask;
            if (v != sc->flag_expect) continue;
        }
        if (mw != (uint32_t)sc->native_w || mh != (uint32_t)sc->native_h) return 0u;
        if (wx >= (uint32_t)sc->native_w * 16u || wy >= (uint32_t)sc->native_h * 16u) return 0u;

        if (sc->flags & SCENE_FLAG_USE_LUT) {
            uint32_t tx = wx >> 4u;
            uint32_t ty = wy >> 4u;
            uint32_t byte_off = sc->lut_off + (ty * (uint32_t)sc->native_w + tx) * 4u;
            uint32_t packed;
            if (byte_off + 4u > g_hdr->lut_bytes) return 0u;
            packed = *(const uint32_t*)(g_lut_pool + byte_off);
            px = (int32_t)(packed & 0xffffu);
            py = (int32_t)(packed >> 16u);
            px_hd = px * (int32_t)scale;
            py_hd = py * (int32_t)scale;
        } else {
            uint32_t ny = sc->num_y ? (uint32_t)sc->num_y : (uint32_t)sc->numerator;
            px = (int32_t)((wx * (uint32_t)sc->numerator) / 1000u) + sc->tx;
            py = (int32_t)((wy * ny) / 1000u) + sc->ty;
            px_hd = (int32_t)((wx * (uint32_t)sc->numerator * scale) / 1000u) + sc->tx * (int32_t)scale;
            py_hd = (int32_t)((wy * ny * scale) / 1000u) + sc->ty * (int32_t)scale;
        }

        g_cur_scene_idx = (int32_t)i;
        g_cur_page_id = (int32_t)sc->page_id;
        g_cur_px = px;
        g_cur_py = py;
        g_cur_px_hd = px_hd;
        g_cur_py_hd = py_hd;
        g_cur_point = (((uint32_t)(py & 0xffff)) << 16u) | ((uint32_t)(px & 0xffff));
        if (sc->family_id != 0u && sc->family_id <= MAX_FAMILIES) {
            g_family_active[sc->family_id] = (uint16_t)i;
        }
        return 1u;
    }
    return 0u;
}

static uint32_t __cdecl v2_context(void) {
    SceneEntry* sc;
    if (!v2_select()) return 0u;
    sc = &g_scenes[g_cur_scene_idx];
    if (*(const uint32_t*)0x00531b80u != 0u) return 0u;
    if (*(const uint32_t*)0x0056ffc4u != 0u) return 0u;
    if (*(const uint32_t*)0x0056ffc0u != 0u) return 0u;
    if ((sc->flags & SCENE_FLAG_SAMPLE_EVENTS) && (*(const uint32_t*)0x00531b7cu != 0u)) return 0u;
    if ((*(const uint32_t*)0x0053b628u & 0x61u) != 0u) return 0u;
    if (*(const uint8_t*)0x0053a605u != 0u) return 0u;
    if (*(const uint8_t*)0x005813d5u != 0u) return 0u;
    if (*(const uint8_t*)0x005813d4u == 0u) return 0u;
    if (*(const int16_t*)0x005628e8u != -1) return 0u;
    return 1u;
}

/* ---- 1x Fog Mask Allocation & Painting ---- */
static uint8_t* ensure_scene_mask(uint32_t sidx) {
    uint32_t sz;
    uint8_t* m;
    if (sidx >= g_hdr->scene_count) return 0;
    if (g_scene_mask[sidx]) return g_scene_mask[sidx];
    sz = (uint32_t)g_scenes[sidx].fog_w * (uint32_t)g_scenes[sidx].fog_h;
    if (sz == 0u) return 0;
    m = (uint8_t*)sdl_malloc(sz);
    if (!m) return 0;
    zero_bytes(m, sz);
    g_scene_mask[sidx] = m;
    g_scene_fog_gen[sidx]++;
    return m;
}

static void v2_paint(uint32_t sidx, int32_t px, int32_t py) {
    SceneEntry* sc = &g_scenes[sidx];
    uint8_t* mask = ensure_scene_mask(sidx);
    int32_t rad, diam, bx, by, bw, bh, dy, dx;
    const uint8_t* brush;
    uint32_t changed = 0u;

    if (!mask) return;
    if (sc->flags & SCENE_FLAG_BRUSH_SMALL) { rad = 30; diam = 61; brush = g_brush30; }
    else { rad = 60; diam = 121; brush = g_brush60; }
    bx = (int32_t)sc->fog_x; by = (int32_t)sc->fog_y;
    bw = (int32_t)sc->fog_w; bh = (int32_t)sc->fog_h;

    for (dy = 0; dy < diam; dy++) {
        int32_t gy = py - rad + dy;
        int32_t ly = gy - by;
        uint8_t* mrow;
        const uint8_t* brow;
        int32_t x0, x1;
        if (ly < 0 || ly >= bh) continue;
        mrow = mask + ly * bw;
        brow = brush + dy * diam;
        x0 = px - rad - bx;
        x1 = x0 + diam;
        if (x0 < 0) x0 = 0;
        if (x1 > bw) x1 = bw;
        for (dx = x0; dx < x1; dx++) {
            uint8_t bv = brow[dx - (px - rad - bx)];
            if (bv > mrow[dx]) { mrow[dx] = bv; changed = 1u; }
        }
    }
    if (changed) g_scene_fog_gen[sidx]++;
}

static void v2_visit(void) {
    uint32_t sidx = (uint32_t)g_cur_scene_idx;
    set_visited(sidx);
    if (g_cur_point != g_last_point || (int32_t)sidx != g_last_scene_idx) {
        g_last_point = g_cur_point;
        g_last_scene_idx = (int32_t)sidx;
        v2_paint(sidx, g_cur_px, g_cur_py);
    }
}

static void v2_sample_during_events(void) {
    if (*(const uint32_t*)0x00531b80u != 0u) return;
    if (*(const uint32_t*)0x00531b7cu != 0u) return;
    if (*(const uint8_t*)0x0053a605u != 0u) return;
    if (*(const int16_t*)0x005628e8u != -1) return;
    {
        uint32_t ov = *(const uint32_t*)G_UI_OVERLAY_FLAG;
        if (ov != 0u && ov != 0x40000000u) return;
    }
    v2_visit();
}

static uint32_t actor_enabled(uint16_t actor_id) {
    uint32_t cnt = *(const uint32_t*)G_ACTOR_COUNT;
    uint32_t i;
    const uint8_t* p = (const uint8_t*)G_ACTOR_TABLE;
    if (cnt == 0u || cnt > 0x800u) return 0u;
    for (i = 0; i < cnt; i++, p += 0x48u) {
        if (*(const uint16_t*)(p + 0x20u) == actor_id) {
            return (*(const uint16_t*)(p + 0x1au) == actor_id) ? 1u : 0u;
        }
    }
    return 0u;
}

static uint8_t sample_mask_at(uint32_t sidx, int32_t gx, int32_t gy) {
    SceneEntry* sc = &g_scenes[sidx];
    const uint8_t* m = g_scene_mask[sidx];
    int32_t lx, ly;
    if (!m) return 0u;
    lx = gx - (int32_t)sc->fog_x;
    ly = gy - (int32_t)sc->fog_y;
    if (lx < 0 || ly < 0 || lx >= (int32_t)sc->fog_w || ly >= (int32_t)sc->fog_h) return 0u;
    return m[ly * (int32_t)sc->fog_w + lx];
}

/* ---- Software Fallback (2x HD -> 640x480 RGBA32 -> native 0x4aa190 blit) ---- */
static void sw_blend_cmd_to_640(SdlSurface* dst640, const V2DrawCmd* cmd, uint32_t scale) {
    SdlSurface* src = (SdlSurface*)cmd->sdl_surf;
    SdlPixelFormat* fmt;
    uint32_t ro, go, bo, ao;
    int32_t dx0, dy0, dw, dh, y, x;
    if (!src || !src->format || src->format->BytesPerPixel != 4u) return;
    fmt = src->format;
    ro = fmt->Rshift >> 3u; go = fmt->Gshift >> 3u;
    bo = fmt->Bshift >> 3u; ao = fmt->Ashift >> 3u;
    if (sdl_lock_surface(src) != 0) return;

    dx0 = (int32_t)cmd->dst_x / (int32_t)scale;
    dy0 = (int32_t)cmd->dst_y / (int32_t)scale;
    dw  = ((int32_t)cmd->dst_w + (int32_t)scale - 1) / (int32_t)scale;
    dh  = ((int32_t)cmd->dst_h + (int32_t)scale - 1) / (int32_t)scale;

    for (y = 0; y < dh; y++) {
        int32_t gy = dy0 + y;
        int32_t sy = y * (int32_t)scale;
        const uint8_t* srow;
        uint8_t* drow;
        const uint8_t* frow = 0;
        if (gy < 0 || gy >= 480 || sy >= src->h) continue;
        srow = src->pixels + sy * src->pitch;
        drow = dst640->pixels + gy * dst640->pitch;
        if (cmd->fog_mask) {
            int32_t fy = (y * (int32_t)cmd->fog_h) / (dh > 0 ? dh : 1);
            if (fy >= (int32_t)cmd->fog_h) fy = (int32_t)cmd->fog_h - 1;
            frow = cmd->fog_mask + fy * (int32_t)cmd->fog_w;
        }
        for (x = 0; x < dw; x++) {
            int32_t gx = dx0 + x;
            int32_t sx = x * (int32_t)scale;
            const uint8_t* sp;
            uint8_t* dp;
            uint32_t sr, sg, sb, sa;
            if (gx < 0 || gx >= 640 || sx >= src->w) continue;
            sp = srow + sx * 4;
            sr = sp[ro]; sg = sp[go]; sb = sp[bo]; sa = sp[ao];
            if (frow) {
                int32_t fx = (x * (int32_t)cmd->fog_w) / (dw > 0 ? dw : 1);
                if (fx >= (int32_t)cmd->fog_w) fx = (int32_t)cmd->fog_w - 1;
                sa = (sa * (uint32_t)frow[fx] + 128u) >> 8u;
            }
            if (sa == 0u) continue;
            dp = drow + gx * 4;
            if (sa == 255u) {
                dp[0] = (uint8_t)sr; dp[1] = (uint8_t)sg; dp[2] = (uint8_t)sb; dp[3] = 255u;
            } else {
                uint32_t ia = 255u - sa;
                dp[0] = (uint8_t)((sr * sa + (uint32_t)dp[0] * ia + 127u) / 255u);
                dp[1] = (uint8_t)((sg * sa + (uint32_t)dp[1] * ia + 127u) / 255u);
                dp[2] = (uint8_t)((sb * sa + (uint32_t)dp[2] * ia + 127u) / 255u);
                dp[3] = 255u;
            }
        }
    }
    sdl_unlock_surface(src);
}

static void v2_sw_render_to_640(void) {
    uint32_t i;
    if (!g_sw_fallback_surf) {
        g_sw_fallback_surf = (*(FnSdlCreateSurf*)IAT_SDL_CREATE_SURF)(
            0u, 640, 480, 32, 0x000000ffu, 0x0000ff00u, 0x00ff0000u, 0xff000000u);
        if (!g_sw_fallback_surf) return;
    }
    if (sdl_lock_surface(g_sw_fallback_surf) != 0) return;
    for (i = 0; i < V2MapBridge.cmd_count; i++) {
        sw_blend_cmd_to_640(g_sw_fallback_surf, &V2MapBridge.cmds[i], (uint32_t)g_hdr->art_scale);
    }
    sdl_unlock_surface(g_sw_fallback_surf);
    call_blit_surface(0, 0, g_sw_fallback_surf);
}

/* ---- Build Draw Command List for GPU (or SW Fallback) ---- */
static void push_cmd(SdlSurface* surf, int16_t x, int16_t y, uint8_t* fog, uint32_t fgen,
                     uint16_t fw, uint16_t fh, uint16_t slot, uint16_t flags) {
    V2DrawCmd* c;
    if (!surf || V2MapBridge.cmd_count >= V2_MAX_DRAW_CMDS) return;
    c = &V2MapBridge.cmds[V2MapBridge.cmd_count++];
    c->sdl_surf = surf;
    c->fog_mask = fog;
    c->fog_gen = fgen;
    c->dst_x = x;
    c->dst_y = y;
    c->dst_w = (uint16_t)surf->w;
    c->dst_h = (uint16_t)surf->h;
    c->fog_w = fw;
    c->fog_h = fh;
    c->cache_slot = slot;
    c->flags = flags;
}

static void v2_draw(void) {
    uint16_t page_id = (uint16_t)g_cur_page_id;
    uint32_t cur_idx = (uint32_t)g_cur_scene_idx;
    PageEntry* pe;
    SceneEntry* cur_sc;
    uint32_t i;
    SdlSurface* player_surf;

    if (!ensure_shared_surfaces() || !ensure_page_loaded(page_id)) {
        V2MapBridge.frame_active = 0u;
        ((FnVoid)ADDR_MAP_CLOSE)();
        return;
    }
    (*(FnVoid*)IAT_STEAM_CALLBACKS)();

    pe = &g_pages[page_id];
    cur_sc = &g_scenes[cur_idx];
    ensure_scene_captions(cur_idx);

    V2MapBridge.magic = V2_BRIDGE_MAGIC;
    V2MapBridge.page_gen = g_page_gen_seq;
    V2MapBridge.canvas_w = g_hdr->canvas_w;
    V2MapBridge.canvas_h = g_hdr->canvas_h;
    V2MapBridge.cmd_count = 0u;

    /* Slot layout (0..127):
       0: paper (SHARED), 1: player_lr (SHARED), 2: player_dm (SHARED)
       3: pg_title, 4: pg_leg, 5: pg_cap, 6: sc_state, 7: sc_cap
       8..71: page terrains (up to 64), 72..111: page links/statues (up to 40), 112..127: page plates (up to 16) */
    push_cmd(g_surf_paper, 0, 0, 0, 0u, 0u, 0u, 0u, V2_CMD_FLAG_SHARED);
    push_cmd(g_pg_title, pe->title_x, pe->title_y, 0, 0u, 0u, 0u, 3u, 0u);
    push_cmd(g_pg_leg,   pe->leg_x,   pe->leg_y,   0, 0u, 0u, 0u, 4u, 0u);
    push_cmd(g_pg_cap,   pe->cap_x,   pe->cap_y,   0, 0u, 0u, 0u, 5u, 0u);
    push_cmd(g_sc_state_surf, cur_sc->state_x, cur_sc->state_y, 0, 0u, 0u, 0u, 6u, 0u);
    push_cmd(g_sc_cap_surf,   cur_sc->cap_x,   cur_sc->cap_y,   0, 0u, 0u, 0u, 7u, 0u);

    /* Layer 2: Visited Terrains */
    for (i = 0; i < g_pg_scene_count; i++) {
        uint32_t sidx = g_pg_scene_idx[i];
        SceneEntry* sc = &g_scenes[sidx];
        if ((sc->flags & SCENE_FLAG_EXCLUSIVE) && sidx != cur_idx) continue;
        if (!is_visited(sidx)) continue;
        if (sc->family_id != 0u && g_family_active[sc->family_id] != (uint16_t)sidx) continue;
        if (!g_scene_mask[sidx]) continue;
        push_cmd(g_pg_scene_surf[i], sc->hd_x, sc->hd_y, g_scene_mask[sidx], g_scene_fog_gen[sidx],
                 sc->fog_w, sc->fog_h, (uint16_t)(8u + (i % 64u)), 0u);
    }

    /* Layer 3: Unlocked Links & Conditional Statue Overlays */
    for (i = 0; i < g_pg_link_count; i++) {
        LinkEntry* lk = &g_links[g_pg_link_idx[i]];
        uint32_t sa = lk->scene_a, sb = lk->scene_b;
        SceneEntry* sca = &g_scenes[sa];
        SceneEntry* scb = &g_scenes[sb];

        if ((lk->flags & LINK_FLAG_EXCLUSIVE_MATCH) && cur_idx != sa) continue;
        if (!is_visited(sa) || !is_visited(sb)) continue;
        if (sca->family_id != 0u && g_family_active[sca->family_id] != (uint16_t)sa) continue;
        if (scb->family_id != 0u && g_family_active[scb->family_id] != (uint16_t)sb) continue;

        if (!(lk->flags & LINK_FLAG_VISITED_ONLY)) {
            if (sample_mask_at(sa, lk->ax, lk->ay) < 0x80u) continue;
            if (sample_mask_at(sb, lk->bx, lk->by) < 0x80u) continue;
        }
        if (lk->active_actors[0] != 0u) {
            uint32_t k, any = 0u;
            for (k = 0; k < 4u && lk->active_actors[k] != 0u; k++) {
                if (actor_enabled(lk->active_actors[k])) { any = 1u; break; }
            }
            if (!any) continue;
        }
        if (lk->cond_actor != 0u) {
            uint32_t val = 0u;
            if (!((FnReadVar)ADDR_READ_NATIVE_VAR)((uint32_t)lk->cond_actor, (uint32_t)lk->cond_param, &val, 1u)) continue;
            if (lk->cond_value_is_true) { if ((int32_t)val < lk->cond_value) continue; }
            else { if ((int32_t)val >= lk->cond_value) continue; }
        }
        push_cmd(g_pg_link_surf[i], lk->draw_x, lk->draw_y, 0, 0u, 0u, 0u, (uint16_t)(72u + (i % 40u)), 0u);
    }

    /* Layer 4: Entered-Scene Unlocked Nameplates */
    for (i = 0; i < g_pg_plate_count; i++) {
        NameplateEntry* pl = &g_plates[g_pg_plate_idx[i]];
        uint32_t k, show = 0u;
        for (k = 0; k < pl->unlock_count && k < 4u; k++) {
            if (is_visited(pl->unlock_scenes[k])) { show = 1u; break; }
        }
        if (show) {
            push_cmd(g_pg_plate_surf[i], pl->draw_x, pl->draw_y, 0, 0u, 0u, 0u, (uint16_t)(112u + (i % 16u)), 0u);
        }
    }

    /* Layer 5: Shared HD Player Marker (feet-anchored at sub-pixel HD coordinates) */
    {
        uint16_t p_slot;
        int16_t p_ax, p_ay;
        if ((pe->flags & PAGE_FLAG_DREAM_PLAYER) && g_surf_player_dm) {
            player_surf = g_surf_player_dm;
            p_slot = 2u;
        } else {
            player_surf = g_surf_player_lr;
            p_slot = 1u;
        }
        p_ax = (int16_t)(player_surf->w / 2);
        p_ay = (int16_t)(player_surf->h > 4 ? (player_surf->h - 4) : (player_surf->h / 2));
        push_cmd(player_surf, (int16_t)(g_cur_px_hd - p_ax), (int16_t)(g_cur_py_hd - p_ay), 0, 0u, 0u, 0u, p_slot, V2_CMD_FLAG_SHARED);
    }

    if (V2MapBridge.gpu_hd_ready != 0u) {
        V2MapBridge.frame_active = 1u;
    } else {
        V2MapBridge.frame_active = 0u;
        v2_sw_render_to_640();
    }
}

/* ---- Frame Entry ---- */
static uint32_t __cdecl v2_frame(void) {
    V2MapBridge.frame_active = 0u;
    if (!v2_select()) {
        if (*(const uint32_t*)ADDR_MAP_OPEN != 0u) ((FnVoid)ADDR_MAP_CLOSE)();
        return 0u;
    }
    if (g_scenes[g_cur_scene_idx].flags & SCENE_FLAG_SAMPLE_EVENTS) {
        v2_sample_during_events();
    }
    if (!v2_context()) {
        ((FnVoid)ADDR_MAP_CLOSE)();
        return 0u;
    }
    v2_visit();
    if (*(const uint32_t*)ADDR_MAP_OPEN == 0u) return 0u;
    if (*(const uint32_t*)G_UI_OVERLAY_FLAG != 0x40000000u) {
        ((FnVoid)ADDR_MAP_CLOSE)();
        return 0u;
    }
    v2_draw();
    return 1u;
}

/* ---- Clear & RLE Codec ---- */
static void v2_clear(void) {
    uint32_t i;
    V2MapBridge.frame_active = 0u;
    zero_bytes(g_visited, sizeof(g_visited));
    for (i = 0; i < MAX_SCENES; i++) {
        if (g_scene_mask[i]) { sdl_free(g_scene_mask[i]); g_scene_mask[i] = 0; }
        g_scene_fog_gen[i]++;
    }
    g_last_point = 0xffffffffu;
    g_last_scene_idx = -1;
    g_save_matched = 0u;
    reset_family_defaults();
}

static uint32_t rle_encode(const uint8_t* src, uint32_t len, uint8_t* dst, uint32_t cap) {
    uint32_t i = 0, o = 0;
    while (i < len) {
        uint32_t run = 1u;
        while (i + run < len && run < 129u && src[i + run] == src[i]) run++;
        if (run >= 3u) {
            if (o + 2u > cap) return 0xffffffffu;
            dst[o++] = (uint8_t)(128u + (run - 2u));
            dst[o++] = src[i];
            i += run;
        } else {
            uint32_t start = i, lit = 0u;
            while (i < len && lit < 128u) {
                if (i + 2u < len && src[i] == src[i + 1u] && src[i] == src[i + 2u]) break;
                i++; lit++;
            }
            if (o + 1u + lit > cap) return 0xffffffffu;
            dst[o++] = (uint8_t)(lit - 1u);
            copy_bytes(dst + o, src + start, lit);
            o += lit;
        }
    }
    return o;
}

static uint32_t rle_decode(const uint8_t* src, uint32_t slen, uint8_t* dst, uint32_t dlen) {
    uint32_t i = 0, o = 0;
    while (i < slen && o < dlen) {
        uint8_t c = src[i++];
        if (c < 128u) {
            uint32_t n = (uint32_t)c + 1u;
            if (i + n > slen || o + n > dlen) return 0u;
            copy_bytes(dst + o, src + i, n);
            i += n; o += n;
        } else {
            uint32_t n = (uint32_t)(c - 128u) + 2u;
            uint8_t v;
            uint32_t k;
            if (i >= slen || o + n > dlen) return 0u;
            v = src[i++];
            for (k = 0; k < n; k++) ((volatile uint8_t*)dst)[o++] = v;
        }
    }
    return (i == slen && o == dlen) ? 1u : 0u;
}

/* ---- Legacy V1 Sidecar Auto-Import ---- */
static void import_slice_from_640(uint32_t sidx, const uint8_t* full640) {
    SceneEntry* sc = &g_scenes[sidx];
    uint8_t* dst = ensure_scene_mask(sidx);
    int32_t y, w = (int32_t)sc->fog_w, h = (int32_t)sc->fog_h;
    int32_t bx = (int32_t)sc->fog_x, by = (int32_t)sc->fog_y;
    if (!dst) return;
    for (y = 0; y < h; y++) copy_bytes(dst + y * w, full640 + (by + y) * 640 + bx, (uint32_t)w);
    g_scene_fog_gen[sidx]++;
}

static int32_t find_scene_for_import(uint16_t scene_id, uint8_t expect_flag) {
    uint32_t i;
    for (i = 0; i < g_hdr->scene_count; i++) {
        SceneEntry* sc = &g_scenes[i];
        if (sc->scene_id != scene_id) continue;
        if (sc->flag_mask != 0u && sc->flag_expect != expect_flag) continue;
        return (int32_t)i;
    }
    return -1;
}

static void try_import_v1_dream(uint32_t slot, uint32_t h1, uint32_t h2, uint32_t tot) {
    static const uint16_t kDreamScenes[4] = { 502u, 498u, 499u, 518u };
    const char* full; void* fh; uint32_t fsz = 28u + 640u * 480u, nread = 0, calc, bits, i;
    uint8_t* buf; uint8_t ok;
    ((FnSprintf)ADDR_SPRINTF)(g_name_buf, "np_explore2_%d.dat", slot);
    full = call_save_path(g_name_buf); if (!full) return;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u); if (!fh) return;
    buf = (uint8_t*)sdl_malloc(fsz + 4u); if (!buf) { ((FnFileClose)ADDR_FILE_CLOSE)(fh); return; }
    ok = ((FnFileRW)ADDR_FILE_READ)(fh, buf, fsz + 1u, &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (ok && nread == fsz && *(uint32_t*)(buf) == 0x32464d4eu &&
        *(uint32_t*)(buf + 4u) == slot && *(uint32_t*)(buf + 8u) == h1 &&
        *(uint32_t*)(buf + 12u) == h2 && *(uint32_t*)(buf + 16u) == tot) {
        calc = fnv1a_bytes(buf, 24u, 0x811c9dc5u);
        calc = fnv1a_bytes(buf + 28u, 640u * 480u, calc);
        if (calc == *(uint32_t*)(buf + 24u)) {
            bits = *(uint32_t*)(buf + 20u);
            for (i = 0; i < 4u; i++) {
                if (bits & (1u << i)) {
                    int32_t sidx = find_scene_for_import(kDreamScenes[i], 0u);
                    if (sidx >= 0) { set_visited((uint32_t)sidx); import_slice_from_640((uint32_t)sidx, buf + 28u); }
                }
            }
            g_save_matched = 1u;
        }
    }
    sdl_free(buf);
}

static void try_import_v1_multi(const char* fmt, uint32_t magic, const uint16_t* scene_ids,
                                uint32_t count, uint8_t expect_flag, uint32_t is_luocha,
                                uint32_t slot, uint32_t h1, uint32_t h2, uint32_t tot) {
    const char* full; void* fh; uint32_t total_mask = count * 640u * 480u, fsz = 28u + total_mask, nread = 0, calc, meta, i;
    uint8_t* buf; uint8_t ok;
    ((FnSprintf)ADDR_SPRINTF)(g_name_buf, fmt, slot);
    full = call_save_path(g_name_buf); if (!full) return;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u); if (!fh) return;
    buf = (uint8_t*)sdl_malloc(fsz + 4u); if (!buf) { ((FnFileClose)ADDR_FILE_CLOSE)(fh); return; }
    ok = ((FnFileRW)ADDR_FILE_READ)(fh, buf, fsz + 1u, &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (ok && nread == fsz && *(uint32_t*)(buf) == magic &&
        *(uint32_t*)(buf + 4u) == slot && *(uint32_t*)(buf + 8u) == h1 &&
        *(uint32_t*)(buf + 12u) == h2 && *(uint32_t*)(buf + 16u) == tot) {
        calc = fnv1a_dwords((const uint32_t*)buf, 6u, 0x811c9dc5u);
        calc = fnv1a_dwords((const uint32_t*)(buf + 28u), total_mask / 4u, calc);
        if (calc == *(uint32_t*)(buf + 24u)) {
            meta = *(uint32_t*)(buf + 20u);
            for (i = 0; i < count; i++) {
                if (meta & (1u << i)) {
                    int32_t sidx = find_scene_for_import(scene_ids[i], expect_flag);
                    if (sidx >= 0) { set_visited((uint32_t)sidx); import_slice_from_640((uint32_t)sidx, buf + 28u + i * 640u * 480u); }
                }
            }
            if (is_luocha) {
                static const uint16_t kFront[3] = { 503u, 506u, 508u };
                static const uint16_t kBack[3]  = { 511u, 514u, 516u };
                uint32_t fl = (meta >> 17u) & 3u, bl = (meta >> 19u) & 3u;
                if (fl < 3u) { int32_t idx = find_scene_for_import(kFront[fl], 0x40u); if (idx >= 0) g_family_active[1] = (uint16_t)idx; }
                if (bl < 3u) { int32_t idx = find_scene_for_import(kBack[bl],  0x40u); if (idx >= 0) g_family_active[2] = (uint16_t)idx; }
            }
            g_save_matched = 1u;
        }
    }
    sdl_free(buf);
}

static void try_import_legacy_v1_saves(uint32_t slot, uint32_t h1, uint32_t h2, uint32_t tot) {
    static const uint16_t kLuocha[17] = { 502u, 503u, 506u, 508u, 504u, 505u, 509u, 507u, 510u, 511u, 514u, 516u, 512u, 513u, 515u, 517u, 518u };
    static const uint16_t kLotus[2]   = { 27u, 827u };
    static const uint16_t kShilipo[3] = { 17u, 18u, 817u };
    try_import_v1_dream(slot, h1, h2, tot);
    try_import_v1_multi("np_luocha3_%d.dat", 0x34524c4eu, kLuocha, 17u, 0x40u, 1u, slot, h1, h2, tot);
    try_import_v1_multi("np_lotus1_%d.dat",  0x31504c4eu, kLotus,   2u, 0x00u, 0u, slot, h1, h2, tot);
    try_import_v1_multi("np_shilipo_%d.dat", 0x3150534eu, kShilipo, 3u, 0x00u, 0u, slot, h1, h2, tot);
}

/* ---- V2 Compact RLE Save & Load ---- */
static void __cdecl v2_write_save(void) {
    uint32_t slot, h1, h2, tot, sc_cnt = 0, fc, i, max_payload, pos, rle_cap, nwritten = 0;
    uint8_t* outbuf; uint8_t* rle_tmp; SaveV2Header* sh; const char* full; void* fh; uint8_t ok;

    g_io_error = 1u;
    if (!ensure_manifest() || *(const uint32_t*)ADDR_WALK_SIG_OK != 1u) return;
    slot = *(const uint32_t*)ADDR_WALK_SLOT; h1 = *(const uint32_t*)ADDR_WALK_HASH1;
    h2   = *(const uint32_t*)ADDR_WALK_HASH2; tot = *(const uint32_t*)ADDR_WALK_TOTAL;
    fc   = g_hdr->family_count;

    max_payload = sizeof(g_visited) + fc * 2u;
    for (i = 0; i < g_hdr->scene_count; i++) {
        if (is_visited(i) && g_scene_mask[i]) {
            uint32_t raw = (uint32_t)g_scenes[i].fog_w * (uint32_t)g_scenes[i].fog_h;
            sc_cnt++; max_payload += 12u + raw + (raw / 64u) + 16u;
        }
    }
    outbuf = (uint8_t*)sdl_malloc((uint32_t)sizeof(SaveV2Header) + max_payload);
    if (!outbuf) return;
    rle_cap = 640u * 480u + 8192u;
    rle_tmp = (uint8_t*)sdl_malloc(rle_cap);
    if (!rle_tmp) { sdl_free(outbuf); return; }

    pos = (uint32_t)sizeof(SaveV2Header);
    copy_bytes(outbuf + pos, g_visited, (uint32_t)sizeof(g_visited)); pos += (uint32_t)sizeof(g_visited);
    for (i = 1u; i <= fc; i++) { *(uint16_t*)(outbuf + pos) = g_family_active[i]; pos += 2u; }

    for (i = 0; i < g_hdr->scene_count; i++) {
        SceneEntry* sc = &g_scenes[i];
        uint32_t raw, enc;
        if (!is_visited(i) || !g_scene_mask[i]) continue;
        raw = (uint32_t)sc->fog_w * (uint32_t)sc->fog_h;
        enc = rle_encode(g_scene_mask[i], raw, rle_tmp, rle_cap);
        if (enc == 0xffffffffu) { sdl_free(rle_tmp); sdl_free(outbuf); return; }
        *(uint16_t*)(outbuf + pos + 0u) = sc->scene_id;
        outbuf[pos + 2u] = sc->flag_expect;
        outbuf[pos + 3u] = sc->flag_mask;
        *(uint16_t*)(outbuf + pos + 4u) = sc->fog_w;
        *(uint16_t*)(outbuf + pos + 6u) = sc->fog_h;
        *(uint32_t*)(outbuf + pos + 8u) = enc;
        pos += 12u; copy_bytes(outbuf + pos, rle_tmp, enc); pos += enc;
    }
    sdl_free(rle_tmp);

    sh = (SaveV2Header*)outbuf;
    sh->magic = NMV2_MAGIC; sh->version = NMV2_VERSION;
    sh->slot = slot; sh->hash1 = h1; sh->hash2 = h2; sh->total = tot;
    sh->scene_chunk_count = sc_cnt; sh->family_count = fc;
    sh->payload_bytes = pos - (uint32_t)sizeof(SaveV2Header);
    sh->checksum = fnv1a_bytes(outbuf, (uint32_t)sizeof(SaveV2Header) - 4u, 0x811c9dc5u);
    sh->checksum = fnv1a_bytes(outbuf + sizeof(SaveV2Header), sh->payload_bytes, sh->checksum);

    ((FnSprintf)ADDR_SPRINTF)(g_name_buf, "np_maps_v2_%d.dat", slot);
    full = call_save_path(g_name_buf);
    if (full) {
        fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x40000000u, 0u, 0u, 2u);
        if (fh) {
            ok = ((FnFileRW)ADDR_FILE_WRITE)(fh, outbuf, pos, &nwritten);
            if (((FnFileClose)ADDR_FILE_CLOSE)(fh) && ok && nwritten == pos) g_io_error = 0u;
        }
    }
    sdl_free(outbuf);
}

static void __cdecl v2_read_save(void) {
    uint32_t slot, h1, h2, tot, nread = 0, fsz, calc, pos, i;
    const char* full; void* fh; SaveV2Header sh; uint8_t ok; uint8_t* buf = 0;

    v2_clear();
    if (!ensure_manifest() || *(const uint32_t*)ADDR_WALK_SIG_OK != 1u) return;
    slot = *(const uint32_t*)ADDR_WALK_SLOT; h1 = *(const uint32_t*)ADDR_WALK_HASH1;
    h2   = *(const uint32_t*)ADDR_WALK_HASH2; tot = *(const uint32_t*)ADDR_WALK_TOTAL;

    ((FnSprintf)ADDR_SPRINTF)(g_name_buf, "np_maps_v2_%d.dat", slot);
    full = call_save_path(g_name_buf); if (!full) goto fallback_v1;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u); if (!fh) goto fallback_v1;
    ok = ((FnFileRW)ADDR_FILE_READ)(fh, &sh, (uint32_t)sizeof(SaveV2Header), &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (!ok || nread != (uint32_t)sizeof(SaveV2Header) ||
        sh.magic != NMV2_MAGIC || sh.version != NMV2_VERSION ||
        sh.slot != slot || sh.hash1 != h1 || sh.hash2 != h2 || sh.total != tot ||
        sh.family_count > MAX_FAMILIES || sh.payload_bytes > (16u * 1024u * 1024u)) {
        goto fallback_v1;
    }

    fsz = (uint32_t)sizeof(SaveV2Header) + sh.payload_bytes;
    buf = (uint8_t*)sdl_malloc(fsz + 4u); if (!buf) return;
    fh = ((FnFileOpen)ADDR_FILE_OPEN)(full, 0x80000000u, 0u, 0u, 3u);
    if (!fh) { sdl_free(buf); goto fallback_v1; }
    nread = 0; ok = ((FnFileRW)ADDR_FILE_READ)(fh, buf, fsz + 1u, &nread);
    ((FnFileClose)ADDR_FILE_CLOSE)(fh);
    if (!ok || nread != fsz) { sdl_free(buf); goto fallback_v1; }

    calc = fnv1a_bytes(buf, (uint32_t)sizeof(SaveV2Header) - 4u, 0x811c9dc5u);
    calc = fnv1a_bytes(buf + sizeof(SaveV2Header), sh.payload_bytes, calc);
    if (calc != sh.checksum) { sdl_free(buf); goto fallback_v1; }

    pos = (uint32_t)sizeof(SaveV2Header);
    if (pos + (uint32_t)sizeof(g_visited) + sh.family_count * 2u > fsz) { sdl_free(buf); v2_clear(); return; }
    copy_bytes(g_visited, buf + pos, (uint32_t)sizeof(g_visited)); pos += (uint32_t)sizeof(g_visited);
    for (i = 1u; i <= sh.family_count; i++) {
        uint16_t fa = *(uint16_t*)(buf + pos); pos += 2u;
        if (fa < g_hdr->scene_count) g_family_active[i] = fa;
    }

    for (i = 0; i < sh.scene_chunk_count; i++) {
        uint16_t sid, bw, bh; uint8_t fexp, fmsk; uint32_t enc, j;
        if (pos + 12u > fsz) { sdl_free(buf); v2_clear(); return; }
        sid = *(uint16_t*)(buf + pos + 0u); fexp = buf[pos + 2u]; fmsk = buf[pos + 3u];
        bw  = *(uint16_t*)(buf + pos + 4u); bh   = *(uint16_t*)(buf + pos + 6u);
        enc = *(uint32_t*)(buf + pos + 8u); pos += 12u;
        if (pos + enc > fsz) { sdl_free(buf); v2_clear(); return; }
        for (j = 0; j < g_hdr->scene_count; j++) {
            SceneEntry* sc = &g_scenes[j];
            if (sc->scene_id == sid && sc->flag_mask == fmsk && sc->flag_expect == fexp &&
                sc->fog_w == bw && sc->fog_h == bh) {
                uint8_t* dst = ensure_scene_mask(j);
                set_visited(j);
                if (dst) {
                    if (rle_decode(buf + pos, enc, dst, (uint32_t)bw * (uint32_t)bh)) g_scene_fog_gen[j]++;
                    else zero_bytes(dst, (uint32_t)bw * (uint32_t)bh);
                }
                break;
            }
        }
        pos += enc;
    }
    sdl_free(buf);
    g_save_matched = 1u;
    return;

fallback_v1:
    try_import_legacy_v1_saves(slot, h1, h2, tot);
}

static void __cdecl v2_reset(void) {
    v2_clear();
    ((FnVoid)ADDR_MAP_CLOSE)();
}

static const uint32_t g_jmp_native_frame = ADDR_NATIVE_FRAME;
static const uint32_t g_jmp_reset_cont   = ADDR_RESET_CONT;

DLLEXPORT __declspec(naked) void HookContext(void) {
    __asm {
        push ebx
        push ecx
        push edx
        push esi
        push edi
        call v2_context
        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        ret
    }
}

DLLEXPORT __declspec(naked) void HookFrame(void) {
    __asm {
        pushfd
        pushad
        call v2_frame
        test eax, eax
        jnz skip_native
        popad
        popfd
        jmp dword ptr [g_jmp_native_frame]
    skip_native:
        popad
        popfd
        ret
    }
}

DLLEXPORT __declspec(naked) void HookWrite(void) {
    __asm {
        pushfd
        pushad
        call v2_write_save
        popad
        popfd
        ret
    }
}

DLLEXPORT uint32_t __cdecl HookLoad(uint32_t slot, uint32_t arg2, uint32_t mode) {
    uint32_t ret = ((FnNativeLoad)ADDR_NATIVE_LOAD)(slot, arg2, mode);
    if (mode == 1u) {
        *(uint32_t*)ADDR_WALK_SLOT = slot;
        call_walk_fingerprint();
        v2_read_save();
    }
    return ret;
}

DLLEXPORT __declspec(naked) void HookReset(void) {
    __asm {
        pushfd
        pushad
        call v2_reset
        popad
        popfd
        push ebp
        mov ebp, esp
        sub esp, 0x20
        jmp dword ptr [g_jmp_reset_cont]
    }
}
