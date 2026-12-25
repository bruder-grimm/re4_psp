// game/em_set.cpp: enemy creation from the room enemy list (ESL) in pG->Em_list. Killed list enemies
// are recorded in the pG->Em_flg bit tables so they stay dead when the room is re-entered.

#include "atari.h"
#include "light.h"
#include "em_set.h"
#include "global.h"
#include "db_log.h"
#include "em.h"
#include "player.h"


cEm* errEm = 0;
static int emSetDummy = 0;

// Death bit of list entry `no` in the current enemy list (0 when no list is loaded).
// Death bit of list entry `no` in the current list (pG->em_list_no); 0 when no list is loaded.
static inline u32 EmSetDieCk(u32 no)
{
    u32 v;

    if (pG->em_list_no >= 0) {
        u32* tbl = EM_FLG_ROW(pG->em_list_no);

        v = tbl[no >> 5] & (0x80000000 >> (no & 31));
    } else {
        v = 0;
    }
    return v;
}

// Sets the death bit of list entry `no` in the current list.
static inline void EmSetDieOn(u32 no)
{
    if (pG->em_list_no >= 0) {
        u32* tbl = EM_FLG_ROW(pG->em_list_no);

        tbl[no >> 5] |= 0x80000000 >> (no & 31);
    }
}


// While flags_68 bit21 is set only the enemies 3 and 4 may be created.
#define EM_SET_ID_NG(id) (DbgFlagChk(pG, DBG_NO_ENEMY) && ((id) != 3 && (id) != 4))

// Pulls an enemy work for `id`: the partner (0xF) and the parasite (0x25) are created at the back
// of the pool so they move after the others.
static inline cEm* EmCreate(u8 id)
{
    if (id == 0xF || id == 0x25) {
        return EmMgr.createBack(id);
    }
    return EmMgr.create(id);
}

// Copy the list entry into the fresh enemy work.
static inline void EmSetWork(cEm* em, EM_LIST* d, u8 no)
{
    f32 kx = 1000.0f;
    f32 kr = 3.1415927f / 16384.0f;
    f32 kp = 10.0f;

    em->type = d->type;
    em->set = d->set;
    em->flag = d->flag;
    em->Character = d->Character;
    em->Guard_r = (f32) d->Guard_r * kx;
    em->hp_max = em->hp = d->hp;
    em->ang.x = (f32) d->rot[0] * kr;
    em->ang.y = (f32) d->rot[1] * kr;
    em->ang.z = (f32) d->rot[2] * kr;
    em->pos.x = (f32) d->pos[0] * kp;
    em->pos.y = (f32) d->pos[1] * kp;
    em->pos.z = (f32) d->pos[2] * kp;
    em->pos_old = em->pos;
    em->emset_no = no;
}

// The same body as a macro for the two straight-line creators (EmSetFromList2, EmSetEvent): its pool
// loads keep RTX_UNCHANGING_P, which integrate.c drops for an inlined body, and schedule like the
// original. The loop in EmSetFromList keeps the inline.
#define EM_SET_WORK(em, d, no)                                                            \
    do {                                                                                  \
        f32 kx = 1000.0f;                                                                 \
        f32 kr = 3.1415927f / 16384.0f;                                                   \
        f32 kp = 10.0f;                                                                   \
        (em)->type = (d)->type;                                                           \
        (em)->set = (d)->set;                                                             \
        (em)->flag = (d)->flag;                                                    \
        (em)->Character = (d)->Character;                                                             \
        (em)->Guard_r = (f32) (d)->Guard_r * kx;                                                 \
        (em)->hp_max = (em)->hp = (d)->hp;                                                 \
        (em)->ang.x = (f32) (d)->rot[0] * kr;                                             \
        (em)->ang.y = (f32) (d)->rot[1] * kr;                                             \
        (em)->ang.z = (f32) (d)->rot[2] * kr;                                             \
        (em)->pos.x = (f32) (d)->pos[0] * kp;                                             \
        (em)->pos.y = (f32) (d)->pos[1] * kp;                                             \
        (em)->pos.z = (f32) (d)->pos[2] * kp;                                             \
        (em)->pos_old = (em)->pos;                                                         \
        (em)->emset_no = (no);                                                             \
    } while (0)

