/* The GameCube's light on the player's weapon, looked up when the game changes its light set (light.cpp
 * cLightMgr::update) */
#include "glue.h"
#include "gunlight.h"
typedef struct {
    u16 room, first, cuts;
} GunLightRoom;
#include "gunlight_table.h"

static const GunLightSet *gunlight_now;

/* room 0: not the room's own lights (event) */
void gunlight_set(int room, int cut)
{
    gunlight_now = 0;
    for (u32 i = 0; i < sizeof gunlight_rooms / sizeof *gunlight_rooms; i++) {
        const GunLightRoom *r = &gunlight_rooms[i];
        if (r->room == room) {
            u16 s = gunlight_cuts[r->first + (cut >= 0 && cut < r->cuts ? cut : 0)];
            gunlight_now = s == 0xFFFF ? 0 : &gunlight_sets[s];
        }
    }
}
const GunLightSet *gunlight_get(void) { return gunlight_now; }
