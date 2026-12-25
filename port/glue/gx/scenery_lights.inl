/* scenery_lights.inl: flickering, moving and effect lights on the baked rooms. Part of gx.c.
 * The PS2 draws its rooms unlit in baked vertex colours. The GE adds a point light's ambient part without a normal,
 * with its falloff per vertex: the baked colour x (1 + light), in the same draw and from the same data. */
#define SCENERY_LIGHTS 8
static struct {
    ScePspFVector3 pos;
    f32 constant, quadratic, reach;
    u32 color;
} scenery_lights[SCENERY_LIGHTS];
static int scenery_light_count;
static int scenery_lights_used; /* GE lights holding an ambient colour now */
int scenery_lights_on = 1;      /* roomlight.txt: "0" off */
static u32 scenery_lit_models, scenery_light_frames, scenery_light_total;

/* called by the game (light.cpp sceneryLights) once a frame */
void glue_scenery_lights_begin(void)
{
    scenery_light_total += scenery_light_count;
    if (++scenery_light_frames == 120) {
        if (scenery_light_total) {
            glue_stat("scenery lights: per frame %.1f lights, %.1f lit models\n", scenery_light_total / 120.0f,
                      scenery_lit_models / 120.0f);
        }
        scenery_light_frames = scenery_light_total = scenery_lit_models = 0;
    }
    scenery_light_count = 0;
}
void glue_scenery_light(const f32 pos[3], f32 radius, f32 power, int r, int g, int b)
{
    if (!scenery_lights_on || scenery_light_count == SCENERY_LIGHTS || r + g + b < 6 || power <= 0.0f) {
        return;
    }
    int i = scenery_light_count++;
    scenery_lights[i].pos = (ScePspFVector3){pos[0], pos[1], pos[2]};
    /* as the characters' quadratic light (trans_lit.cpp natLightCompute): a tenth is left at the radius */
    /* the power goes into the colour up to 255, the rest into the falloff factor (the GE cuts that off at 1: full light
     * around an explosion, as the colour's own limit does it on the GameCube) */
    int top = r > g ? r : g;
    top = b > top ? b : top;
    f32 fold = power * top > 255.0f ? 255.0f / top : power;
    scenery_lights[i].constant = fold / power;
    scenery_lights[i].quadratic = power > 0.1f ? (power - 0.1f) * 10.0f / (radius * radius) * fold / power : 0.0f;
    power = fold;
    scenery_lights[i].reach = radius * 1.5f;
    r = (int)(r * power);
    g = (int)(g * power);
    b = (int)(b * power);
    scenery_lights[i].color =
        0xFF000000u | (u32)(b > 255 ? 255 : b) << 16 | (u32)(g > 255 ? 255 : g) << 8 | (u32)(r > 255 ? 255 : r);
}

/* the lights that reach this model, at most 4; bit mask */
static u32 scenery_lights_reaching(const NrMesh *m, const f32 pm[3][4])
{
    u32 mask = 0;
    int n = 0;
    f32 k = power_of_two(-m->frac);
    for (int i = 0; i < scenery_light_count && n < 4; i++) {
        const f32 *p = &scenery_lights[i].pos.x;
        f32 far = 0.0f;
        for (int a = 0; a < 3 && far >= 0.0f; a++) { /* world box of the model */
            f32 c = pm[a][3], h = 0.0f;
            for (int x = 0; x < 3; x++) {
                c += pm[a][x] * (m->box.bmin[x] + m->box.bmax[x]) * 0.5f * k;
                h += fabsf(pm[a][x]) * (m->box.bmax[x] - m->box.bmin[x]) * 0.5f * k;
            }
            f32 d = fabsf(p[a] - c) - h;
            if (d > 0.0f) {
                far += d * d;
            }
        }
        if (far < scenery_lights[i].reach * scenery_lights[i].reach) {
            mask |= 1u << i;
            n++;
        }
    }
    return mask;
}
/* after the lighting state of a baked model: lighting is on, no GE light enabled, the vertex colour is the ambient
 * material */
static void scenery_lights_set(u32 mask)
{
    int n = 0;
    for (; mask; mask &= mask - 1) {
        int i = __builtin_ctz(mask);
        sceGuLight(n, GU_POINTLIGHT, GU_AMBIENT, &scenery_lights[i].pos);
        sceGuLightColor(n, GU_AMBIENT, scenery_lights[i].color);
        sceGuLightColor(n, GU_DIFFUSE, 0);
        sceGuLightAtt(n, scenery_lights[i].constant, 0.0f, scenery_lights[i].quadratic);
        *gu_list->current++ = (0x18u + n++) << 24 | 1; /* GU_LIGHT0 + n */
    }
    scenery_lights_used = n;
    scenery_lit_models++;
}
/* the other models' lights use the diffuse part only: the ambient colour goes back to black */
static void scenery_lights_clear(void)
{
    while (scenery_lights_used) {
        int n = --scenery_lights_used;
        sceGuLightColor(n, GU_AMBIENT, 0);
        *gu_list->current++ = (0x18u + n) << 24;
    }
    ge_light_count = -1;
}