// Squared XZ distance to the player. The `x374 = 1e16` reset is a caller statement after this call
// because inside the inline its pool load loses RTX_UNCHANGING_P (see above), is scheduled one insn
// too early and does not get f12.
static inline void EmSetDist(cEm* em)
{
    f32 dz = pPL->pos.z - em->pos.z;
    f32 dx = pPL->pos.x - em->pos.x;

    em->l_pl = dx * dx + dz * dz;
}


// 1 when no live enemy already carries list entry `no` (0xFF: always 1).
int checkListId(int no)
{
    u32 i;

    if (no == 0xFF) {
        return 1;
    }
    for (i = 0; i < EmMgr.getArrayNum(); i++) {
        cEm* em = EmMgr.at(i);

        if (em->isAlive() && em->emset_no == (u8) no) {
            return 0;
        }
    }
    return 1;
}

// Room start: creates every list entry that is alive (be_flag bit0), not yet set (bit1), not
// recorded dead, belongs to the current stage / room, has an id and is not blocked by the debug
// filter; copies the entry into the work, marks it set (bit1, toggling bits 2/3), computes the
// player distance and runs the first move.
void EmSetFromList()
{
    u32 i;

    for (i = 0; i < 256; i++) {
        EM_LIST* d = &pG->Em_list[i];
        cEm* em;

        if (!(d->be_flag & 1)) {
            continue;
        }
        if (d->be_flag & 2) {
            continue;
        }
        if (EmSetDieCk(i)) {
            continue;
        }
        if (pG->stage_no != d->room >> 8) {
            continue;
        }
        if (pG->room_no != (d->room & 0xFF)) {
            continue;
        }
        if (checkListId(i) == 0) {
            continue;
        }
        // d->id read directly: the range fold of EM_SET_ID_NG keeps the QImode load and the int
        // uses share one PRE'd `clrlwi`; a `u8 id` local is promoted and never masked.
        if (d->id == 0) {
            continue;
        }
        if (EM_SET_ID_NG(d->id)) {
            continue;
        }
        em = EmCreate(d->id);
        if (em == 0) {
            pLog->err(0, 0, "EmSetFromList() Em set failed, Id = %x", d->id);
            continue;
        }
        EmSetWork(em, d, i);
        d->be_flag |= 2;
        if (d->be_flag & 4) {
            d->be_flag |= 8;
            d->be_flag &= ~4;
        } else if (!(d->be_flag & 8)) {
            d->be_flag |= 4;
        }
        EmSetDist(em);
        em->l_sub = 1.0e16f;
        em->move();
    }
}

// Creates list entry `no` on demand (room event scripts): same checks as EmSetFromList, the
// death bit only with chkDead. Returns the enemy, or errEm when nothing was created.
cEm* EmSetFromList2(int no, int flag)
{
    EM_LIST* d = &pG->Em_list[no];
    cEm* em;

    if (EM_SET_ID_NG(d->id)) {
        return errEm;
    }
    if (pG->stage_no != d->room >> 8) {
        return errEm;
    }
    if (pG->room_no != (d->room & 0xFF)) {
        return errEm;
    }
    if (d->be_flag & 2) {
        return errEm;
    }
    if (d->id == 0) {
        return errEm;
    }
    if (flag) {
        if (EmSetDieCk(no)) {
            return errEm;
        }
    }
    if (checkListId(no) == 0) {
        return errEm;
    }
    em = EmCreate(d->id);
    if (em == 0) {
        pLog->err(0, 0, "EmSetFromList2() Em set failed, Id = %x", d->id);
        return errEm;
    }
    EM_SET_WORK(em, d, no);
    d->be_flag |= 2;
    if (d->be_flag & 4) {
        d->be_flag |= 8;
        d->be_flag &= ~4;
    } else if (!(d->be_flag & 8)) {
        d->be_flag |= 4;
    }
    EmSetDist(em);
    em->l_sub = 1.0e16f;
    em->move();
    return em;
}

// Event enemy from a list entry outside the room list (never called in the DOL).
cEm* EmSetEvent(EM_LIST* d)
{
    cEm* em;

    if (EM_SET_ID_NG(d->id)) {
        return errEm;
    }
    em = EmCreate(d->id);
    if (em == 0) {
        pLog->err(0, 0, "EmSetEvent() Em set failed, Id = %x", d->id);
        return errEm;
    }
    EM_SET_WORK(em, d, 0xFF);
    d->be_flag = 7;
    EmSetDist(em);
    em->l_sub = 1.0e16f;
    em->move();
    return em;
}

