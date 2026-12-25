// Test switch scenetest.txt (port/tools/device/scenes.py): plays a room's cutscenes to their end and answers every
// prompt with real pad presses. "doors ROOM:x:y:z:rot ..." takes every door of these rooms with a real button press,
// checks where it leads and that Leon can move there. "fight ID READS [OFFSET:ARG ...]" starts these events, stands in
// front of the enemies with that id (hex), life refilled, and answers every prompt. First word: "press" answers
// prompts, "fail" never presses, "only" answers and does nothing else. Then one OFFSET:ARG (hex) per scene: its starter
// function, counted from re4_scene_base. Starts the next one when the player has control again, checks that by moving
// him, then leaves the game.
#include "player.h"
#include "pl_sub.h"
#include "em.h"
#include "em_sub.h"
#include "em10.h"
#include "pl_wep.h"
#include "sce.h"
#include "atari.h"
#include "embox.h"
#include "global.h"
#include "scheduler.h"
#include "sce_sys.h"
#include "sce_at.h"
#include "event.h"
#include "act_btn.h"
#include "cockpit.h"
#include "item.h"
#include "embarrel.h"
#include "emtorch.h"
#include "esp.h"
#include "espgen.h"
#include "light.h"
#include "scroll.h"
#include "cam_ctrl.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "room_data.h"

extern "C" int sceKernelTotalFreeMemSize(void);
extern "C" int sceKernelMaxFreeMemSize(void);
extern "C" int glue_switch_text(const char *name, char *text, int size);
extern "C" void glue_log(const char *, ...);
extern "C" void glue_memmap(const char *why);
extern "C" unsigned glue_quit_frame, glue_shot_req;

static int s_mode = -1;  // 0 off, 1 press, 2 fail, 3 only, 4 doors, 5 fight, 6 push
static unsigned s_call[24], s_arg[24];
static int s_calls, s_next;
static unsigned s_read;
static int s_kill;
static int s_trace;
static int s_prompts, s_skip;
static int s_btn, s_kind, s_shown, s_unseen;  // the prompt: its button, frames shown, reads since it was last offered

extern "C" void re4_scene_base() {}
extern "C" int re4_scene_testing() { return s_mode > 0; }

