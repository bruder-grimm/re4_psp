// PSP port: out-of-line copies the original build had and GCC 15 does not emit (asm-label aliases, see prep.py
// OLD_LABELS)
#include "types.h"
#include "event.h"
#include "em.h"
#include "em_set.h"
#include "sce.h"
#include <math.h>
extern "C" void glue_log(const char *fmt, ...);

extern "C" void re4_evt_flg_on_status(Event *e, u32 no) { e->FlgOnStatus(no); }

// GCC 2.95 runtime names game/sce_com.cpp calls directly
#include <new>
extern "C" void *__builtin_new(unsigned int size) { return ::operator new(size); }
extern "C" void __builtin_delete(void *p) { ::operator delete(p); }
extern "C" void *__builtin_vec_new(unsigned int size) { return ::operator new[](size); }
extern "C" void __builtin_vec_delete(void *p) { ::operator delete[](p); }

// The module prologs walk _ctors / _dtors (the SN linker script's constructor lists). On the PSP every module is linked
// into the program and its constructors already ran at start-up (init_array), so the lists are empty.
extern "C" {
void (*_ctors[1])(void) = {0};
void (*_dtors[1])(void) = {0};
}

// RE4 Lite: sound is cut for now (prep.py sound_off)
// glue_snd_init clears re4_sound_off (nosound.txt keeps it), the music player sets re4_snd_str (snd.c); sequenced BGM /
// door SE stay stubbed
extern "C" {
int re4_sound_off = 1;
int re4_snd_nomus = 1;
int re4_snd_str = 0;
}

// Test hooks for the input script (port/glue/io.c "TP"): move the player; read the player's position for the frame log
#include "player.h"
#include "global.h"
#include "scheduler.h"
extern "C" void re4_test_teleport(float x, float y, float z, float ry)
{
    if (pPL == 0) {
        return;
    }
    Vec p = {x, y, z};
    Vec a = {0.0f, ry, 0.0f};
    pPL->setPos(&p);
    pPL->setAng(&a);
    pG->pl_life = pG->pl_life_max;  // a tour of places survives the enemies
}
// route.txt (test, port/tools/device/route.py): "FIRST_READ", then a line "x y z" per point. Leon runs from point to
// point with the stick, as a player does, with full life; stuck for 3 s: the run ends there (putting him on the next
// point took him through walls, 2026-12-23).
#include <stdlib.h>
#include <math.h>
extern "C" int glue_switch_text(const char *name, char *text, int size);
extern "C" unsigned re4_test_walk(unsigned read_no)
{
    static float route[160][3];
    static int points = -1, at;
    static unsigned first, still;
    static Vec before;
    if (points < 0) {
        static char text[4096];
        points = 0;
        if (glue_switch_text("route.txt", text, sizeof text)) {
            char *p = text;
            first = strtoul(p, &p, 10);
            for (; points < 160; points++) {
                char *q = p;
                for (int i = 0; i < 3; i++) {
                    route[points][i] = (float)strtod(q, &q);
                }
                if (q == p) {
                    break;
                }
                p = q;
            }
            glue_log("pad: route of %d points from read %u\n", points, first);
        }
    }
    if (points == 0 || read_no < first || pPL == 0) {
        return 0;
    }
    pG->pl_life = pG->pl_life_max;
    if (at >= points) {  // there: he stands
        return 0;
    }
    const float *to = route[at];
    float dx = to[0] - pPL->pos.x, dz = to[2] - pPL->pos.z;
    if (dx * dx + dz * dz < 700.0f * 700.0f) {
        if (++at == points) {
            glue_log("pad: route done at read %u\n", read_no);
        }
        return 0;
    }
    float mx = pPL->pos.x - before.x, mz = pPL->pos.z - before.z;
    still = mx * mx + mz * mz < 20.0f * 20.0f ? still + 1 : 0;
    before = pPL->pos;
    float turn = atan2f(dx, dz) - pPL->ang.y;
    turn = atan2f(sinf(turn), cosf(turn));
    if (still > 90) {
        glue_log("pad: route: stuck at %.0f %.0f %.0f before point %d, ends here\n", before.x, before.y, before.z, at);
        at = points;
        return 0;
    }
    unsigned keys = turn > 0.12f ? 0x40000 : turn < -0.12f ? 0x80000 : 0;  // stick left / right
    if (fabsf(turn) < 0.9f) {
        keys |= 0x10000 | 0x200;  // stick up + B: run
    }
    return keys;
}
// "<read no> ROOM 101 x y z rot" in input.txt (room tour): the door jump the room scripts use
#include "sce_at.h"
#include "sce_sys.h"
#include "game.h"
extern "C" void *malloc(__SIZE_TYPE__);
#include <string.h>
#include "room_data.h"
#include "flag_rsf.h"
// Every test jump starts from the same progress: a copy of the new game's save image, loaded before each jump.
// Without it the tour carried Ashley, lost life and story flags from room to room; the PS2 sweep loads a state per
// room.
static u8 *s_fresh;
extern "C" int glue_switch_text(const char *name, char *text, int size);
// title.txt "X" (test): the title offers what a finished game unlocks (extra modes, characters)
extern "C" void re4_test_unlock()
{
    char t[4];
    if (glue_switch_text("title.txt", t, sizeof t) && t[0] == 'X') {
        ExtFlagOn(pSys, EXT_HARD_MODE);
        for (int i = EXT_GET_ADA; i <= EXT_GET_OMAKE_ETC_GAME; i++) {
            ExtFlagOn(pSys, i);
        }
    }
}
// omake.txt "CHARACTER STAGE" (test): New Game starts an extra mode as its menu does. pG->pl_type (0 Leon, 2 Ada, 3
// HUNK, 4 Krauser, 5 Wesker) and Mercenaries stage 0-3; stage 9 = Assignment Ada
extern "C" void re4_test_omake(signed char *stage)
{
    char t[8];
    if (glue_switch_text("mode.txt", t, sizeof t)) {  // mode.txt "3" / "5" / "6" (test): Easy, Normal, Professional
        pG->game_mode = t[0] - '0';
    }
    if (!glue_switch_text("omake.txt", t, sizeof t)) {
        return;
    }
    pG->pl_type = t[0] - '0';
    pG->pl_costume = pG->pl_type == 0;
    if (t[2] == '9') {
        SysFlagOn(pG, SYS_OMAKE_ADA_GAME);
    } else {
        SysFlagOn(pG, SYS_OMAKE_ETC_GAME);
        *stage = t[2] - '0';
    }
}
// "ROOM ... MASK": save flags (word 0) the room starts with, e.g. its intro event seen
static unsigned s_room, s_rsf;
// SceSys.pDoorFunc: gameDoordemo calls it once the old room is stopped (a load in r207's running event broke the jump)
void PlSelect(int type);
int PlSetCostume();
// keys.txt: every key item of the story is in the bag after a test jump (doors and locks opened the way a player does)
// "all", or the numbers (hex) of the doors to take
extern "C" int re4_test_keys(int door)
{
    static char text[64];
    static int on = -1;
    if (on < 0) {
        on = glue_switch_text("keys.txt", text, sizeof text) != 0;
    }
    if (on && door >= 0 && text[0] != 'a') {
        for (char *p = text, *q;; p = q) {
            int n = strtol(p, &q, 16);
            if (q == p || n == door) {
                return q != p;
            }
        }
    }
    return on;
}
int re4_test_story =
    -1;  // scenetest.txt 12:N: this flag of the story is set again, with Ashley there, after a test jump's fresh game
