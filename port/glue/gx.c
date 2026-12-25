/* gx.c - graphics: the GameCube's GX interface on the PSP's GE.
 *
 * One compilation unit in parts: this file holds the includes and the basic state, gx/ the parts by topic, included
 * below in the order they need each other. The parts share static variables (most are in gx/renderer_state.inl). They
 * are not separate .c files so that the compiler can inline the code that runs for every model part. File list, naming
 * and the course of a frame: port/glue/README.md. Nothing is converted here: textures and geometry come ready from
 * port/tools/conv.py. */
#include <zlib.h> /* crc32, adler32: shot_png */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspge.h>
#include <pspdmac.h>
#include <pspsysmem.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include "glue.h"
#include "frame_stats.h"
#include "framebuffer.h"
#include "me.h"
static u32 gx_call_count; /* GX calls per frame (target 0) */
static int imm_pending;
/* a GXBegin batch waits for its vertices (GXEnd is inline: the next GX call draws it) */
static u32 fog_color_now(void);
static void imm_flush(void);
static void imm_report(void);
/* the GE holds the immediate path's state (identity VIEW/MODEL, its texture) */
static int imm_state_ok, imm_tex_ok;
static void imm_forget(void);
/* bumped by every GE depth / fog / blend writer but nr_model_state (its skip test) */
u32 ge_ext_gen;
/* gx/model_renderer.inl billboard queue: drawn before immediate draws and at the frame end */
static int nr_billboard_queue_count;
static void nr_billboard_flush(void);
/* a native draw follows immediate draws */
static inline void imm_leave(void)
{
    if (imm_state_ok) {
        imm_forget();
    }
}
/* rare paths out of line: hot loops stay small in the 16 KB I-cache */
#define NR_COLD __attribute__((cold, noinline))
/* gx_call_sites.txt (native audit): histogram of the game's GX call sites (return addresses), logged every 120 frames
 */
static int gx_call_trace_on;
static struct {
    u32 ra, n;
} gx_call_sites[512];
static __attribute__((noinline)) void gx_call_site_hit(u32 ra)
{
    u32 h = (ra >> 2) * 2654435761u >> 23;
    for (int k = 0; k < 512; k++, h = (h + 1) & 511) {
        if (gx_call_sites[h].ra == ra || !gx_call_sites[h].ra) {
            gx_call_sites[h].ra = ra;
            gx_call_sites[h].n++;
            return;
        }
    }
}
#define GX_ENTER()                                              \
    do {                                                        \
        if (imm_pending)                                        \
            imm_flush();                                        \
        gx_call_count++;                                        \
        if (__builtin_expect(gx_call_trace_on, 0))              \
            gx_call_site_hit((u32)__builtin_return_address(0)); \
    } while (0)
#include <stdio.h>
#include <math.h>
/* calls per frame (the 'prof calls' line): the kernel entries the glue makes */
static u32 dcache_writeback_count, ge_stall_update_count, timer_call_count;
static u32 state_cache_hits;
/* bytes given to the counted range writebacks (prof calls line) */
static u32 dcache_writeback_bytes;
/* glue.h: > 16 KB = WritebackAll */
#define sceKernelDcacheWritebackRange(p, n) (dcache_writeback_count++, dcache_writeback_bytes += (n), glue_wb(p, n))
#define sceGeListUpdateStallAddr(q, a) (ge_stall_update_count++, sceGeListUpdateStallAddr(q, a))
#define sceKernelGetSystemTimeLow() (timer_call_count++, sceKernelGetSystemTimeLow())

typedef struct {
    u8 r, g, b, a;
} GXColor;
typedef struct {
    s16 r, g, b, a;
} GXColorS10;

#define SCR_W RE4_FB_WIDTH
#define SCR_H RE4_FB_HEIGHT
static u32 skin_packet_bytes, skin_packet_hits, skin_packet_builds, skin_packet_fallbacks;
static u32 skin_packet_copies, skin_packet_us; /* us: making them, builds and copies; never reset */

