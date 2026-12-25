/* ge_init.inl: GE and display set-up, video memory layout. Part of gx.c. */
static void gu_init(void)
{
    if (gu_ready) {
        return;
    }
    gu_ready = 1;
    glue_dbg_flags();
    { /* edram4.txt (test): ask for the PSP-2000's 4 MB eDRAM (Fable: sceGeEdramSetSize(0x400000)) */
        if (glue_switch_present("edram4.txt")) {
            int r = sceGeEdramSetSize(0x400000);
            glue_log("gx: sceGeEdramSetSize(4 MB) = %08x, size now %x\n", r, sceGeEdramGetSize());
        } else {
            glue_log("gx: eDRAM %x bytes\n", sceGeEdramGetSize());
        }
    }
    {
        int bytes = sceGeEdramGetSize();
        vram_geometry_base = vram_textures_on ? 0x200000u : RE4_FB_END;
        vram_tex_arena_size -= EFFECT_MAP_BYTES;
        if (vram_textures_on && bytes >= 0x400000) {
            vram_tex_arena_size = TEXTURE_BYTES;
            vram_geometry_base = RE4_FB_END + EFFECT_MAP_BYTES + TEXTURE_BYTES;
        }
        if (vram_textures_on && bytes >= 0x400000 && !glue_switch_present("nobonevram.txt")) {
            bone_vram = 0x04000000u + vram_geometry_base;
            vram_geometry_base += BONE_VRAM_BYTES;
        }
        vram_geometry_capacity = bytes > 0x200000 ? bytes - vram_geometry_base : 0;
        /* the EFB copy target (GXCopyTex) right after the depth buffer, before the texture arena
         * (gx/texture_binding.inl VT_BASE). It was at the arena's end, eDRAM 0x24E000 with the 4 MB: the GE rendered
         * into the upper 2 MB, and device title runs hung in the GE right after a copied GXCopyTex (dev_mf100t_1128
         * frame 159; dev_sqrt1 x2, dev_g7103_1127).
         */
        if (vram_textures_on) {
            efb_copy_vram_offset = RE4_FB_END;
        }
        /* 2 MB eDRAM (PSP-1000, PPSSPP) with the 8888 framebuffers: less is left than the immediate path's ring alone
         * (VI_SIZE), the arena size wrapped below zero and textures overwrote each other (codec faces, 2026-12-22).
         * shortcut: textures stay in RAM there, a smaller ring when the PSP-1000 needs the speed */
        if (vram_tex_arena_size <= VI_SIZE) {
            vram_textures_on = 0;
            glue_log("gx: no room for VRAM textures (%u KB)\n", vram_tex_arena_size >> 10);
        }
    }
    memset((void *)0x44000000, 0, RE4_FB_END); /* the frame shown first still holds the PSP menu's memory */
    sceGuInit();
    sceGuSetCallback(GU_CALLBACK_FINISH, ge_finish_callback);
    {
        if (glue_switch_present("gesig.txt")) {
            ge_marks_start();
        }
    }
    {
        if (glue_switch_present("gedump.txt")) {
            ge_dump_on = 1;
            glue_log("gx: gedump on (GE list analysis every 120 frames)\n");
        }
    }
    {
        if (glue_switch_present("efbcopy.txt")) {
            efb_copies = 1;
            glue_log("gx: efbcopy: EFB copies on\n");
        }
    }
    haze_off = glue_switch_present("nohaze.txt");
    {
        if (glue_switch_present("noefbcopy.txt")) {
            efb_copy_vram_offset = 0;
            glue_log("gx: noefbcopy: EFB copies off (draws sampling them skipped)\n");
        }
    }
    {
        if (glue_switch_present("nocopy.txt")) {
            ge_probe_no_light_copies = 1;
            glue_log("gx: nocopy probe: no overbright light copies\n");
        }
    }
    {
        if (glue_switch_present("genolight.txt")) {
            ge_probe_no_lights = 1;
            glue_log("gx: genolight probe: GE lighting off\n");
        }
    }
    {
        char b[16];
        if (glue_switch_text("farscale.txt", b, sizeof b)) {
            nr_far_scale_pinned = (f32)atof(b);
            glue_log("gx: farscale pinned %.2f\n", nr_far_scale_pinned);
        }
    }
    /* the point -> directional ratio (radius / distance), 0 = off */
    {
        char b[16];
        if (glue_switch_text("litdir.txt", b, sizeof b)) {
            light_directional_threshold = (f32)atof(b);
            glue_log("gx: litdir %.3f\n", light_directional_threshold);
        }
    }
    sceGuStart(GU_DIRECT, ge_command_lists[0]);
    sceGuDrawBuffer(RE4_FB_PSM, (void *)0, RE4_FB_STRIDE);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)RE4_FB_SECOND, RE4_FB_STRIDE);
    sceGuDepthBuffer((void *)RE4_FB_DEPTH, RE4_FB_STRIDE);
    { /* 5650 colour: ordered dither hides the banding (fog, smoke) */
        ScePspIMatrix4 d = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
        /* the GE dithers 8888 too: +-4 levels per draw, then the glow / contrast gain: a 4x4 checker of 27-36 levels
         * over every PSP picture (PPSSPP does not show it). 8888 needs none: zero matrix, the GU_DITHER switches stay
         * for 5650 */
        if (RE4_FB32) {
            memset(&d, 0, sizeof d);
        }
        sceGuSetDither(&d);
        sceGuEnable(GU_DITHER);
    }
    glue_log("gx: native %s targets %u KB, texture arena %u KB, geometry %u KB\n", RE4_FB32 ? "8888" : "5650",
             RE4_FB_END >> 10, vram_tex_arena_size >> 10, vram_geometry_capacity >> 10);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuEnable(GU_CLIP_PLANES);
    sceGuShadeModel(GU_SMOOTH);
    sceGuLightMode(GU_SINGLE_COLOR);
    sceGuModelColor(0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0);
    sceGuColorMaterial(0);
    ge_clear(0, 0, GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT | GU_STENCIL_BUFFER_BIT);
    sceGuFinish();
    ge_wait(-1, __func__);
    sceDisplayWaitVblankStart();
    sceGuDisplay(1);
}
