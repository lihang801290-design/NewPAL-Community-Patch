/* Shared runtime descriptor bridge between map_runtime_v2.c and gpu_compositor_v1.c */
#pragma once

#define V2_BRIDGE_MAGIC    0x3242504du  /* 'MPB2' */
#define V2_MAX_DRAW_CMDS   128u

#define V2_CMD_FLAG_SHARED 1u  /* permanent shared surface (paper/player); keep cached across page switches */

typedef struct {
    void*    sdl_surf;    /* SdlSurface* (32-bit RGBA in HD canvas coordinates) */
    uint8_t* fog_mask;    /* NULL = opaque/direct alpha; non-NULL = 1x tight-bbox fog mask (fog_w * fog_h) */
    uint32_t fog_gen;     /* monotonic counter incremented whenever fog_mask changes */
    int16_t  dst_x;       /* position on canvas_w x canvas_h */
    int16_t  dst_y;
    uint16_t dst_w;       /* exact pixel width of sdl_surf */
    uint16_t dst_h;       /* exact pixel height of sdl_surf */
    uint16_t fog_w;       /* 1x fog mask width (0 if fog_mask == NULL) */
    uint16_t fog_h;       /* 1x fog mask height */
    uint16_t cache_slot;  /* stable GPU slot index (0..V2_MAX_DRAW_CMDS-1) */
    uint16_t flags;       /* V2_CMD_FLAG_* */
} V2DrawCmd;

typedef struct {
    uint32_t  magic;         /* V2_BRIDGE_MAGIC */
    uint32_t  gpu_hd_ready;  /* set by gpu_compositor_v1: 1 when D3D9 HD active & output > 640x480 */
    uint32_t  frame_active;  /* set to 1 by map_runtime_v2::v2_draw when HD map should render this frame */
    uint32_t  page_gen;      /* incremented on page switch / caption switch */
    uint16_t  canvas_w;      /* 1280 for 2x HD */
    uint16_t  canvas_h;      /* 960  for 2x HD */
    uint32_t  cmd_count;     /* active layers in cmds[0..cmd_count-1] */
    V2DrawCmd cmds[V2_MAX_DRAW_CMDS];
} V2MapGpuBridge;