// The live enemy created from list entry `no`; NULL when none (or no == 0xFF).
cEm* GetEmPtrFromList(int no)
{
    u32 i;

    if (no == 0xFF) {
        return 0;
    }
    for (i = 0; i < EmMgr.getArrayNum(); i++) {
        cEm* em = EmMgr.at(i);

        if (em->isAlive() && em->emset_no == (u8) no) {
            return em;
        }
    }
    return 0;
}

// The list entry an enemy was created from; NULL for enemies not from the list (emset_no 0xFF).
EM_LIST* GetListPtrFromEm(cEm* em)
{
    if (em->emset_no == 0xFF) {
        return 0;
    }
    return &pG->Em_list[em->emset_no];
}

// Enemy id of list entry `no` (0xFF for an invalid index).
u32 GetEmIdFromList(u32 no)
{
    EM_LIST* list;

    if (no >= 0xFF) {
        return 0xFF;
    }
    list = pG->Em_list;
    return list[no].id;
}

// Sets / clears the alive bit (be_flag bit0) of list entry `no`, only for entries of the current
// stage / room.
void EmListSetAlive(int no, int on_off)
{
    EM_LIST* d = &pG->Em_list[no];

    if (pG->stage_no != d->room >> 8) {
        return;
    }
    if (pG->room_no != (d->room & 0xFF)) {
        return;
    }
    if (on_off == 1) {
        d->be_flag |= 1;
    } else {
        d->be_flag &= ~1;
    }
}

// Records the death of a list enemy in the current death bit table (so it is not re-created),
// except in stage 4 rooms and under the debug flags that keep enemies respawning.
void EmSetDie(cEm* em)
{
    if (DbgFlagChk(pG, DBG_NO_SCE_EXE)) {
        return;
    }
    if (pG->stage_no == 0 && pG->room_no == 4) {
        return;
    }
    if (DbgFlagChk(pG, DBG_EM_NO_DIE_FLAG)) {
        return;
    }
    if (EmSetDieCk(em->emset_no)) {
        return;
    }
    EmSetDieOn(em->emset_no);
}

// Counts a kill in the chapter and game kill counters (results screen).
void EmSetDieCnt(cEm* pEm)
{
    pG->c_kill_cnt++;
    pG->g_kill_cnt++;
}

// Room change: clears the "set" bit of every list entry so the new room can create its enemies.
void EmSetRoomInit()
{
    int i;

    for (i = 0; i < 256; i++) {
        EM_LIST* d = &pG->Em_list[i];

        d->be_flag &= ~2;
    }
}

// Every 30 frames: intended to delete waiting list enemies; the loop body is empty in the
// shipped game.
void EmListWaitDelete()
{
    int i;

    if (pG->Frame_cnt % 30 != 0) {
        return;
    }
    for (i = 0; i < 256; i++) {
    }
}

// PSP port (psp-plan E1): cap of active Ganados. Every spawn path creates enemies as before; this
// rebalancer parks the extras: a parked Ganado is alive (scripts, kill counts, SceCountEmAlive unchanged) but
// skips emMove, is not drawn (be_flag 0x2) and has no body / hit volume (atari 0x200). Park only off-screen,
// farther than 10 m, not attacking / damaged, never event (0x400 / 0x800) enemies; unpark when a slot frees,
// off-screen first (fallback after 5 s). Events unpark everyone. Off by default (EMCAP_OFF below).
#include "main_sub.h"
#include "math_sub_decl.h"
#include "flag_rsf.h"
int SceCountEmAlive(int em_id, int em_id_end);
extern "C" u32 re4_enemyoff;
extern "C" void glue_log(const char*, ...);
extern "C" int glue_stats;   // port/glue/glue.h

#define EMCAP_N 6       // active Ganados
// The cap is off since 2026-12-21 (big boss: every enemy of the room is active; enemies hidden behind scenery are
// culled at draw time instead, glue occl.c). enemyoff.txt bit 0x10: the cap again (A/B).
#define EMCAP_OFF (!(re4_enemyoff & 0x10))
#define EMCAP_SLOTS 256
static u32 emcap_guid[EMCAP_SLOTS];   // guid + 1 of the parked work in that pool slot, 0 = not parked
static u8 emcap_save[EMCAP_SLOTS];    // bit0: be_flag 0x2 was set, bit1: atari 0x200 was set
static int emcap_nparked, emcap_wait;
u32 emcap_attacks, emcap_hits, emcap_deaths, emcap_active, emcap_parked, emcap_parks, emcap_unparks, emcap_frames;
static u16 emcap_life = 0xFFFF;
static u32 emcap_hit_frame, emcap_lost;

