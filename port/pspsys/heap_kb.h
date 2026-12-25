/* The C heap size in KB (psp_main.c PSP_HEAP_SIZE_KB, link.py's memory budget, memmap.c). The largest village scene
 * peaks at about 11 MB, the inventory adds 1.6 MB, a movie 2 MB; with less, models, textures or a movie's sound are
 * missing. */
#define RE4_HEAP_KB 16384
