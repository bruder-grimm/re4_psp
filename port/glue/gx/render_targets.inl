/* render_targets.inl: the game's render targets (TexRender.cpp). Part of gx.c.
 * Water, r100's sky and some event screens show effect particles that the game first draws into a corner of the frame.
 * GX copies that corner into a texture. So does this, into 64 x 64 texels of VRAM; a model with a target in its texture
 * blend table gets it in place of its own texture, as on the PS2 (TexBlend, 0x25ca40). */
#define TARGET_SIZE 64
#define TARGET_BYTES (TARGET_SIZE * TARGET_SIZE * 2u)
static struct {
    const u8 *texels; /* in VRAM; 0: none, the model keeps its texture */
    int clamp;
} render_targets[8];          /* TexRender.cpp g_RndMgr */
static int target_shown = -1; /* the target the next model shows */
#define TARGET_REFRACTION 100 /* the model is drawn with refraction.inl's pictures */
static void refraction_bind(void);

/* the game draws into the corner from here on: it is not part of the letterboxed picture */
void glue_render_target_begin(void)
{
    target_corner = 1;
    vp_dirty = 1;
}
void glue_render_target_end(void)
{
    target_corner = 0;
    vp_dirty = 1;
}
/* The corner GXSetTexCopySrc named becomes target `no`, at its own place behind the screen copy: taken from the texture
 * arena it found that full in rooms with many textures, and the water stayed flat (r333, 2026-12-25). buffer: the
 * game's memory for it, not used */
void glue_render_target_copy(u32 no, const void *buffer, int clamp)
{
    (void)buffer;
    const u8 *texels = frame_open && efb_copy_vram_offset
                           ? (const u8 *)(0x04000000u + RE4_FB_END + SHARED_MAP_BYTES + no * TARGET_BYTES)
                           : 0;
    render_targets[no].clamp = clamp;
    render_targets[no].texels = texels;
    if (!texels) {
        return;
    }
    imm_batch_flush();
    if (clear_pending) {
        frame_clear();
    }
    ge_ext_gen++;
    sceGuDrawBufferList(GU_PSM_5650, (void *)((u32)texels & 0x3FFFFFu), TARGET_SIZE);
    sceGuOffset(2048 - TARGET_SIZE / 2, 2048 - TARGET_SIZE / 2);
    sceGuViewport(2048, 2048, TARGET_SIZE, TARGET_SIZE);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuScissor(0, 0, TARGET_SIZE, TARGET_SIZE);
    copy_state();
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(RE4_FB_PSM, 0, 0);
    sceGuTexImage(0, 512, 512, RE4_FB_STRIDE, (void *)(0x04000000u + (u32)gx_draw_fb));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexFlush();
    f32 sx = (f32)SCR_W / efb_width, sy = (f32)SCR_H / efb_height;
    textured_strips(efb_copy_src[0] * sx, efb_copy_src[1] * sy, (efb_copy_src[0] + efb_copy_src[2]) * sx,
                    (efb_copy_src[1] + efb_copy_src[3]) * sy, 0, 0, TARGET_SIZE, TARGET_SIZE);
    sceGuTexFlush();
    copy_done();
}
/* the target the models drawn from here on show, -1: their own textures */
void nr_show_target(int no) { target_shown = no >= 0 && render_targets[no].texels ? no : -1; }
/* after a part's state list (nr_state_call) */
static NR_COLD void target_bind(void)
{
    if (target_shown == TARGET_REFRACTION) {
        refraction_bind();
        return;
    }
    int wrap = render_targets[target_shown].clamp ? GU_CLAMP : GU_REPEAT; /* the GE has no mirroring */
    ge_tex_mode(GU_PSM_5650, 0, 0);
    sceGuTexImage(0, TARGET_SIZE, TARGET_SIZE, TARGET_SIZE, render_targets[target_shown].texels);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(wrap, wrap);
    sceGuTexFlush();
}