static inline int EmCapGanado(cEm* em) { return em->id >= 0x10 && em->id <= 0x20; }
static inline u32 EmCapSlot(cEm* em)
{
    return (u32) ((u8*) em - (u8*) EmMgr.fastAt(0)) / (u32) ((u8*) EmMgr.fastAt(1) - (u8*) EmMgr.fastAt(0));
}
int EmCapParked(cEm* em)
{
    u32 s;

    if (emcap_nparked == 0) {
        return 0;
    }
    s = EmCapSlot(em);
    return s < EMCAP_SLOTS && emcap_guid[s] == em->guid + 1;
}

// On screen: in front of the camera and inside the viewport plus a 15 % margin (body centre, 0.9 m up).
static int EmCapOnScreen(cEm* em)
{
    Vec p = em->pos;
    Vec scr;

    p.y += 900.0f;
    if (!GetScreenPos(&p, &scr)) {
        return 0;
    }
    return scr.x > Screen.width * -0.15f && scr.x < Screen.width * 1.15f && scr.y > Screen.height * -0.15f &&
           scr.y < Screen.height * 1.15f;
}

static void EmCapPark(cEm* em, u32 s)
{
    emcap_save[s] = ((em->be_flag & 2) ? 1 : 0) | ((em->atari.m_flag & 0x200) ? 2 : 0);
    em->be_flag &= ~2;
    em->atari.m_flag &= ~0x200;
    emcap_guid[s] = em->guid + 1;
    emcap_nparked++;
    emcap_parks++;
}

static void EmCapUnpark(cEm* em, u32 s)
{
    if (emcap_save[s] & 1) {
        em->be_flag |= 2;
    }
    if (emcap_save[s] & 2) {
        em->atari.m_flag |= 0x200;
    }
    emcap_guid[s] = 0;
    emcap_nparked--;
    emcap_unparks++;
}

// Busy Ganado: attacking / grabbing (routine 1 sub 0x20..0x39, 0x3D..0x3F, 0x6D), damaged, dying or scripted.
static inline int EmCapBusy(cEm* em)
{
    u8 r = em->r_no_1;

    if (em->r_no_0 != 1) {
        return 1;
    }
    return (r >= 0x20 && r <= 0x39) || (r >= 0x3D && r <= 0x3F) || r == 0x6D;
}

// emMove helper: counts attack starts and deaths of Ganados (routine before / after move()).
void EmCapCount(cEm* em, u8 r0, u8 r1)
{
    if (!EmCapGanado(em)) {
        return;
    }
    if (em->r_no_0 == 3 && r0 != 3) {
        emcap_deaths++;
    }
    if (em->r_no_0 == 1 && (em->r_no_1 != r1 || r0 != 1)) {
        u8 r = em->r_no_1;

        if ((r >= 0x20 && r <= 0x27) || (r >= 0x29 && r <= 0x2D) || r == 0x2F || r == 0x31 || r == 0x33 ||
            r == 0x39 || r == 0x6D) {
            emcap_attacks++;
        }
    }
}

