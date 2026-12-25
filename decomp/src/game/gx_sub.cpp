// game/gx_sub: frame clear colour (D:/Bio4/Prog/gx_sub.cpp). The copy clears to black and
// bio4_AddBgColor draws the real background colour as a full-screen quad at the far plane.
#include "types.h"
#include "vec.h"
#include "global.h"
#include "gx.h"
#include "light.h"
#include "gx_sub.h"
#include "view.h"
#include "ge_imm.h"


GXColor g_sysBgColor = {0, 0, 0, 0};
GXColor clr_black = {0, 0, 0, 0};


// Overrides the background colour for the next frame (Status_flg[1] 0x40 = override active).
// Copy-clear colour: the frame buffer is cleared to black, the background colour is drawn
// by bio4_AddBgColor instead.
void bio4_GXSetCopyClear(GXColor clear_clr, u32 clear_z)
{
    StaFlagOn(pG, STA_SET_BG_COLOR);
    g_sysBgColor = clear_clr;
    GXSetCopyClear(clr_black, clear_z);
}

// Draws the background quad: the override colour when set, else the light environment's bgColor
// (black when its x8 is 0); nothing when the colour is all zero. Debug_flg[0] sign bit clear
// consumes the override each frame.
// Draw the background colour as a full-screen quad at the far plane.
void bio4_AddBgColor()
{
    static f32 TEST_Z = -0.99999f;
    Mtx44 proj;
    Mtx mtx;
    GXColor black = {0, 0, 0, 0};
    GXColor bg;

    C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, 1.0f);
    GXSetProjection(proj, 1);

    if (!DbgFlagChk(pG, DBG_TEST_MODE)) {
        StaFlagOff(pG, STA_SET_BG_COLOR);
    }
    if (!StaFlagChk(pG, STA_SET_BG_COLOR)) {
        cLightEnv* env = LightMgr.getEnvPtr();
        bg = env->Fog.Color;
        if (env->Fog.Type == 0) {
            bg.b = 0;
            bg.g = 0;
            bg.r = 0;
        }
        bg.a = 0;
    } else {
        bg = g_sysBgColor;
    }
    if (bg.r != 0 || bg.g != 0 || bg.b != 0 || bg.a != 0) {
        // PSP: full-screen ONE/ONE add of the bg colour, z ALWAYS + write (folded into the frame clear when first)
        static const GeMode m = { GE_ADD, GE_Z_ALWAYS, GE_NOAT, GE_T_MODA, GE_ZW | GE_NT };
        ge_imm_fill(&m, ge_rgba(bg.r, bg.g, bg.b, bg.a), TEST_Z);
    }
    LightMgr.setFog();
}

#ifdef __psp__
extern "C" f32 glue_near_haze(void);   // port/glue/gx/gx_pixel_state.inl
// PSP port: the share of the PS2's fog in front of where the GE's fog starts, over the finished world, before the screen effects.
void bio4_NearHaze()
{
    static const GeMode m = { GE_ALPHA, GE_NOZ, GE_NOAT, GE_T_MODA, GE_NT };
    Mtx44 proj;
    f32 haze = glue_near_haze();

    if (haze == 0.0f) {
        return;
    }
    C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, 1.0f);
    GXSetProjection(proj, 1);
    GXColor c = LightMgr.getEnvPtr()->Fog.Color;
    ge_imm_fill(&m, ge_rgba(c.r, c.g, c.b, (u8) (haze * 255.0f + 0.5f)), -0.5f);
}
#endif