static void re4_test_fresh(void *)
{
    if (s_fresh == 0) {
        return;
    }
    memcpy(pSaveData, s_fresh, ((SAVE_DATA_HEAD *)s_fresh)->size);
    GameSave.load(pSaveData);
    if (s_room == 0x20d ||
        s_room == 0x20e) {  // Ashley's own section: with Leon there its cranks and lanterns do not exist
        PlSelect(1);
    }
    if (re4_test_keys(-1)) {
        static const u8 key[] = {0x1D, 0x1E, 0x1F, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x6E, 0x6F, 0x74, 0x7A,
                                 0x7B, 0x80, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x8B, 0x8C, 0x8D,
                                 0x92, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xC3, 0xC4, 0xC5};
        static char text[64];
        glue_switch_text("keys.txt", text, sizeof text);
        if (strchr(text, '+')) {  // "... / +": as if the story had unlocked every door
            pG->Key_flg[0] = pG->Key_flg[1] = ~0u;
        }
        char *p = strchr(text, '/'), *q;  // "DOOR ... / ITEM ...": only these items
        for (unsigned i = 0; p == 0 && i < sizeof key; i++) {
            ItemMgr.get((ITEM_ID)key[i], 1);
        }
        for (int id; p && (id = strtol(p + 1, &q, 16)) != 0; p = q) {
            ItemMgr.get((ITEM_ID)id, 1);
        }
        PlSetCostume();  // "/ FE": the armor is worn
    }
    if (re4_test_story >= 0) {
        ScfFlagOn(pG, re4_test_story);
        StaFlagOn(pG, STA_SUB_ASHLEY);
    }
    char nodeath[4];
    if (glue_switch_text("nodeath.txt", nodeath, sizeof nodeath)) {  // Leon cannot die (hits)
        DbgFlagOn(pG, DBG_NO_DEATH);
    }
    if (s_rsf && RoomData.getRoomSavePtr(s_room)) {
        RsfFlags(s_room)[0] |= s_rsf;
    }
}
static void re4_test_fresh_take()
{
    if (s_fresh || pSaveData == 0 || pSaveData->base == 0) {
        return;
    }
    GameSave.save(pSaveData, -1);
    s_fresh = (u8 *)malloc(pSaveData->size);
    if (s_fresh == 0) {
        glue_log("pad: no memory for the save image copy\n");
        return;
    }
    memcpy(s_fresh, pSaveData, pSaveData->size);
}
// the pose of a scripted SHOT, same fields as refsweep.py's PS2 pose.txt: Leon's position, camera position, target, yaw
extern "C" void re4_test_pose(unsigned read_no)
{
    if (pPL == 0) {
        return;
    }
    CAMERA_POINT *c = &pG->Camera.param;
    glue_log("pad: shot %u r%03x pose %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", read_no, pG->room_id,
             pPL->pos.x, pPL->pos.y, pPL->pos.z, c->Campos.x, c->Campos.y, c->Campos.z, c->Target.x, c->Target.y,
             c->Target.z, pPL->ang.y);
    int n = 0;
    for (EM_LIST *e = pG->Em_list; e < pG->Em_list + 256; e++) {
        n += (e->be_flag & 2) != 0;
    }
    glue_log("pad: shot %u mode %d country %d level %d point %d life %d money %d, %d alive, %d set\n", read_no, pG->game_mode,
             pG->game_country, pG->Game_level, (int)pG->point, pG->pl_life, (int)pG->peseta, SceCountEmAlive(0x10, 0x20), n);
}
extern "C" void re4_test_room(unsigned room, float x, float y, float z, float ry, unsigned rsf)
{
    s_room = room;
    s_rsf = rsf;
    glue_log("pad: room jump state pl %p rno %d %d %d %d\n", (void *)pPL, pG->Rno0, pG->Rno1, pG->Rno2, pG->Rno3);
    if (pPL == 0) {
        return;
    }
    re4_test_fresh_take();
    Vec p = {x, y, z};
    Vec a = {0.0f, ry, 0.0f};
    // the door refuses while Ashley is out of reach (CheckDoorJumpWithAshley): the tour stayed in r332 from
    // r333 on with the HUD still running; a test jump skips that check
    int keep = ScfFlagChk(pG, SCF_NO_ASHLEY_DIST_CK);
    ScfFlagOn(pG, SCF_NO_ASHLEY_DIST_CK);
    SceAtExecRoomJump((u16)room, &p, &a, 0);
    if (pG->Rno0 == 4) {
        SceSys.pDoorFunc = (TaskFunc)re4_test_fresh;
        SceSys.pDoorParam = 0;
    }
    if (!keep) {
        ScfFlagOff(pG, SCF_NO_ASHLEY_DIST_CK);
    }
}
// "<read no> SAVE" in input.txt (test): the typewriter's save screen (what sceAtFunc_save does), in task slot 2 (only
// slots 0-3 run)
void CardSave(int no, int f);
static void re4_save_task()
{
    CardSave(0, 1);
    TaskExit();
}
extern "C" void re4_test_save()
{
    if (pPL != 0 && TaskStatus(2) == 0) {
        TaskExec(2, (TaskFunc)re4_save_task, 0);
    }
}
// "<read no> ARM id [part]" in input.txt (test): get 10 of a weapon item and equip it, as closing the inventory does
// (sscrn.cpp)
#include "item.h"
#include "sscrn.h"
#include "puzzle.h"
static unsigned s_arm, s_part;
static void re4_arm_task()
{
    if (ItemMgr.search(s_arm) == 0) {
        if (!PutInCase((ITEM_ID)s_arm, 10, (s8)SubScreenWk.board_size)) {
            ItemMgr.get((ITEM_ID)s_arm, 10);  // no room in the case
        }
    }
    cItem *item = ItemMgr.search(s_arm);
    if (s_part && item) {
        if (!ItemMgr.search(s_part)) {
            if (!PutInCase((ITEM_ID)s_part, 1, (s8)SubScreenWk.board_size)) {
                ItemMgr.get((ITEM_ID)s_part, 1);
            }
        }
        glue_log("pad: part %02x on %02x: %d\n", s_part, s_arm, ItemMgr.partsCombine(item, ItemMgr.search(s_part)));
    }
    int armed = item && ItemMgr.arm(item);
    int no = WeaponId2WeaponNo(ItemMgr.weaponId()), type = WeaponId2WeaponType(ItemMgr.weaponId());
    glue_log("pad: arm item %02x: %d, weapon %d type %d\n", s_arm, armed, no, type);
    if (armed) {
        pPL->weaponRelease();
        pPL->weaponLoad(no, type);
        pPL->weaponInit();
    }
    TaskExit();
}
extern "C" void re4_test_arm(unsigned item, unsigned part)
{
    s_arm = item;
    s_part = part;
    if (pPL != 0 && TaskStatus(2) == 0) {
        TaskExec(2, (TaskFunc)re4_arm_task, 0);
    }
}
// G3.4 log: kills, pesetas
extern "C" void re4_test_counts(unsigned *out)
{
    out[0] = pG->c_kill_cnt;
    out[1] = pG->peseta;
}
// "<read no> AIM" in input.txt (test, G3.4): turn the player to the nearest live enemy and log it (id, distance, hp)
extern "C" void re4_test_aim()
{
    if (pPL == 0) {
        return;
    }
    cEm *best = 0;
    float bd = 1e30f;
    for (cEm *e = EmMgr.getActiveWork(); e; e = EmMgr.getNext(e)) {
        if (e->id < 0x10 || e->id > 0x3F || e->hp <= 0) {  // enemies, no crates
            continue;
        }
        float dx = e->pos.x - pPL->pos.x, dz = e->pos.z - pPL->pos.z, d = dx * dx + dz * dz;
        if (d < bd) {
            bd = d;
            best = e;
        }
    }
    if (!best) {
        return;
    }
    Vec a = {0.0f, atan2f(best->pos.x - pPL->pos.x, best->pos.z - pPL->pos.z), 0.0f};
    pPL->setAng(&a);
    glue_log("pad: aim enemy %x dist %.0f hp %d at %.0f %.0f %.0f\n", best->id, sqrtf(bd), best->hp, best->pos.x,
             best->pos.y, best->pos.z);
}
extern "C" float re4_last_drop[3];
float re4_last_drop[3];
// "<read no> GOITEM" (test, G3.4): stand on the last item an enemy dropped, so the pick-up prompt can be taken
extern "C" void re4_test_goitem()
{
    if (pPL && (re4_last_drop[0] != 0.0f || re4_last_drop[2] != 0.0f)) {
        Vec p = {re4_last_drop[0], re4_last_drop[1], re4_last_drop[2]};
        pPL->setPos(&p);
    }
}
extern "C" int re4_test_player_pos(float *out)
{
    if (pPL == 0) {
        return 0;
    }
    out[0] = pPL->pos.x;
    out[1] = pPL->pos.y;
    out[2] = pPL->pos.z;
    return 1;
}