// cEmMgr::move, before the moves: counters, the 120-frame log, the rebalancer every 15 frames.
void EmCapMove()
{
    u32 i, n = EmMgr.getArrayNum();
    int active = 0;
    int event;
    cEm* far = 0;
    cEm* near = 0;
    cEm* any = 0;
    f32 farL = 1.0e8f;   // park only beyond 10 m
    f32 nearL = 1.0e30f, anyL = 1.0e30f;

    if (pG->pl_life < emcap_life && emcap_life != 0xFFFF) {
        if (pG->Frame_cnt - emcap_hit_frame > 15) {
            emcap_hits++;   // a hit = a life drop after 15 quiet frames (a grab or fire drains over many frames)
        }
        emcap_hit_frame = pG->Frame_cnt;
        emcap_lost += emcap_life - pG->pl_life;
    }
    if (re4_enemyoff & 10) {   // bit3: only this, without the test kills
        pG->pl_life = pG->pl_life_max;   // test only: Leon does not die, so the waves and the bell can be reached
    }
    emcap_life = pG->pl_life;
    if (n > EMCAP_SLOTS) {
        n = EMCAP_SLOTS;
    }
    event = StaFlagChk(pG, STA_EVENT) || StaFlagChk(pG, STA_SUSPEND);
    for (i = 0; i < n; i++) {
        cEm* em = EmMgr.fastAt(i);

        if (emcap_guid[i] && (!em->isAlive() || emcap_guid[i] != em->guid + 1)) {
            emcap_guid[i] = 0;   // the parked work was destroyed (bell, room change)
            emcap_nparked--;
        }
        if (!em->isAlive() || !EmCapGanado(em) || em->hp <= 0 || em->r_no_0 == 3) {
            continue;
        }
        if (emcap_guid[i]) {
            f32 dx = pPL->pos.x - em->pos.x;
            f32 dz = pPL->pos.z - em->pos.z;

            em->l_pl = dx * dx + dz * dz;   // emMove does not run for it
            emcap_parked++;
            if (event || EMCAP_OFF) {
                EmCapUnpark(em, i);
                active++;
            }
            continue;
        }
        active++;
    }
    {
        static int ev_old = -1;
        int ev = StaFlagChk(pG, STA_EVENT) != 0;

        if (ev != ev_old) {   // progression trace: wave cutscenes, the bell (all Ganados destroyed after it)
            glue_log("em: event %d at frame %u, Ganados alive %d (active %d)\n", ev, pG->Frame_cnt,
                     SceCountEmAlive(0x10, 0x20), active);
            ev_old = ev;
        }
    }
    emcap_active += active;
    emcap_frames++;
    if (emcap_frames >= 120) {
        if (glue_stats) glue_log("em: cap %d active %u parked %u /120f, attacks %u hits %u deaths %u parks %u unparks %u life lost %u rsf %08x\n",
                 EMCAP_OFF ? 0 : EMCAP_N, emcap_active, emcap_parked, emcap_attacks, emcap_hits, emcap_deaths,
                 emcap_parks, emcap_unparks, emcap_lost,
                 // r120 has no save record (crash on the PSP)
                 RoomData.getRoomSavePtr(G_ROOM_ID) ? RsfFlags(G_ROOM_ID)[0] : 0);
        emcap_active = emcap_parked = emcap_attacks = emcap_hits = emcap_deaths = emcap_parks = emcap_unparks = emcap_lost = 0;
        emcap_frames = 0;
    }
    // Test only (enemyoff bit1): every 150 frames one Ganado dies as a kill would count it (progression check).
    if ((re4_enemyoff & 2) && !event && pG->Frame_cnt % 150 == 0) {
        for (i = 0; i < n; i++) {
            cEm* em = EmMgr.fastAt(i);

            if (em->isAlive() && EmCapGanado(em) && em->hp > 0 && !(em->be_flag & 0xC00) && !EmCapParked(em)) {
                EM_LIST* l = GetListPtrFromEm(em);

                glue_log("em: test kill list %02x\n", em->emset_no);
                if (em->emset_no != 0xFF) {
                    EmSetDie(em);
                }
                if (l) {
                    l->be_flag &= ~1;
                }
                EmMgr.destroy(em);
                emcap_deaths++;
                break;
            }
        }
    }
    if (event || EMCAP_OFF || pG->Frame_cnt % 15 != 0) {
        return;
    }
    if (active > EMCAP_N) {
        for (i = 0; i < n; i++) {
            cEm* em = EmMgr.fastAt(i);

            if (!em->isAlive() || !EmCapGanado(em) || em->hp <= 0 || emcap_guid[i] || (em->be_flag & 0xC00) ||
                EmCapBusy(em) || em->l_pl <= farL || EmCapOnScreen(em)) {
                continue;
            }
            farL = em->l_pl;
            far = em;
        }
        if (far) {
            EmCapPark(far, EmCapSlot(far));
        }
        emcap_wait = 0;
    } else if (active < EMCAP_N && emcap_nparked > 0) {
        for (i = 0; i < n; i++) {
            cEm* em = EmMgr.fastAt(i);

            if (!emcap_guid[i] || emcap_guid[i] != em->guid + 1) {
                continue;
            }
            if (em->l_pl < anyL) {
                anyL = em->l_pl;
                any = em;
            }
            if (em->l_pl < nearL && !EmCapOnScreen(em)) {
                nearL = em->l_pl;
                near = em;
            }
        }
        emcap_wait += 15;
        if (!near && emcap_wait >= 150) {
            near = any;   // all parked spots in view for 5 s: no softlock, take the nearest anyway
        }
        if (near) {
            EmCapUnpark(near, EmCapSlot(near));
            emcap_wait = 0;
        }
    }
}
