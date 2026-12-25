/* the GameCube's light on the player's weapon (gunlight.c, table from port/tools/gunlight.py) */
typedef struct {
    signed char dir[3];   /* towards the light, x 127 */
    unsigned char camera; /* 1 = as the camera sees it: x right, y up, z back; 0 = in the world */
    unsigned char rgb[3];
    unsigned short power; /* x 256 */
} GunLight;
typedef struct {
    unsigned char scale; /* the sum counts 1, 2 or 4 times: 0, 1, 2 */
    unsigned char ambient[3];
    unsigned char n;
    GunLight l[5];
} GunLightSet;
