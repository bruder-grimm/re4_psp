# Third-party code

Two Media Engine libraries by mcidclan (m-c/d), MIT licence (LICENSE.md in each folder), unmodified except the ME's start
(`me-core.h` meLibHandler: cache tags cleared; `me-core-custom.c` meLibReset: held in reset while its code changes; 2026-12-22; `kernel/main.c` kcall: interrupts off during the call, 2026-12-24; marked "RE4 port"):

| Folder | Source | Commit |
|---|---|---|
| `me-core-mapper/` | https://github.com/mcidclan/psp-media-engine-custom-core | 0197c99ea581d728188af30ccfd9bb5f7afe6280 |
| `me-mist/` | https://github.com/mcidclan/psp-media-engine-mist | 68c95326eb54ea448cfa6e77c209d38584181465 |

Samples, the VME library sources and the CMake files are left out. `Makefile` builds both into `build/me` (called by
`port/tools/link.py`), with the flags of the original CMake files; me-mist is built with `PRX_FREE`.