/* ------------------------------------------------------------------ state */
#define GE_LIST_BYTES (512u * 1024u)
extern u32 *ge_command_lists[2]; /* os.c re4_bufs_init */ /* commands (vertices: vpool) */
static int current_list, frame_open, swap_pending, clear_pending = 1, gu_ready;
static int efb_copies; /* copy_make */
static int haze_off;   /* nohaze.txt */
/* id_sys.cpp IdShimmerTrans: the copy over the codec's portraits */
int glue_codec_copy;
/* the draw buffer (VRAM offset): sceGuSwapBuffers' return, gu_init's 0 first */
static void *gx_draw_fb;
void occl_pass(void *draw_fb); /* occl.c: occluder depth pass at the list head */
void occl_frame_end(void);
void occl_log(u32 frames);
static u32 clear_rgba = 0xFF000000, clear_z;
static int efb_width = 640, efb_height = 448;

static f32 position_matrices[10][3][4] __attribute__((aligned(16)));
static int current_position_matrix;
static f32 proj[4][4];
static f32 ge_depth_row[2], ge_depth_center = 32767.5f, ge_depth_scale = -32767.5f; /* view z to the GE's depth (haze.inl) */
static f32 viewport_center_x = 240, viewport_center_y = 136;
static f32 viewport_half_width = 240, viewport_half_height = 136; /* debug (dl_probe): the GE viewport's half size */
static int projection_type;                                       /* 0 perspective, 1 orthographic */
static f32 vp[6] = {0, 0, 640, 448, 0, 1};
static u32 sc[4] = {0, 0, 640, 448};

static GXColor material_colors[2] = {{255, 255, 255, 255}, {255, 255, 255, 255}}, ambient_colors[2];
static u8 channel_material_source[4] = {1, 1, 1, 1}, channel_lighting_on[4], channel_ambient_source[4],
          channel_light_mask[4], channel_diffuse_fn[4], channel_attenuation_fn[4];

/* frame, GE and debugging */
#include "gx/renderer_state.inl"
#include "gx/ge_command_list.inl"
#include "gx/debug_switches.inl"
#include "gx/debug_probes.inl"
#include "gx/ge_init.inl"
#include "gx/screenshot.inl"
#include "gx/frame.inl"
#include "gx/on_screen_display.inl"
#include "gx/screen_filter.inl"
#include "gx/profiler.inl"
#include "gx/present.inl"

/* the GX interface */
#include "gx/framebuffer_copy.inl"
#include "gx/gx_transform.inl"
#include "gx/gx_pixel_state.inl"
#include "gx/gx_tev.inl"
#include "gx/gx_lights.inl"
#include "gx/gx_texture_objects.inl"

/* textures, models and lights */
#include "gx/texture_binding.inl"
#include "gx/ge_state.inl"
#include "gx/model_geometry.inl"
#include "gx/model_culling.inl"
#include "gx/model_lights.inl"
#include "gx/model_skinning.inl"

/* drawing */
#include "gx/immediate_draw.inl"
#include "gx/haze.inl"
#include "gx/model_renderer.inl"
#include "gx/mesh_build.inl"
#include "gx/billboards.inl"
#include "gx/mesh_cache.inl"
#include "gx/geometry_residency.inl"
#include "gx/render_options.inl"
#include "gx/box_view_test.inl"
#include "gx/guard_band_clipper.inl"
#include "gx/mesh_culling.inl"
#include "gx/mesh_debug.inl"
#include "gx/character_shadows.inl"
#include "gx/leaves.inl"
#include "gx/water_ripples.inl"
#include "gx/scenery_lights.inl"
#include "gx/mesh_draw.inl"
#include "gx/specular.inl"
#include "gx/refraction.inl"
#include "gx/foot_shadows.inl"
#include "gx/sun_shadows.inl"
#include "gx/frame_trace.inl"