// act_btn.cpp move(): this prompt can be answered in this frame; hit: the game took the press
extern "C" void re4_scene_prompt(int btn, int kind, int hit)
{
    if (s_mode <= 0 || kind == ACT_TALK ||
        kind == ACT_SAVE) {  // the merchant and the typewriter are no part of a scene
        return;
    }
    static int checks;  // a thing to examine where a scene ends: three times, then walk on
    if ((kind == 1 || kind == ACT_OPERATION) && checks >= 3) {  // r310: the box to push
        return;
    }
    checks = hit ? (kind == 1 || kind == ACT_OPERATION ? checks + 1 : 0) : checks;
    if (hit) {
        glue_log("scene: prompt kind %d button %d TAKEN after %d frames\n", kind, btn, s_shown);
        return;
    }
    if (s_shown == 0 || btn != s_btn || kind != s_kind) {
        glue_log("scene: prompt kind %d button %d shown at read %u\n", kind, btn, s_read);
        s_shown = 0;
        s_prompts++;
    }
    s_btn = btn;
    s_kind = kind;
    s_shown++;
    s_unseen = 0;
}
static unsigned answer()
{
    static const unsigned key[17] = {0,    0x100, 0x100, 0x60, 0x300, 0x200, 0x400, 0x800, 0x10,
                                     0x40, 0x20,  0,     0,    0x200, 0x100, 0,     0};
    if (++s_unseen > 3) {
        if (s_shown) {
            glue_log("scene: prompt kind %d button %d gone after %d frames\n", s_kind, s_btn, s_shown);
        }
        s_shown = 0;
        return 0;
    }
    // r30d's two levers are pulled at "0" of a 3-2-1-0 count of 30 frames each, a person needs about 0.4 s for the
    // others
    if (s_mode == 2 || (s_skip && s_prompts == s_skip) ||
        s_shown < (pG->room_id == 0x30D && s_kind == ACT_OPERATION && s_btn == DISP_A_NORMAL ? 89 : 12)) {
        return 0;
    }
    // rapid presses at 7.5 a second, as a thumb does: the last knife prompt of r317 wants 17 in 3.4 s
    int t = s_btn == DISP_A_RAPID || s_btn == DISP_B_RAPID || s_btn == DISP_STICK_A
                ? s_read % 4 + (s_read % 4 > 1 ? 2 : 0)
                : s_read % 6;
    switch (s_btn) {
    case DISP_GACHA:
        if (s_kind == ACT_OPERATION) {  // the mirrors of r300: held to one side, then to the other, until the light
                                        // meets the door
            return s_read / 300 % 2 ? 0x80000 : 0x40000;
        }
        return (t < 3 ? 0x40000 : 0x80000) | (t < 3 ? 0x100 : 0);
    case DISP_ROTATE: {
        static const unsigned turn[4] = {0x10000, 0x80000, 0x20000, 0x40000};
        return turn[s_read / 3 % 4];
    }
    case DISP_STICK_A: return t < 3 ? 0x100 : 0;
    case DISP_STICK_UP: return 0x10000;
    }
    return t < 3 ? key[s_btn] : 0;
}
int sceAtFunc_item(SCE_AT_DATA *w, cModel *m);
// r30d: Leon at one lever, Ashley at the other, then the lever's own function
static void levers(void *f)
{
    Vec leon = {9758.0f, 0.0f, 22752.0f}, ashley = {9967.0f, 0.0f, 26640.0f};
    if (pSUB == 0) {
        SubCharInit(1, &ashley, 1.57f);
    }
    if (pG->room_id == 0x113) {  // the lift to the window: Ashley only has to be there
        SceSleep(30);
        ((void (*)())f)();
        return;
    }
    for (int i = 0; i < 20; i++) {
        pPL->setPos(&leon);
        if (pSUB) {
            pSUB->setPos(&ashley);
        }
        SceSleep(1);
    }
    glue_log("scene: levers, ashley %d, areas %08x\n", pSUB != 0, pG->Room_flg[2]);
    ((void (*)())f)();
}
// starter 1: picks up every enabled item of the room, one after the other, as the action button does
static void pick_up_all(void *)
{
    for (int no = 0; no < 256; no++) {
        SCE_AT_DATA *w = SceAtPtr(no);
        if (!w || w->id != SCEAT_ID_ITEM) {
            continue;
        }
        SCE_AT_DATA_ITEM *it = &((SCE_AT_ITEM *)w)->item;
        cModel *m = it->pModel;
        glue_log("scene: item area %02x id %02x x%d at %.0f %.0f %.0f enabled %d model %d shown %d free %u KB\n", no,
                 it->item_id, it->item_num, it->item_pos.x, it->item_pos.y, it->item_pos.z, w->be_flg & 1, m != 0,
                 m ? m->isTrans() : -1, sceKernelTotalFreeMemSize() >> 10);
        if (!(w->be_flg & 1)) {
            continue;
        }
        Vec p = it->item_pos;
        pPL->setPos(&p);
        SceSleep(20);
        sceAtFunc_item(w, pPL);
        SceSleep(1);
        glue_log("scene: item area %02x: %s\n", no, it->pModel ? "model shown for the look" : "NO MODEL");
        while (SceSys.m_item_get) {
            SceSleep(1);
        }
        SceSleep(10);
        glue_log("scene: item area %02x done, enabled %d, free %u KB\n", no, w->be_flg & 1,
                 sceKernelTotalFreeMemSize() >> 10);
    }
}
int sceAtFunc_door(SCE_AT_DATA *w, cModel *m);
extern "C" void re4_test_room(unsigned room, float x, float y, float z, float ry, unsigned rsf);
static struct {
    unsigned room;
    float at[4];
} s_room[24];
extern "C" int re4_test_keys(int door);
static int s_texts;
static int s_same;  // on the way through a door that leads into its own room
static int s_rooms, s_room_at, s_door, s_taking, s_try, s_locked, s_text;
static unsigned s_from, s_goal, s_door_since;
static SCE_AT_DATA *door_no(int k)
{
    for (int no = 0; no < 256; no++) {
        SCE_AT_DATA *w = SceAtPtr(no);
        if (w && w->id == SCEAT_ID_DOOR && k-- == 0) {
            return w;
        }
    }
    return 0;
}
static void door_back()
{
    s_taking = 0;
    re4_test_room(s_room[s_room_at].room, s_room[s_room_at].at[0], s_room[s_room_at].at[1], s_room[s_room_at].at[2],
                  s_room[s_room_at].at[3], 0);
}
// starter 2, r10b: into the boat by its own prompt, then to the area in the middle of the lake where the boss appears
static void lake(void *)
{
    cEm *boat = 0;
    for (int i = 0; i < (int)EmMgr.nArray && !boat; i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em != pPL && em->isAlive() && em->id == 0x0F) {
            boat = em;
        }
    }
    glue_log("scene: boat %d\n", boat != 0);
    for (int t = 0; boat && t < 900 && !StaFlagChk(pG, STA_PL_BOAT); t++) {
        if (t % 90 == 0) {  // from a new side
            float y = t / 90 * (float)(M_PI / 4);
            Vec p = {boat->pos.x - 2000.0f * sinf(y), boat->pos.y + 300.0f, boat->pos.z - 2000.0f * cosf(y)},
                a = {0.0f, y, 0.0f};
            pPL->setPos(&p);
            pPL->setAng(&a);
        }
        SceSleep(1);
    }
    glue_log("scene: aboard %d\n", StaFlagChk(pG, STA_PL_BOAT) != 0);
    SceSleep(240);
    for (int no = 0; no < 256; no++) {
        SCE_AT_DATA *w = SceAtPtr(no);
        if (w && w->id == SCEAT_ID_FLG) {
            glue_log("scene: flag area %02x on %d kind %d no %d act %d target %d trigger %d\n", no, w->be_flg & 1,
                     w->flg.flg_id, w->flg.flg_no, w->flg.flg_act, w->target_type, w->trg_type);
        }
        if (w && w->id == SCEAT_ID_FLG && w->flg.flg_id == 0 && w->flg.flg_no == 66) {
            AREA_HIT_DATA a;
            Vec c;
            sceAtGetArea(&a, w);
            AreaGetCenterPos(&c, &a);
            c.y = pPL->pos.y;
            glue_log("scene: lake area %02x at %.0f %.0f\n", no, c.x, c.z);
            if (pPL->m_pBoat) {
                pPL->m_pBoat->setPos(&c);
            }
            pPL->setPos(&c);
        }
    }
}
// starter 3: Leon at the point where the boulder starts to roll (r104, r106, r10a)
static void boulder(void *)
{
    EmiData *emi = pG->pEmi;
    for (int i = 0; emi && i < emi->n; i++) {
        if (emi->entry[i].type == 8) {
            Vec p = emi->entry[i].pos;
            glue_log("scene: boulder point %.0f %.0f %.0f\n", p.x, p.y, p.z);
            pPL->setPos(&p);
            return;
        }
    }
    glue_log("scene: NO boulder point\n");
}
// starter 4:AREA: Leon in the middle of this area, Ashley next to him where the room needs her: the room's own prompt
// or event starts 4:OFFSETxx with an offset arms area xx with that function first, as the room does when she arrives
// with Leon
static void into_area(void *arg)
{
    void *no = (void *)((unsigned)arg & 0xFF);
    SCE_AT_DATA *w = SceAtPtr((int)no);
    if (!w) {
        glue_log("scene: NO area %02x\n", (int)no);
        return;
    }
    AREA_HIT_DATA a;
    Vec c;
    sceAtGetArea(&a, w);
    AreaGetCenterPos(&c, &a);
    c.y = a.xz4.floor + 60.0f;
    if ((pG->room_id == 0x113 || pG->room_id == 0x20A) && pSUB == 0) {
        Vec her = {c.x + 700.0f, c.y, c.z};
        SubCharInit(1, &her, 0.0f);
        SceSleep(5);
        StaFlagOn(pG, STA_SUB_ASHLEY);
    }
    glue_log("scene: into area %02x type %d enabled %d at %.0f %.0f %.0f, ashley %d\n", (int)no, w->id, w->be_flg & 1,
             c.x, c.y, c.z, pSUB != 0);
    for (int i = 0; i < 256; i++) {
        SCE_AT_DATA *o = SceAtPtr(i);
        AREA_HIT_DATA b;
        if (o && (o->be_flg & 1) && (sceAtGetArea(&b, o), AreaHitCheck(&b, &c))) {
            glue_log("scene: area %02x is here too: type %d prompt %d slot %d hit %d dir %d..%d\n", i, o->id,
                     o->act_type, o->priority, o->hit_type, o->hit_dir_ang * 2, o->hit_open_ang * 2);
        }
    }
    if ((unsigned)arg >> 8) {
        SceAtDataSet_exec((int)no, 10, 0, (TaskFunc)((char *)re4_scene_base + ((unsigned)arg >> 8)), 0, 1);
    }
    if (w->hit_type & 2) {  // it asks for a direction
        Vec turn = {0.0f, w->hit_dir_ang * 2 * (float)(M_PI / 180), 0.0f};
        pPL->setAng(&turn);
    }
    pPL->setPos(&c);
    if (pSUB) {
        Vec her = {c.x + 700.0f, c.y, c.z};
        pSUB->setPos(&her);
    }
}
// starter 5: into the same room again, with Ashley when she is there: some rooms arm her events only on arrival
static void again(void *)
{
    glue_log("scene: r%03x again, ashley %d\n", pG->room_id, pSUB != 0);
    re4_test_room(pG->room_id, pPL->pos.x, pPL->pos.y, pPL->pos.z, pPL->ang.y, 0);
}
// starter 6:N: sets the room's flag N, for the scenes that show a failed prompt
static void room_flag(void *no)
{
    glue_log("scene: room flags %08x %08x %08x %08x\n", pG->Room_flg[0], pG->Room_flg[1], pG->Room_flg[2],
             pG->Room_flg[3]);
    for (int i = 0; i < 5; i++) {  // the flag areas clear theirs every frame
        pG->Room_flg[(unsigned)no >> 5] |= 0x80000000u >> ((unsigned)no & 31);
        SceSleep(1);
    }
}
// starter 12:N (hex): sets the story's flag N (SCF_...) with Ashley next to Leon; 5 then enters the room again as after
// that event
extern int re4_test_story;
static void story_flag(void *no)
{
    re4_test_story = (int)no;
    ScfFlagOn(pG, (int)no);
    if (pSUB == 0) {
        Vec her = {pPL->pos.x + 700.0f, pPL->pos.y, pPL->pos.z};
        SubCharInit(1, &her, 0.0f);
        SceSleep(5);
        StaFlagOn(pG, STA_SUB_ASHLEY);
    }
    glue_log("scene: story flag %d set, ashley %d\n", (int)no, pSUB != 0);
}
// starter 7:ITEM: five of this item
static void five_items(void *id)
{
    for (int i = 0; i < 5; i++) {
        ItemMgr.get((ITEM_ID)(int)id, 1);
    }
    glue_log("scene: item %02x: %d in the bag\n", (int)id, ItemMgr.num((ITEM_ID)(int)id));
}
// starter 8:N: from now on the N-th prompt is not answered (the scene of that failure)
static void skip_one(void *n)
{
    s_prompts = 0;
    s_skip = (int)n;
}
// starter A:1: START is pressed 2 s into every cutscene from now on (A:0 = no longer)
static int s_start;
static void skip_scenes(void *n)
{
    s_start = (int)n;
    SceExit();
}
// starter B:1: the results screen's "save?" is answered with Yes, then the save screen's questions too
static int s_save;
static void do_save(void *) { SceExit(); }
// starter C:1 (The Mercenaries, omake.txt): one second is left, then the results
static void time_up(void *)
{
    Cckpt.startCountDownTimer(0, 1, 0);
    SceExit();
}
// starter D:N: a real pistol shot at every hit target (id 0x4D: church bells, switches) from where Leon stands (N = 1)
// or from 3 m in front of the target (N = 2)
static void shoot_targets(void *near)
{
    if ((int)near == 3) {  // most enemies out first: a bell calls new ones
        for (int i = 0, n = 0; i < (int)EmMgr.getArrayNum(); i++) {
            cEm *em = EmMgr.fastAt(i);
            if (em->isAlive() && em->id >= 0x10 && em->id <= 0x2F && n++ < 8) {
                em->hp = 0;
                EmMgr.destroy(em);
            }
        }
        near = (void *)1;
    }
    for (int i = 0; i < (int)EmMgr.getArrayNum(); i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em->id != 0x4D || !em->isAlive()) {
            continue;
        }
        YARARE_INFO *y = &em->hitInfo;
        Vec o = {y->offset.x, y->offset.y + y->height * 0.5f, y->offset.z}, c, from = pPL->pos, to, hit, nrm;
        PSMTXMultVec(em->getPartsPtr(0)->mat, &o, &c);
        from.y += 1500.0f;
        if ((int)near == 2) {
            from.x = c.x + 2100.0f;
            from.y = c.y;
            from.z = c.z + 2100.0f;
        }
        to.x = c.x * 1.5f - from.x * 0.5f;
        to.y = c.y * 1.5f - from.y * 0.5f;
        to.z = c.z * 1.5f - from.z * 0.5f;
        u32 wall = EatMgr.hitCheck(&from, &c, &hit, &nrm, 0, 0x400000);
        TARGET_WK list[20];
        u32 attr, n = GetWepTargetList2(&from, &to, list, 1, &hit, &nrm, &attr, 2, 0);
        int before = SceCountEmAlive(0x10, 0x20);
        u32 shot = PlWepHitCheck2(pPL, &from, &to, 2, 0, 0.0f);
        int taken = em->dmg.m_Flag;
        SceSleep(5);
        glue_log("scene: target %d at %.0f %.0f %.0f box %.0f %.0f %.0f flag %x be %08x hp %d from %.0f %.0f %.0f: "
                 "wall %x (%.0f %.0f %.0f), %d in line, first %x, shot %d taken %x, ganados %d -> %d\n",
                 i, c.x, c.y, c.z, y->radius, y->height, y->extent, y->flag, em->be_flag, em->hp, from.x, from.y,
                 from.z, wall, hit.x, hit.y, hit.z, n, n ? list[0].pEm->id : 0, shot, taken, before,
                 SceCountEmAlive(0x10, 0x20));
    }
    SceExit();
}
// starter E:N: every N frames one line per living Ganado: list number, place, routine, distance to Leon
static void trace_on(void *n)
{
    s_trace = (int)n;
    SceExit();
}
extern "C" void *_ZTV5cEm10[];
static void trace()
{
    glue_log("trace: %u leon %.0f %.0f %.0f life %d kept %08x alive %d\n", pG->Frame_cnt, pPL->pos.x, pPL->pos.y,
             pPL->pos.z, pG->pl_life, *(u32 *)(RoomData.getRoomSavePtr(pG->room_id) + 4), SceCountEmAlive(0x10, 0x20));
    for (int i = 0; i < (int)EmMgr.getArrayNum(); i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em->isAlive() && em->id == 0x42 && em->r_no_1 == 9) {  // thrown dynamite
            glue_log("trace: %u stick %d at %.0f %.0f %.0f\n", pG->Frame_cnt, i, em->pos.x, em->pos.y, em->pos.z);
        }
        if (em->isAlive() && em->id >= 0x10 && em->id <= 0x3F) {
            f32 x = em->pos.x - pPL->pos.x, z = em->pos.z - pPL->pos.z;
            int ganado = *(void **)em == _ZTV5cEm10 + 2;  // by its class: id 0x18 is the Merchant (exception on the
                                                          // PSP); found: it has noticed Leon; fuse: its dynamite is lit
            glue_log("trace: %u em %02x at %.0f %.0f %.0f r %x %x %x hp %d dis %.0f ch %d found %d fuse %d\n",
                     pG->Frame_cnt, em->emset_no, em->pos.x, em->pos.y, em->pos.z, em->r_no_0, em->r_no_1, em->r_no_2,
                     em->hp, sqrtf(x * x + z * z), em->Character, ganado && ((cEm10 *)em)->ckFindPL(),
                     ganado && ((cEm10 *)em)->ckBombFire());
        }
    }
}
// starter 10:N: the Media Engine to the firmware and back N times, as every movie does once
extern "C" int me_mode;
extern "C" void me_request_firmware(int on);
extern "C" int me_firmware_ready(void);
extern "C" void glue_log_flush(void);
static void swap_me(void *n)
{
    int bad = 0;
    for (int i = 0; i < (int)n; i++) {
        int t = 0;
        for (me_request_firmware(1); !me_firmware_ready() && t < 150; t++) {
            SceSleep(1);
        }
        bad += me_firmware_ready() <= 0;
        t = 0;
        for (me_request_firmware(0); me_mode != 1 && t < 150; t++) {
            SceSleep(1);
        }
        bad += me_mode != 1;
        if (i % 10 == 9) {
            glue_log("scene: ME swap %d, bad %d\n", i + 1, bad);
            glue_log_flush();
        }
    }
    SceExit();
}
// starter 11:N: after N frames the player is put into every flag area (type 4) of the room, one by one: flags, scenery
// drawn, enemies alive
static void area_flags(void *wait)
{
    SceSleep((int)wait);
    for (int no = 0; no < 256; no++) {
        SCE_AT_DATA *w = SceAtPtr(no);
        if (!w || !(w->be_flg & 1) || w->id != 4) {
            continue;
        }
        AREA_HIT_DATA a;
        Vec c;
        sceAtGetArea(&a, w);
        AreaGetCenterPos(&c, &a);
        c.y = a.xz4.floor + 60.0f;
        for (int i = 0; i < 30; i++) {
            pPL->setPos(&c);
            SceSleep(1);
        }
        int shown = 0, all = SmdGetObjNum();
        for (int k = 0; k < all; k++) {
            if (cObj *o = SmdGetObjPtr(k)) {
                shown += (o->be_flag & 3) == 3;  // empty slots: an exception on the PSP, not in PPSSPP
            }
        }
        glue_log("scene: area flag %02x at %.0f %.0f %.0f flags %08x %08x: %d of %d drawn, enemies %d\n", no, c.x, c.y,
                 c.z, pG->Room_flg[2], pG->Room_flg[3], shown, all, SceCountEmAlive(0x10, 0x20));
    }
    SceExit();
}
// starter F: breaks every lantern and torch (cEm 0x47); the lights near each before and 3 s after
static void lights_at(const char *when, int no, const Vec *p)
{
    extern int LightFlicker(const Vec *);
    int sum = 0;
    for (int i = 0; i < 8; i++, SceSleep(1)) {
        sum += LightFlicker(p);
    }
    glue_log("scene: torch %d %s: flicker %d\n", no, when, sum);
    for (int i = 0; i < (int)LightMgr.getArrayNum(); i++) {
        cLight *l = LightMgr.fastAt(i);
        f32 x = l->World.x - p->x, y = l->World.y - p->y, z = l->World.z - p->z, d = sqrtf(x * x + y * y + z * z);
        if (l->isAlive() && d < 2500.0f) {
            glue_log("scene: torch %d %s: light %d be %x id %x parent %d kind %d %s at %.0f away radius %.0f col %d %d "
                     "%d %d\n",
                     no, when, i, l->be_flag, l->Id, l->ParentType, l->Kind, LightMgr.checkKind(l->Kind) ? "on" : "off",
                     d, l->Radius, l->DispCol.r, l->DispCol.g, l->DispCol.b, l->DispCol.a);
        }
    }
}
static void break_torches(void *)
{
    int n = 0;
    for (int i = 0; i < (int)EmMgr.getArrayNum(); i++) {
        cEm *em = EmMgr.fastAt(i);
        if (!em->isAlive() || em->id != 0x47) {
            continue;
        }
        Vec p = em->pos, at = {p.x, pPL->pos.y, p.z + 1500.0f};
        glue_log("scene: torch %d type %d hp %d at %.0f %.0f %.0f\n", n, em->type, em->hp, p.x, p.y, p.z);
        lights_at("before", n, &p);
        ((cEmTorch *)em)->setBreak();
        SceSleep(90);
        glue_log("scene: torch %d now %.0f %.0f %.0f r %d %d %d\n", n, em->pos.x, em->pos.y, em->pos.z, em->r_no_0,
                 em->r_no_1, em->r_no_2);
        lights_at("after", n, &p);
        n++;
    }
    SceExit();
}
// mode "hits [WEAPON [1]]" (1: one thing of each kind only, Leon in front of it where a player can stand, pictures 3,
// 9, 18 and 40 frames after the shot; 2: only what is within 4 m of Leon, same; 3: the grenade lies on the floor 2.5 m
// away) (hex, default 2 = pistol): in every room the script enters, a real shot (or, for 13, a grenade's blast) at
// every breakable thing and trap; one line each with the damage taken, its state and the effects that started
static u32 s_hit_wep, s_hit_shots;
// a place where a player can stand and see c: a floor below it, no wall between them, room behind him for the camera
static int stand_before(Vec *c, Vec *p, Vec *a)
{
    for (int i = 0; i < 32; i++) {
        float dir = (i & 15) * 0.3927f, x = sinf(dir), z = cosf(dir), d = i < 16 ? 2200.0f : 1500.0f;
        Vec top = {c->x + x * d, c->y + 300.0f, c->z + z * d};
        float floor = SatMgr.getFloor(&top, 0, 600.0f, 100000.0f, 0);
        if (!(floor < c->y + 200.0f && floor > c->y - 3500.0f)) {
            continue;
        }
        Vec eye = {top.x, floor + 1300.0f, top.z}, knee = {top.x, floor + 500.0f, top.z};
        Vec near = {c->x + x * 400.0f, c->y, c->z + z * 400.0f}, low = {near.x, floor + 500.0f, near.z},
            back = {eye.x + x * 1300.0f, eye.y, eye.z + z * 1300.0f};
        Vec left = {knee.x + z * 450.0f, knee.y, knee.z - x * 450.0f},
            right = {knee.x - z * 450.0f, knee.y, knee.z + x * 450.0f};
        if (EatMgr.lineBlocked(&eye, &near, 0, 0x400000) || SatMgr.lineBlocked(&knee, &low, 0, 0) ||
            SatMgr.lineBlocked(&eye, &back, 0, 0) || EatMgr.lineBlocked(&eye, &back, 0, 0x400000) ||
            SatMgr.lineBlocked(&left, &right, 0, 0)) {
            continue;
        }
        *p = knee;
        p->y = floor;
        a->x = a->z = 0.0f;
        a->y = atan2f(-x, -z);
        return 1;
    }
    return 0;
}
static void hit_things(void *)
{
    int seen = 0, broken = 0;
    const int blast = s_hit_wep == 0x13;
    for (int i = 0; i < (int)EmMgr.getArrayNum(); i++) {
        cEm *em = EmMgr.fastAt(i);
        if (!em->isAlive() || em->id == 0x4C || !(em->id == 0x2A || (em->id >= 0x40 && em->id <= 0x51)) ||
            em->hp <= 0) {
            continue;
        }
        static u32 kinds[0x52];
        if (s_hit_shots == 1 && (kinds[em->id] >> em->type & 1)) {
            continue;
        }
        if (s_hit_shots == 2 && PSVECSquareDistance(&em->pos, &pPL->pos) > 16.0e6f) {
            continue;
        }
        kinds[em->id] |= 1u << em->type;
        int hp = em->hp, id = em->id, boxes = 0, reached = 0, shots = 0, before = g_pEspSys->ActiveEspNum,
            most = before;
        u32 guid = em->guid, first = 0;
        Vec at = em->pos;
        for (YARARE_INFO *y = &em->hitInfo; y; y = y->pList) {
            boxes += (y->flag & YAT_FLAG_ON) != 0;
        }
        YARARE_INFO *y = &em->hitInfo;
        for (; shots < (id == 0x41 || id == 0x50                    ? 24
                        : s_hit_shots || em->hp == hp && shots >= 4 ? 4
                                                                    : 12) &&
               em->isAlive() && em->guid == guid && em->hp > 0;
             shots++) {
            if (id == 0x41 || id == 0x50) {  // panel by panel, three shots each
                int want = shots / 3 % 8;
                for (y = &em->hitInfo; y && (want || !(y->flag & YAT_FLAG_ON) || !y->parts_no); y = y->pList) {
                    want -= (y->flag & YAT_FLAG_ON) && y->parts_no;
                }
                if (!y) {
                    break;
                }
            }
            Vec o = {y->offset.x, y->offset.y + y->height * 0.5f, y->offset.z}, c, from;
            PSMTXMultVec(y->parts_no ? em->getPartsPtr(y->parts_no - 1)->mat : em->mat, &o, &c);
            for (int k = reached ? reached - 1 : 0, had = reached; k < (had ? had : 8) && (had || !reached); k++) {
                from = c;
                from.x += (s_hit_shots == 3 ? 2500.0f : blast ? 900.0f : 1500.0f) * sinf(k * 0.7854f);
                from.z += (s_hit_shots == 3 ? 2500.0f : blast ? 900.0f : 1500.0f) * cosf(k * 0.7854f);
                if (s_hit_shots == 3) {
                    from.y = SatMgr.getFloor(&from, 0, 600.0f, 100000.0f, 0) + 60.0f;
                }
                if (!EatMgr.lineBlocked(&from, &c, 0, 0x400000)) {
                    reached = k + 1;
                }
            }
            if (!reached) {
                break;
            }
            if ((s_hit_shots == 1 || s_hit_shots == 2) && shots == 0) {
                Vec p, a;
                if (!stand_before(&c, &p, &a)) {
                    glue_log("hits: id %02x type %d at %.0f %.0f %.0f: no free place to stand, no pictures\n", id,
                             em->type, at.x, at.y, at.z);
                    break;
                }
                pPL->setPos(&p);
                pPL->setAng(&a);
                SceSleep(45);
                glue_log("hits: Leon at %.0f %.0f %.0f, wanted %.0f %.0f %.0f\n", pPL->pos.x, pPL->pos.y, pPL->pos.z,
                         p.x, p.y, p.z);
            }
            if (s_hit_shots && shots == 0) {
                glue_shot_req = s_read + 1;
                SceSleep(5);
            }
            Vec to = {c.x * 2.0f - from.x, c.y * 2.0f - from.y, c.z * 2.0f - from.z};
            PlWepHitCheck2(blast ? 0 : pPL, &from, blast ? &from : &to, s_hit_wep, 0, 6000.0f);
            first |= em->dmg.m_Flag;
            if (id == 0x41 && s_hit_shots) {
                glue_log("hits: shot %d at part %d: flag %x, hit part %d\n", shots, y->parts_no, em->dmg.m_Flag,
                         em->dmg.m_Flag ? em->dmg.m_pDamageYarare->parts_no : -1);
            }
            for (int k = 0; k < (s_hit_shots ? 45 : 11); k++) {
                if (s_hit_shots && (k == 2 || k == 8 || k == 17 || k == 39) && shots < 10) {
                    glue_shot_req = s_read + 1;
                }
                SceSleep(1);
                most = (int)g_pEspSys->ActiveEspNum > most ? g_pEspSys->ActiveEspNum : most;
            }
        }
        int left = 0;
        for (y = &em->hitInfo; y; y = y->pList) {
            left += (y->flag & YAT_FLAG_ON) != 0;
        }
        int gone = !em->isAlive() || em->guid != guid;
        seen++;
        broken += gone || em->hp <= 0;
        glue_log("hits: r%03x id %02x type %d at %.0f %.0f %.0f boxes %d side %d shots %d taken %x hp %d -> %d state "
                 "%d %d drawn %d effects %d -> %d, boxes left %d%s\n",
                 pG->room_id, id, em->type, at.x, at.y, at.z, boxes, reached, shots, first, hp, gone ? -1 : em->hp,
                 em->r_no_0, em->r_no_1, em->be_flag >> 1 & 1, before, most, left,
                 gone || em->hp <= 0 ? "" : " NOT BROKEN");
        if (id == 0x47) {
            int e = EMTORCH_WK((cEmTorch *)em)->Eff_id, n[4];
            for (int k = 0; k < 4; k++) {
                cEspSeqHead *h = e == 0xFF ? 0 : EspGetEstAddr(e, k, 1);
                n[k] = h ? h->num : -1;
            }
            glue_log("hits: torch effect set %02x: flame %d hit %d break %d blown up %d\n", e, n[0], n[1], n[2], n[3]);
        }
    }
    glue_log("hits: r%03x done, %d of %d broken\n", pG->room_id, broken, seen);
    SceExit();
}
static void hide_enemy(void *);
static TaskFunc starter()
{
    return s_call[s_next] == 1    ? pick_up_all
           : s_call[s_next] == 2  ? lake
           : s_call[s_next] == 3  ? boulder
           : s_call[s_next] == 4  ? into_area
           : s_call[s_next] == 5  ? again
           : s_call[s_next] == 6  ? room_flag
           : s_call[s_next] == 7  ? five_items
           : s_call[s_next] == 8  ? skip_one
           : s_call[s_next] == 9  ? hide_enemy
           : s_call[s_next] == 10 ? skip_scenes
           : s_call[s_next] == 11 ? do_save
           : s_call[s_next] == 12 ? time_up
           : s_call[s_next] == 13 ? shoot_targets
           : s_call[s_next] == 14 ? trace_on
           : s_call[s_next] == 15 ? break_torches
           : s_call[s_next] == 16 ? swap_me
           : s_call[s_next] == 17 ? area_flags
           : s_call[s_next] == 18 ? story_flag
                                  : (TaskFunc)((char *)re4_scene_base + (int)s_call[s_next]);
}
static void state(const char *what);
// Leon has control: the next door, or the next room. keys to press
static unsigned door_step(int calm)
{
    if (s_room_at >= s_rooms) {
        glue_log("scene: doors done\n");
        glue_quit_frame = 1;
        return 0;
    }
    if (!s_taking) {
        if (!calm) {
            return 0;
        }
        if (pG->room_id != s_room[s_room_at].room) {
            door_back();
            return 0;
        }
        SCE_AT_DATA *w = door_no(s_door);
        if (!w) {
            glue_log("scene: r%03x has %d doors\n", pG->room_id, s_door);
            s_room_at++;
            s_door = 0;
            return 0;
        }
        if (re4_test_keys(-1) && !re4_test_keys(w->no)) {
            s_door++;
            return 0;
        }
        s_from = pG->room_id;
        s_goal = w->door.next_stage_no << 8 | w->door.next_room_no;
        s_locked = w->door.key_id && !FlagChk(pG->Key_flg, w->door.key_flg);
        glue_log("scene: door r%03x no %02x to r%03x enabled %d trigger %x hit %x target %x key %d%s\n", s_from, w->no,
                 s_goal, w->be_flg & 1, w->trg_type, w->hit_type, w->target_type, w->door.key_id,
                 s_locked ? " LOCKED" : "");
        if (!re4_test_keys(-1)) {
            w->be_flg |= 1;  // closed by the story so far: opened here
        }
        ScfFlagOn(pG, SCF_NO_ASHLEY_DIST_CK);
        s_taking = 1;
        s_try = 0;
        s_text = s_texts = 0;
        s_door_since = 0;
    }
    SCE_AT_DATA *w = door_no(s_door);
    if (!w) {
        return 0;
    }
    if (s_text) {  // it answered with a text: shut by a key or by the story so far
        glue_log("scene: door r%03x no %02x answers with a text, %s\n", s_from, w->no,
                 s_locked ? "unlocking" : "forcing");
        s_text = 0;
        if (re4_test_keys(-1)) {  // the story's way: the key is in the bag, A in the item screen uses it
            glue_log("scene: door flags %08x\n", pG->Key_flg[0]);
            if (++s_texts < 4) {
                s_try = 0;
                s_door_since = 0;
                return 0;
            }
            glue_log("scene: DOOR SHUT r%03x no %02x to r%03x: four texts, no way through\n", s_from, w->no, s_goal);
            glue_shot_req = s_read;
            s_door++;
            s_taking = 0;
            return 0;
        }
        if (!s_locked) {
            glue_log("scene: door %02x forced: %d\n", w->no, sceAtFunc_door(w, pPL));
            return 0;
        }
        FlagOn(pG->Key_flg, w->door.key_flg);
        s_locked = 0;
        s_try = 0;
        s_door_since = 0;
    }
    if (s_door_since++ % 40 == 0) {
        if (s_try >= 18) {
            glue_log("scene: DOOR FAILED r%03x no %02x to r%03x: does not open\n", s_from, w->no, s_goal);
            glue_shot_req = s_read;
            s_door++;
            s_taking = 0;
            return 0;
        }
        AREA_HIT_DATA a;
        sceAtGetArea(&a, w);
        Vec c;
        AreaGetCenterPos(&c, &a);
        c.y = a.xz4.floor + 60.0f;
        float yaw = (float)(w->hit_dir_ang * 2) * (M_PI / 180.0f) + (float)(s_try / 2) * (M_PI / 4.0f);
        if (s_try & 1) {
            c.x -= 500.0f * sinf(yaw);
            c.z -= 500.0f * cosf(yaw);
        }
        Vec r = {0.0f, yaw, 0.0f};
        pPL->setPos(&c);
        pPL->setAng(&r);
        s_try++;
    }
    return s_door_since % 40 > 12 && s_door_since % 40 < 17 ? 0x100 : 0;
}
// every pushable piece of furniture (cEm 0x45), from its four sides: A held for 4 s, the camera logged
static unsigned push_step()
{
    static int n, at;
    int k = n / 4, side = n % 4;
    cEm *t = 0;
    for (int i = 0; i < (int)EmMgr.nArray && !t; i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em->isAlive() && em->id == 0x45 && em->type != 4 && em->hp > 0 && k-- == 0) {
            t = em;
        }
    }
    if (!t) {
        glue_log("scene: push done, %d pieces\n", n / 4);
        glue_quit_frame = 1;
        return 0;
    }
    if (at == 0) {
        float yaw = t->ang.y + side * (float)(M_PI / 2),
              d = (side & 1 ? t->atari.m_radius : t->atari.m_radius2) + 380.0f;
        Vec p = {t->pos.x - d * sinf(yaw), t->pos.y, t->pos.z - d * cosf(yaw)}, a = {0.0f, yaw, 0.0f};
        pPL->setPos(&p);
        pPL->setAng(&a);
        glue_log("scene: push piece %d type %d side %d at %.0f %.0f %.0f size %.0f %.0f\n", n / 4, t->type, side,
                 t->pos.x, t->pos.y, t->pos.z, t->atari.m_radius, t->atari.m_radius2);
    }
    if (at > 20 && at < 180 && at % 2 == 0) {
        glue_log("scene: push %d r1 %d r2 %x piece %.0f %.0f leon %.0f %.0f cam %.0f %.0f %.0f look %.0f %.0f %.0f\n",
                 at, pPL->r_no_1, pPL->r_no_2, t->pos.x, t->pos.z, pPL->pos.x, pPL->pos.z,
                 CamCtrl.camera.param.Campos.x, CamCtrl.camera.param.Campos.y, CamCtrl.camera.param.Campos.z,
                 CamCtrl.camera.param.Target.x, CamCtrl.camera.param.Target.y, CamCtrl.camera.param.Target.z);
    }
    if (at == 90 || at == 140) {
        glue_shot_req = s_read;
    }
    int hold = at > 20 && at < 150;
    if (at == 50 && pPL->r_no_1 != 9) {
        at = 199;  // a wall or another piece is in the way
    }
    if (++at == 200) {
        at = 0;
        n++;
    }
    return hold ? 0x100 : 0;
}
// every box, barrel and nest (cEm 0x43): a pistol hit, then what it held is picked up where it lies
extern "C++" SCE_AT_DATA *sceAtSetOtStart();
extern "C++" SCE_AT_DATA *sceAtGetOtAddr(SCE_AT_DATA *p);
static unsigned break_step()
{
    static int at, broken, held, got, no;
    static SCE_AT_ITEM *item;
    static u16 was;
    if (at == 0) {
        cEm *t = 0;
        for (int i = 0; i < (int)EmMgr.nArray && !t; i++) {
            cEm *em = EmMgr.fastAt(i);
            if (em->isAlive() && em->id == 0x43 && em->hp > 0) {
                t = em;
            }
        }
        if (!t) {
            glue_log("scene: break done, %d broken, %d held something, %d picked up\n", broken, held, got);
            glue_quit_frame = 1;
            return 0;
        }
        broken++;
        no = EMBOX_WK((cEmBox *)t)->Etc_no;
        item = 0;
        for (SCE_AT_DATA *w = sceAtSetOtStart(); (w = sceAtGetOtAddr(w)) != 0;) {
            if (w->id == SCEAT_ID_ITEM && w->waiting_type == 2 && w->waiting_no == no) {
                item = (SCE_AT_ITEM *)w;
            }
        }
        glue_log("scene: break type %d slot %d at %.0f %.0f %.0f holds %x\n", t->type, no, t->pos.x, t->pos.y, t->pos.z,
                 item ? item->item.item_id : 0);
        t->dmg.m_Flag = 1;
        t->dmg.m_Wep = 1;
        held += item != 0;
    }
    if (item && at == 90) {
        Vec *q = item->item.pModel ? &item->item.pModel->pos : &item->item.item_pos;  // the model falls to the ground
        glue_log("scene: item %x on %d at %.0f %.0f %.0f\n", item->item.item_id, item->be_flg & 1, q->x, q->y, q->z);
        Vec p = {q->x, q->y + 10.0f, q->z - 500.0f}, a = {0.0f, 0.0f, 0.0f};
        pPL->setPos(&p);
        pPL->setAng(&a);
        glue_shot_req = s_read + 12;
    }
    if (item && at > 90 && !(item->be_flg & 1)) {
        glue_log("scene: item PICKED UP after %d\n", at - 90);
        got++;
        item = 0;
        at = 91;
    }
    if (++at > (item ? 330 : at > 90 ? 190 : 92)) {
        if (item) {
            glue_log("scene: item NOT picked up, leon %.0f %.0f %.0f\n", pPL->pos.x, pPL->pos.y, pPL->pos.z);
        }
        at = 0;
    }
    return at > 110 && at % 20 < 4 ? 0x100 : 0;
}
static unsigned s_fight, s_fight_reads;
static int scene_running(char *name);
// 9: every living enemy of the fight's kind reports "hidden" (Krauser em39: Be_flg 0x400, ends his second battle)
static void hide_enemy(void *)
{
    for (int i = 0; i < (int)EmMgr.nArray; i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em != pPL && em->isAlive() && em->id == s_fight && s_fight == 0x39) {
            *(u32 *)((u8 *)em + 0x3E0) |= 0x400;
            glue_log("scene: enemy 39 hidden\n");
        }
    }
    SceExit();
}
// near the nearest living enemy of that kind (ahead, then to its sides), 12 s each so that it can attack; the starters
// run first
static unsigned fight_step()
{
    static unsigned began, at, gone;
    if (began && s_read - began > s_fight_reads) {
        glue_log("scene: fight over\n");
        glue_quit_frame = 1;
        return 0;
    }
    if (s_read < at) {
        return 0;
    }
    if (s_next < s_calls) {
        static unsigned busy;
        char name[32] = "";
        if (scene_running(name)) {
            busy = s_read;
        }
        if (s_next && s_read - busy < 240) {  // the scene before ends in steps (movie, item, camera cut)
            return 0;
        }
        glue_log("scene: fight starter %d\n", s_next);
        SceExec(0x12, starter(), (void *)s_arg[s_next], 0, 0, 0);
        s_next++;
        at = s_read + 150;
        return 0;
    }
    at = s_read + 360;
    cEm *best = 0;
    float bd = 1e30f;
    for (int i = 0; i < (int)EmMgr.nArray; i++) {
        cEm *em = EmMgr.fastAt(i);
        if (em == pPL || !em->isAlive() || em->id != s_fight || em->hp <= 0) {
            continue;
        }
        float dx = em->pos.x - pPL->pos.x, dz = em->pos.z - pPL->pos.z, d = dx * dx + dz * dz;
        if (d < bd) {
            bd = d;
            best = em;
        }
    }
    if (!best) {
        if (gone++ % 10 == 0) {
            glue_log("scene: no enemy %02x in r%03x at read %u\n", s_fight, pG->room_id, s_read);
        }
        return 0;
    }
    if (began == 0) {
        began = s_read;  // the events before the fight do not count
    }
    static const float far_[4] = {1800.0f, 3500.0f, 6000.0f, 2500.0f};
    static int turn;
    static const float side[3] = {0.0f, 1.05f, -1.05f};
    float d = far_[turn % 4], y = best->ang.y + side[turn % 3];
    turn++;
    Vec p = {best->pos.x + d * sinf(y), best->pos.y + 100.0f, best->pos.z + d * cosf(y)},
        a = {0.0f, y + (float)M_PI, 0.0f};
    static Vec home;
    if (turn == 1) {
        home = pPL->pos;
    }
    if (fabsf(p.y - home.y) > 3000.0f) {
        p.y = home.y;  // it hangs from the ceiling
    }
    if (s_fight == 0x38) {  // Salazar: his tentacles strike at the two sides of the arena
        p = home;
        p.x = turn & 1 ? -4500.0f : 4500.0f;
        a.y = atan2f(best->pos.x - p.x, best->pos.z - p.z);
    }
    glue_log("scene: in front of enemy %02x type %d hp %d at %.0f %.0f %.0f, was %.0f away, rno %d %d\n", s_fight,
             best->type, best->hp, best->pos.x, best->pos.y, best->pos.z, sqrtf(bd), best->r_no_0, best->r_no_1);
    pPL->setPos(&p);
    pPL->setAng(&a);
    return 0;
}
static void door_arrived(const char *control)
{
    glue_log("scene: %s r%03x door %d to r%03x: arrived in r%03x, %s\n",
             pG->room_id == s_goal && !strcmp(control, "control ok") ? "DOOR OK" : "DOOR FAILED", s_from, s_door,
             s_goal, pG->room_id, control);
    s_door++;
    s_taking = s_same = 0;
}
static int scene_running(char *name)
{
    if (s_btn && s_unseen <= 3 && s_shown > 0) {
        return 1;
    }
    strncpy(name, EvtMgr.GetNowExeEvtNamePtr(), 31);
    return StaFlagChk(pG, STA_EVENT_SYSYTEM) || SpfFlagChk(pG, SPF_PL) || SpfFlagChk(pG, SPF_KEY) ||
           SceSys.m_item_get || StaFlagChk(pG, STA_DIEDEMO);
}
static void state(const char *what)
{
    glue_log(
        "scene: %s r%03x read %u pos %.0f %.0f %.0f stop %08x status %08x rno %d %d life %d free %u KB largest %u KB\n",
        what, pG->room_id, s_read, pPL->pos.x, pPL->pos.y, pPL->pos.z, pG->Stop_flg, pG->Status_flg[0], pG->Rno0,
        pG->Rno1, (int)(s16)pG->pl_life, (unsigned)sceKernelTotalFreeMemSize() >> 10,
        (unsigned)sceKernelMaxFreeMemSize() >> 10);
}
// a stray write once turned the texture count of Leon's body from 8 into 10 (r120, PSP crash 2026-12-23)
static inline int in_ram(const void *p) { return ((u32)p & 3) == 0 && (u32)p >= 0x08800000 && (u32)p < 0x0C000000; }
static void check_tpl(unsigned read_no)
{
    if (pG->Rno0 !=
        3) {  // the models of the last room are freed, their lists may be anything (crashed the PSP itself, 2026-12-23)
        return;
    }
    static int said;
    for (int i = -1; i < (int)EmMgr.nArray && said < 20; i++) {
        cEm *em = i < 0 ? (cEm *)pPL : EmMgr.fastAt(i);
        if (!in_ram(em) || (i >= 0 && !em->isAlive())) {
            continue;
        }
        int k = 0;
        for (cModelInfo *m = em->pModelInfo; in_ram(m) && k < 40; m = m->pList, k++) {
            const u32 *t = (const u32 *)m->tpl_addr;
            if (in_ram(t) && t[0] == 0x0020af30 && in_ram((const void *)t[2])) {
                u32 first = *(const u32 *)t[2];
                if (first > t[2] && first - t[2] < 0x1000 && t[1] != (first - t[2]) / 8) {
                    said++;
                    glue_log("scene: TPL BROKEN %p count %u, room for %u, em %d id %x model %d, r%03x read %u\n", t,
                             t[1], (first - t[2]) / 8, i, em->id, k, pG->room_id, read_no);
                }
            }
        }
    }
}
extern "C" unsigned re4_scene_test(unsigned read_no)
{
    if (s_mode > 0 && pPL) {
        check_tpl(read_no);
        if (s_trace && read_no % s_trace == 0) {
            trace();
        }
    }
    static int quiet, push, was, tries, dead;
    static unsigned room, since;
    static Vec from;
    static char name[32], last[32];
    if (s_mode < 0) {
        static char text[1600];
        s_mode = 0;
        if (glue_switch_text("scenetest.txt", text, sizeof text)) {
            char *p = text;
            s_mode = !strncmp(p, "fail", 4)    ? 2
                     : !strncmp(p, "only", 4)  ? 3
                     : !strncmp(p, "doors", 5) ? 4
                     : !strncmp(p, "fight", 5) ? 5
                     : !strncmp(p, "push", 4)  ? 6
                     : !strncmp(p, "break", 5) ? 7
                     : !strncmp(p, "hits", 4)  ? 8
                                               : 1;
            s_kill = !strncmp(p, "kill", 4);
            while (*p && *p != ' ' && *p != '\n') {
                p++;
            }
            if (s_mode == 8) {
                s_start = 1;
                s_hit_wep = strtoul(p, &p, 16);
                s_hit_wep = s_hit_wep ? s_hit_wep : 2;
                s_hit_shots = strtoul(p, &p, 16);
            }
            if (s_mode == 5) {
                s_fight = strtoul(p, &p, 16);
                s_fight_reads = strtoul(p, &p, 10);
            }
            while (s_mode == 4 && s_rooms < 24) {
                char *q;
                s_room[s_rooms].room = strtoul(p, &q, 16);
                if (q == p) {
                    break;
                }
                for (int i = 0; i < 4; i++) {
                    s_room[s_rooms].at[i] = (float)strtod(q + 1, &q);
                }
                s_rooms++;
                p = q;
            }
            while (s_mode != 4 && s_calls < 24) {
                char *q;
                unsigned v = strtoul(p, &q, 16);
                if (q == p) {
                    break;
                }
                p = q;
                s_arg[s_calls] = *p == ':' ? strtoul(p + 1, &p, 16) : 0;
                s_call[s_calls++] = v;
                if (v == 11) {
                    s_save = s_arg[s_calls - 1];
                }
                if (v == 14 && s_mode == 3) {  // "only E:N" starts nothing: the trace alone
                    s_trace = s_arg[s_calls - 1];
                }
                if (v == 10) {  // also for the scenes a room starts by itself
                    s_start = s_arg[s_calls - 1];
                }
            }
            glue_log("scene: test mode %d, %d starters\n", s_mode, s_calls);
        }
    }
    s_read = read_no;
    if (s_mode == 0 || pPL == 0 || pG->room_id == 0x120 || read_no < 360) {
        return 0;
    }
    if (room != pG->room_id) {
        room = pG->room_id;
        quiet = push = tries = 0;
        state("room");
        since = read_no;
    }
    unsigned keys = answer();
    if (s_mode >= 4) {
        pG->pl_life = pG->pl_life_max;
    }
    if (s_mode == 8) {
        static unsigned in;
        static int calm;
        char scene[64];
        if (in != pG->room_id ||
            pG->Rno0 == 4) {  // each time it enters a room, once Leon has control (START skips the scene before)
            in = pG->room_id;
            calm = 0;
        }
        int free = pG->Rno0 == 3 && !scene_running(scene) && !StaFlagChk(pG, STA_EVENT_SYSYTEM) &&
                   !SpfFlagChk(pG, SPF_PL) && !SpfFlagChk(pG, SPF_KEY);
        if (calm <= 60 && (calm = free ? calm + 1 : 0) > 60) {
            SceExec(0x12, hit_things, 0, 0, 2, 0);
        }
        if (calm > 60) {
            return 0;
        }
    }
    if (s_mode == 3) {
        return keys;
    }
    if ((s16)pG->pl_life <= 0) {
        if (dead++ == 0) {
            state("PLAYER DEAD");
        }
        if (dead == 900) {
            state("dead for 30 s, leaving");
            glue_shot_req = read_no;
        }
        if (dead == 910) {
            glue_quit_frame = 1;
        }
        return dead > 240 && dead % 40 < 4 ? 0x100 : 0;  // continue
    }
    if (dead) {
        state("alive again after death");
        dead = 0;
    }
    static unsigned open;
    if (StaFlagChk(
            pG, STA_SUB_SCRN)) {  // the item screen (a door asked for its key): A; the room's areas are not there now
        if (open++ == 0) {
            state("item screen open");
        }
        if (open == 60 || open == 200) {
            glue_shot_req = read_no;
        }
        since = read_no;
        return open > 40 && open % 30 < 4 ? (open < 400 ? 0x100 : 0x200) : 0;
    }
    if (open) {
        state("item screen closed");
        open = 0;
    }
    static int over;
    int now = StaFlagChk(pG, STA_DIEDEMO) ? 1 : 0;
    if (now != over) {
        over = now;
        state(over ? "GAME OVER shown" : "game over left");
    }
    static int push_calm;
    if (pPL->r_no_1 != 9 && (StaFlagChk(pG, STA_EVENT_SYSYTEM) || SpfFlagChk(pG, SPF_PL) || SpfFlagChk(pG, SPF_KEY))) {
        push_calm = 0;  // a cutscene first
    }
    if ((s_mode == 6 || s_mode == 7) &&
        (push_calm > 60 || (push_calm = pG->Rno0 == 3 && !scene_running(name) ? push_calm + 1 : 0) > 60)) {
        return s_mode == 7 ? break_step() : push_step();  // it holds A itself
    }
    int run = scene_running(name);
    if (strcmp(name, last)) {
        strcpy(last, name);
        glue_log("scene: event '%s' at read %u\n", name, read_no);
        since = read_no;
    }
    if (run != was) {
        was = run;
        state(run ? "starts" : "ends");
        since = read_no;
        quiet = push = tries = 0;
        if (!run) {
            glue_shot_req = 0;
        }
    }
    if (s_taking && s_goal == s_from && pG->Rno0 == 4) {
        s_same = 1;
    }
    if (s_start && run && name[0] && read_no - since >= 60 && read_no - since < 64) {
        if (read_no - since == 60) {
            glue_log("scene: START in '%s' at read %u\n", name, read_no);
        }
        return 0x1000;
    }
    if (run || pG->Rno0 != 3) {
        // no movie, no prompt, still no control: the radio, the game over screen or a text waits for a button
        if (!name[0] || StaFlagChk(pG, STA_DIEDEMO) || !EvtMgr.IsAliveEvt(name, 0, 0)) {
            if (read_no - since == 90) {
                if (s_mode != 4) {
                    state("screen waits, tapping A");
                    glue_memmap("screen");
                }
                s_text = s_taking && pG->room_id == s_from;
            }
            if (s_save && (read_no - since == 30 || read_no - since == 80)) {
                glue_shot_req = read_no;
            }
            if (s_mode != 4 && read_no - since > 90 && (read_no - since) % 400 == 300) {
                glue_shot_req = read_no;
            }
            if (read_no - since > 90 && s_unseen > 3) {
                // the save screen: B, up to "Yes", A; a file closes with B, the menu around it with the inventory
                // button
                static const unsigned leave[9] = {0x200, 0x10000, 0x100, 0x800, 0x10000, 0x100, 0x400, 0x20, 0x100};
                if (s_save) {  // results: A (Yes is preselected); save screen: A on a line, up to "Yes", A, START for
                               // "saved"
                    unsigned t = (read_no - since) % 90;
                    glue_shot_req = t == 25 || t == 42 || t == 68 ? read_no : glue_shot_req;
                    return t < 4               ? 0x100
                           : t >= 30 && t < 34 ? 0x10000
                           : t >= 45 && t < 49 ? 0x100
                           : t >= 75 && t < 79 ? 0x1000
                                               : 0;
                }
                if (pG->room_id == 0x40E && read_no - since > 170) {  // Ada's samples: a text, then "No" is preselected
                    glue_shot_req = (read_no - since) % 60 == 30 ? read_no : glue_shot_req;
                    return read_no % 90 >= 60 ? (read_no % 90 < 64 ? 0x100 : 0) : read_no % 15 < 4 ? 0x10000 : 0;
                }
                if (pG->room_id == 0x40E && read_no - since > 100) {
                    glue_shot_req = (read_no - since) % 30 == 20 ? read_no : glue_shot_req;
                    return 0;
                }
                return read_no % 24 < 4 ? (read_no - since > 400 ? leave[read_no / 24 % 9] : 0x100) : 0;
            }
        }
        if (read_no - since == 6000) {
            state("STUCK for 200 s, leaving");
            glue_shot_req = read_no;
        }
        if (read_no - since > 6010) {
            glue_quit_frame = 1;
        }
        return keys;
    }
    if (s_mode == 5) {
        return fight_step();
    }
    if (s_mode == 4 && (pG->room_id == s_room[s_room_at].room || s_room_at >= s_rooms) &&
        !(s_taking && (s_same || pG->room_id != s_from))) {
        static char *step, text[128];  // keys.txt "DOOR / 0 @OFFSET @OFFSET": the story steps that open it, 15 s each
        static unsigned step_until;
        if (step == 0 && !(step = glue_switch_text("keys.txt", text, sizeof text) ? strchr(text, '@') : 0)) {
            step = text + sizeof text - 1;
        }
        if (read_no < step_until) {
            return 0;
        }
        if (*step == '@' && ++quiet > (pG->room_id == 0x332 ? 700 : 60)) {  // r332: past the fight's first message
            unsigned f = strtoul(step + 1, &step, 16);
            step = strchr(step, '@') ? strchr(step, '@') : text + sizeof text - 1;
            glue_log("scene: story step %x\n", f);
            TaskFunc t = (TaskFunc)((char *)re4_scene_base + (int)f);
            int with_her = pG->room_id == 0x30D || pG->room_id == 0x113;
            SceExec(0x12, with_her ? levers : t, with_her ? (void *)t : 0, 0, 2, 0);
            step_until = read_no + 450;
            quiet = 0;
            return 0;
        }
        if (*step == '@') {
            return 0;
        }
        return door_step(++quiet > 30);
    }
    // no scene: after 2 s, push the stick; every direction gets a try
    if (++quiet < 60) {
        return 0;
    }
    if (quiet == 60) {
        glue_shot_req = read_no;
        return 0;
    }
    static const unsigned dir[4] = {0x10000, 0x20000, 0x40000, 0x80000};
    if (push == 0) {
        from = pPL->pos;
    }
    if (++push <= 40) {
        return dir[tries % 4];
    }
    float dx = pPL->pos.x - from.x, dz = pPL->pos.z - from.z, d = sqrtf(dx * dx + dz * dz);
    push = 0;
    if (d < 60.0f && fabsf(pPL->pos.y - from.y) < 60.0f) {
        if (++tries < 12) {
            return 0;
        }
        state("NO CONTROL");
        if (s_mode == 4 && s_taking) {
            glue_shot_req = read_no;
            door_arrived("NO CONTROL");
            door_back();
        }
    } else {
        glue_log("scene: control ok, moved %.0f after %d tries\n", d, tries + 1);
        state("ok");
        if (s_mode == 4) {
            if (s_taking) {
                door_arrived("control ok");
            }
            door_back();
        }
    }
    tries = 0;
    quiet = 0;
    if (s_mode == 4) {
        return 0;
    }
    if (s_next < s_calls) {
        TaskFunc f = starter();
        glue_log("scene: call %d of %d, function %p\n", s_next + 1, s_calls, f);
        pG->pl_life = pG->pl_life_max;
        void *arg = (void *)s_arg[s_next++];
        if (arg == (void *)0xE1) {  // a scene that waits for an enemy's death gets one that is already out of the fight
            for (int i = 0; i < (int)EmMgr.nArray; i++) {
                cEm *em = EmMgr.fastAt(i);
                if (em != pPL && em->isAlive()) {
                    em->clearStatus(EM_STATUS_ACTIVE);
                    arg = em;
                    break;
                }
            }
        }
        SceExec(0x12, f, arg, 0, 0, 0);
        return 0;
    }
    static int waves;
    if (s_kill && waves < 12) {  // "kill": the scenes that wait for the death of the enemies, wave by wave
        int n = 0;
        for (int i = 0; i < (int)EmMgr.nArray; i++) {
            cEm *em = EmMgr.fastAt(i);
            if (em != pPL && em != pSUB && em->isAlive() && em->checkStatus(EM_STATUS_ACTIVE)) {
                em->hp = 0;
                em->clearStatus(EM_STATUS_ACTIVE);
                n++;
            }
        }
        glue_log("scene: wave %d, %d enemies out\n", waves++, n);
        return 0;
    }
    if (s_trace) {  // the enemies' trace goes on until the script's QUIT
        return 0;
    }
    state("all done");
    glue_quit_frame = 1;
    return 0;
}
