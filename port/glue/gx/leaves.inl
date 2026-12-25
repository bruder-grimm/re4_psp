/* leaves.inl: falling leaves in the woods. Part of gx.c.
 * The GameCube version has them, the PS2 disc has no data for them: shape, colours and motion are the port's own.
 * The Media Engine moves the leaves and writes their triangles (me_task.c me_leaves_run); the CPU asks for the next
 * step and draws the last finished one, so it never waits. */
static const u16 leaf_rooms[] = {0x100, 0x103}; /* woods */
int leaves_on = 1;                              /* leaves.txt: "0" off, "2" in every room */
static MeLeaves leaves;
static LeafVertex leaf_vertices[2][(LEAF_MAX * LEAF_VERTICES + 15) & ~15] __attribute__((aligned(64)));

int re4_indoor_areas(f32 (*out)[10], int max, int *inside); /* esp_app.cpp */

static int leaves_in_room(void)
{
    u16 room = *(const u16 *)(pG + 0x4F9C);
    if (*(const u32 *)(pG + 0x58) &
        0x08000000) { /* Disp_flg, DPF_SCR: the game hides the scenery (save screen, menus, results) */
        return 0;
    }
    if (leaves_on == 2) {
        return room;
    }
    for (u32 i = 0; leaves_on && i < sizeof leaf_rooms / sizeof *leaf_rooms; i++) {
        if (leaf_rooms[i] == room) {
            return room;
        }
    }
    return 0;
}

/* once a frame, in the first run of models: they write depth, so the order does not matter */
static void leaves_pass(void)
{
    static u32 frame = ~0u;
    static f32 center[2][3];
    static int drawn; /* the buffer the GE reads; the other one is the ME's */
    static int filled;
    if (frame == stat_frames || !frame_open || projection_type != 0) {
        return;
    }
    u32 room = (u32)leaves_in_room();
    if (!room) {
        filled = 0;
        leaves.serial = 0; /* back in the same room: scattered anew, not the last step around the old camera */
        return;
    }
    frame = stat_frames;
    if (me_leaves_ready(&leaves)) {
        if (leaves.serial != room) {
            filled = 0;
        } else if (leaves.out) {
            drawn ^= 1;
            filled = 1;
        }
        int next = drawn ^ 1;
        for (int a = 0; a < 3; a++) {
            leaves.eye[a] = -(camera_matrix[0][a] * camera_matrix[0][3] + camera_matrix[1][a] * camera_matrix[1][3] +
                              camera_matrix[2][a] * camera_matrix[2][3]);
            /* the camera looks along -z of its matrix */
            center[next][a] = leaves.center[a] = leaves.eye[a] - 3500.0f * camera_matrix[2][a];
            f32 light =
                (f32)(fog_color_now() >> (8 * a) & 255) * (1.7f / 255.0f); /* the fog follows the scene's light */
            leaves.light[a] = light > 1.0f ? 1.0f : light;
        }
        /* as the game's rain: gone while the player is in one of the room's indoor areas, and never inside one */
        int inside;
        leaves.rooms = (u32)re4_indoor_areas(leaves.room, LEAF_ROOMS, &inside);
        leaves.grow += inside ? -1.0f / 30.0f : 1.0f / 30.0f;
        leaves.grow = leaves.grow < 0.0f ? 0.0f : leaves.grow > 1.0f ? 1.0f : leaves.grow;
        leaves.serial = room;
        leaves.out = leaf_vertices[next];
        me_leaves_submit(&leaves);
    }
    if (!filled) {
        return;
    }
    frame_begin();
    imm_batch_flush();
    imm_leave();
    nr_model_state(0, 0, 0);
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    f32 w[3][4] = {{1, 0, 0, center[drawn][0]}, {0, 1, 0, center[drawn][1]}, {0, 0, 1, center[drawn][2]}}, mv[3][4];
    for (int i = 0; i < 3; i++) {
        const f32 *c = camera_matrix[i];
        for (int j = 0; j < 3; j++) {
            mv[i][j] = c[j];
        }
        mv[i][3] = c[0] * w[0][3] + c[1] * w[1][3] + c[2] * w[2][3] + c[3];
    }
    glue_gx_view_model(camera_matrix, w);
    GXLoadPosMtxImm(mv, 0);
    GXSetCurrentMtx(0);
    dl_matrices(0);
    ge_lighting_off();
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D, LEAF_MAX * LEAF_VERTICES, 0,
                   leaf_vertices[drawn]);
    mesh_forget();
    nr_forget();
    matrix_epoch++;
    ge_mode_valid = 0;
    nr_model_done();
}
