/* water_ripples.inl: waves where something moves the water. Part of gx.c.
 * The game simulates a 64 x 64 grid per water surface (Espgen42.cpp) and draws it bent from a copy of the screen. The
 * port keeps the grid's plane for the height queries and simulates a finer field around the camera on the Media Engine
 * (me_task.c me_ripples_run), fed by the same splashes (AddWaterPower). Only cells that move become triangles: a light
 * and a dark side per wave. Still water costs nothing. */
int ripples_on = 1; /* ripples.txt: "0" off */
static MeRipples ripples;
static RippleVertex *ripple_vertices[2];
static f32 ripple_origin[2][3]; /* world position of each buffer's vertices */
static u32 ripple_quads[2];
static int ripple_drawn, ripple_active; /* the buffer the GE reads; frames the field still needs steps */
static f32 ripple_plane;
static struct {
    f32 x, z, power;
} ripple_push[RIPPLE_PUSHES];
static u32 ripple_pushes;

/* memory for one water surface, from the game's heap; NULL: none */
u32 glue_ripples_bytes(void)
{
    return 2 * RIPPLE_CELLS * RIPPLE_CELLS * sizeof(f32) + 2 * RIPPLE_QUADS * 6 * sizeof(RippleVertex) + 64;
}
void glue_ripples_open(void *memory, f32 plane)
{
    u8 *p = (u8 *)(((u32)memory + 63) & ~63u);
    u32 grid = RIPPLE_CELLS * RIPPLE_CELLS * sizeof(f32), list = RIPPLE_QUADS * 6 * sizeof(RippleVertex);
    ripples.height[0] = (f32 *)p;
    ripples.height[1] = (f32 *)(p + grid);
    ripple_vertices[0] = (RippleVertex *)(p + 2 * grid);
    ripple_vertices[1] = (RippleVertex *)(p + 2 * grid + list);
    /* the last owner's lines leave the CPU's cache before the ME writes there */
    sceKernelDcacheWritebackInvalidateRange(p, 2 * grid + 2 * list);
    ripples.serial++;
    ripple_plane = plane;
    ripple_active = ripple_drawn = 0;
    ripple_pushes = ripple_quads[0] = ripple_quads[1] = 0;
}
/* 1: the memory may be freed (0: the ME did not answer, keep it) */
int glue_ripples_close(void)
{
    ripple_active = 0;
    ripple_quads[0] = ripple_quads[1] = 0;
    ripple_vertices[0] = ripple_vertices[1] = NULL;
    for (int i = 0; i < 20 && !me_ripples_ready(&ripples); i++) {
        sceKernelDelayThread(500);
    }
    return me_ripples_ready(&ripples);
}
void glue_ripples_push(f32 x, f32 z, f32 power)
{
    if (ripples_on && ripple_vertices[0] && ripple_pushes < RIPPLE_PUSHES) {
        ripple_push[ripple_pushes].x = x;
        ripple_push[ripple_pushes].z = z;
        ripple_push[ripple_pushes++].power = power;
        ripple_active = 90; /* a splash has faded after 3 s */
    }
}
/* once a game frame: takes the finished step and asks for the next one */
void glue_ripples_step(void)
{
    if (!ripple_active || !ripple_vertices[0] || !me_ripples_ready(&ripples)) {
        return;
    }
    sceKernelDcacheInvalidateRange((void *)&ripples.quads, 64);
    if (ripples.ticket && ripples.made == ripples.serial) {
        ripple_drawn ^= 1;
        ripple_quads[ripple_drawn] = ripples.quads;
    }
    --ripple_active;
    int next = ripple_drawn ^ 1;
    ripple_quads[next] = 0;
    f32 eye[3], ahead[2] = {-camera_matrix[2][0], -camera_matrix[2][2]};
    for (int a = 0; a < 3; a++) {
        eye[a] = -(camera_matrix[0][a] * camera_matrix[0][3] + camera_matrix[1][a] * camera_matrix[1][3] +
                   camera_matrix[2][a] * camera_matrix[2][3]);
    }
    f32 d = sqrtf(ahead[0] * ahead[0] + ahead[1] * ahead[1]);
    d = d > 0.01f ? 1.0f / d : 0.0f;
    ripples.toward[0] = -ahead[0] * d;
    ripples.toward[1] = -ahead[1] * d;
    /* the field: around a point 3.5 m ahead of the camera, on whole cells of the world */
    f32 half = RIPPLE_CELLS / 2;
    ripples.x = (int)floorf((eye[0] + ahead[0] * d * 3500.0f) / RIPPLE_SIZE - half);
    ripples.z = (int)floorf((eye[2] + ahead[1] * d * 3500.0f) / RIPPLE_SIZE - half);
    ripple_origin[next][0] = ripples.x * RIPPLE_SIZE;
    ripple_origin[next][1] = ripple_plane;
    ripple_origin[next][2] = ripples.z * RIPPLE_SIZE;
    ripples.pushes = 0;
    for (u32 i = 0; i < ripple_pushes; i++) {
        int x = (int)floorf(ripple_push[i].x / RIPPLE_SIZE), z = (int)floorf(ripple_push[i].z / RIPPLE_SIZE);
        if (x > ripples.x + 2 && z > ripples.z + 2 && x < ripples.x + RIPPLE_CELLS - 3 &&
            z < ripples.z + RIPPLE_CELLS - 3) {
            ripples.push[ripples.pushes].x = x;
            ripples.push[ripples.pushes].z = z;
            ripples.push[ripples.pushes++].power = ripple_push[i].power;
        }
    }
    ripple_pushes = 0;
    u32 fog = fog_color_now(), light = 0;
    for (int a = 0; a < 3; a++) { /* bright sides: the scene's own light, twice the fog's colour */
        u32 c = (fog >> (8 * a) & 255) * 2 + 90;
        light |= (c > 255 ? 255 : c) << (8 * a);
    }
    ripples.light = light;
    ripples.out = ripple_vertices[next];
    me_ripples_submit(&ripples);
}
/* in the water's place of the draw order (Espgen42_TransSub) */
void glue_ripples_draw(void)
{
    int b = ripple_drawn;
    if (!ripple_quads[b] || !ripple_active) {
        return;
    }
    frame_begin();
    imm_batch_flush();
    imm_leave();
    nr_model_state(1, 0, 0);
    nr_model_blend(0);
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    const f32 *o = ripple_origin[b];
    f32 w[3][4] = {{1, 0, 0, o[0]}, {0, 1, 0, o[1]}, {0, 0, 1, o[2]}}, mv[3][4];
    for (int i = 0; i < 3; i++) {
        const f32 *c = camera_matrix[i];
        for (int j = 0; j < 3; j++) {
            mv[i][j] = c[j];
        }
        mv[i][3] = c[0] * o[0] + c[1] * o[1] + c[2] * o[2] + c[3];
    }
    glue_gx_view_model(camera_matrix, w);
    GXLoadPosMtxImm(mv, 0);
    GXSetCurrentMtx(0);
    dl_matrices(0);
    ge_lighting_off();
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D, ripple_quads[b] * 6, 0,
                   ripple_vertices[b]);
    mesh_forget();
    nr_forget();
    matrix_epoch++;
    ge_mode_valid = 0;
    nr_model_done();
}