// The Ganado modules em10..em20 share one linked copy of em10.cpp (build.py SHARED_UNITS). On the GameCube each module
// carried its own copy and so its own Em10SetFunc (the model / motion table setup its prolog registers); here there is
// one variable. Each enemy module slot keeps the value its prolog set and puts it back when the slot is reused
// (read.cpp), and every enemy remembers the value at its creation (em.cpp), which em10_R0_Init uses.
extern "C" void *Em10SetFunc;
static void *em10_slot[4];
extern "C" void re4_em10_slot_save(int i)
{
    if ((unsigned)i < 4) {
        em10_slot[i] = Em10SetFunc;
    }
}
extern "C" void re4_em10_slot_load(int i)
{
    if ((unsigned)i < 4 && em10_slot[i]) {
        Em10SetFunc = em10_slot[i];
    }
}
static struct {
    void *em;
    void *fn;
} em10_reg[1024];
extern "C" void re4_em10_set_reg(void *em)
{
    unsigned h = ((unsigned)em >> 4) & 1023;
    for (int i = 0; i < 1024; i++, h = (h + 1) & 1023) {
        if (em10_reg[h].em == em || !em10_reg[h].em) {
            break;
        }
    }
    em10_reg[h].em = em;
    em10_reg[h].fn = Em10SetFunc;
}
extern "C" void *re4_em10_set_get(void *em, void *fallback)
{
    unsigned h = ((unsigned)em >> 4) & 1023;
    for (int i = 0; i < 1024 && em10_reg[h].em; i++, h = (h + 1) & 1023) {
        if (em10_reg[h].em == em) {
            return em10_reg[h].fn ? em10_reg[h].fn : fallback;
        }
    }
    return fallback;
}
