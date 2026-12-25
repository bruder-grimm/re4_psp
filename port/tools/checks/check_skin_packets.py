#!/usr/bin/env python3
"""Host semantic checks for the real native skin packet header."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]

HARNESS = r'''
#define _POSIX_C_SOURCE 200112L
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

typedef struct { u32 flags; } GeometryHeader;
typedef struct { u32 nw,nvert,nidx,vb_off,idx_off,pi_off; u16 mats[8]; } SkinBatch;
typedef struct { u32 nb_full,nb_lod,pad[2]; SkinBatch b[5]; } SkinHeader;
struct SkPacket;
typedef struct { u32 *draw; } GpuSkin;
typedef struct GeometryEntry {
    struct SkPacket *packets;
    SkinHeader *sk;
    GpuSkin gpu[5];
    GpuSkin *gpu_skin;
    GeometryHeader *h;
} GeometryEntry;
static struct { const u8 *pal; u32 mi,frame,frac; } ge_bone[8];
static u32 stat_frames,stat_tris,stat_tris_by_kind[2],stat_bytes_by_kind[2];
static u32 skin_packet_bytes,skin_packet_builds,skin_packet_hits,skin_packet_fallbacks;
static u32 skin_batch_count,skin_bones_sent,skin_bones_skipped;
static unsigned alloc_live,alloc_bad_free,call_count;
static const void *last_call;
static void *allocs[32];

static void remember(void *p) { if (p && alloc_live < 32) allocs[alloc_live++] = p; }
static void test_free(void *p) {
    if (!p) return;
    unsigned i; for (i=0;i<alloc_live && allocs[i]!=p;i++) {}
    if (i==alloc_live) { alloc_bad_free=1; return; }
    allocs[i]=allocs[--alloc_live]; free(p);
}
static void *test_calloc(size_t n,size_t z) { void *p=calloc(n,z); remember(p); return p; }
static void *test_memalign(size_t a,size_t n) { void *p=NULL; if (posix_memalign(&p,a,n)) return NULL; remember(p); return p; }
static void sceKernelDcacheWritebackRange(const void *p,u32 n) { (void)p;(void)n; }
static void sceGuCallList(const void *p) { last_call=p;call_count++; }
static u32 gx_dbg,skin_packet_copies,skin_packet_us;
static u32 sceKernelGetSystemTimeLow(void) { return 0; }
static const u32 *bone_words(const u8 *pal) { return (const u32 *)(pal+16); }  /* the blocks stay beside the matrices */
#define calloc test_calloc
#define free test_free
#define memalign test_memalign
#include "skin_packets.h"
#undef calloc
#undef free
#undef memalign

#define CHECK(x,msg) do { if (!(x)) { fprintf(stderr,"FAIL: %s (line %d)\n",msg,__LINE__); return 1; } } while (0)
#define OP(w) ((w)>>24)
enum { BASE=0x10000000u,CALL=0x0a000000u,BOFS=0x2a000000u,RET=0x0b000000u,
       VTYPE=0x12000000u,IADDR=0x02000000u,VADDR=0x01000000u,PRIM=0x04000000u };

static u32 phys(const void *p) { return (u32)(uintptr_t)p & 0x0fffffffu; }
static u32 base_word(u32 a) { return BASE|((a>>8)&0x000f0000u); }
static u32 reconstruct(u32 b,u32 c) { return ((b&0x000f0000u)<<8)|(c&0x00ffffffu); }
static void make_draw(u32 out[8],const SkinBatch *b,u32 q) {
    u32 ia=0x04001000u+q*0x1000u,va=0x04002000u+q*0x1000u;
    out[0]=VTYPE|(0x00001300u+q);
    out[1]=base_word(ia);out[2]=IADDR|(ia&0xffffffu);
    out[3]=base_word(va);out[4]=VADDR|(va&0xffffffu);
    out[5]=PRIM|(3u<<16)|b->nidx;out[6]=RET;out[7]=0;
}
static int verify_draw(const u32 *d,const SkinBatch *b,u32 q) {
    u32 ia=0x04001000u+q*0x1000u,va=0x04002000u+q*0x1000u;
    return OP(d[0])==0x12 && d[1]==base_word(ia) && d[2]==(IADDR|(ia&0xffffffu)) &&
        d[3]==base_word(va) && d[4]==(VADDR|(va&0xffffffu)) &&
        d[5]==(PRIM|(3u<<16)|b->nidx) && d[6]==RET;
}

/* Interpret the actual packet, including the native draw CALL target and live
 * palette sublist. local[] mirrors the header's per-slot deduplication rule. */
static int interpret(SkPacket *p,GeometryEntry *e,const u8 *pal,u32 lod,u32 expected_live_word) {
    u32 first=lod?e->sk->nb_full:0,end=lod?first+e->sk->nb_lod:e->sk->nb_full;
    const u32 *pw=(const u32 *)pal;u32 np=pw[1],nwords=1,pre[8];
    for(unsigned j=0;j<8;j++)pre[j]=0xffffu;
    for(u32 q=first;q<end;q++) for(u32 j=0;j<e->sk->b[q].nw;j++)
        if(e->sk->b[q].mats[j]!=0xffffu) {
            u32 mi=e->sk->b[q].mats[j]<np?e->sk->b[q].mats[j]:0;
            if(pre[j]!=mi){nwords+=(j==mi%8)?2u:3u;pre[j]=mi;}
        }
    nwords+=(end-first)*2u;
    const u32 *w=p->commands;u32 pos=0,cur_slot=0xffffffffu,local[8],slot_matrix[8];
    for(unsigned j=0;j<8;j++)local[j]=slot_matrix[j]=0xffffu;
    for(u32 q=first;q<end;q++) {
        const SkinBatch *b=e->sk->b+q;
        for(u32 j=0;j<b->nw;j++) if(b->mats[j]!=0xffffu) {
            u32 mi=b->mats[j]<np?b->mats[j]:0;
            if(local[j]==mi) continue;
            const u32 *entry=(const u32 *)(pal+16)+mi*16;
            if(j!=mi%8) {
                if(pos>=nwords || w[pos++]!=(BOFS|j*12u)) return 0;
                cur_slot=j;
            }
            if(pos+1>=nwords || OP(w[pos])!=0x10 || OP(w[pos+1])!=0x0a) return 0;
            u32 target=reconstruct(w[pos],w[pos+1]);pos+=2;
            u32 entry_addr=phys(entry);
            if(target!=entry_addr+(j==mi%8?0u:4u)) return 0;
            if(j==mi%8) {
                if(entry[0]!=(BOFS|((mi&7u)*12u))) return 0;
                cur_slot=(entry[0]&0xffffffu)/12u;
            }
            if(cur_slot!=j || cur_slot>=8 || entry[13]!=RET) return 0;
            for(u32 k=1;k<=12;k++) if(OP(entry[k])!=0x2b) return 0;
            if(expected_live_word && mi==1 && entry[1]!=expected_live_word) return 0;
            slot_matrix[cur_slot]=mi;local[j]=mi;
        }
        if(pos+1>=nwords || OP(w[pos])!=0x10 || OP(w[pos+1])!=0x0a) return 0;
        u32 target=reconstruct(w[pos],w[pos+1]);pos+=2;
        if(target!=phys(e->gpu_skin[q].draw) || !verify_draw(e->gpu_skin[q].draw,b,q)) return 0;
        for(u32 j=0;j<b->nw;j++) if(b->mats[j]!=0xffffu) {
            u32 mi=b->mats[j]<np?b->mats[j]:0;
            if(slot_matrix[j]!=mi) return 0;
        }
    }
    return pos<nwords && w[pos]==RET && pos+1==nwords;
}

int main(void) {
    static u32 palette[4+4*16] __attribute__((aligned(64)));
    static u32 draws[5][8] __attribute__((aligned(64)));
    static SkinHeader sk __attribute__((aligned(64)));
    static GeometryHeader head={1};
    static GeometryEntry ent;
    memset(&ent,0,sizeof ent);memset(&sk,0,sizeof sk);memset(palette,0,sizeof palette);
    palette[0]=0x4e494b53u;palette[1]=4;
    for(u32 mi=0;mi<4;mi++) {
        u32 *p=palette+4+mi*16;p[0]=BOFS|(mi%8)*12u;
        for(u32 k=1;k<=12;k++)p[k]=0x2b000000u|(mi<<12)|k;
        p[13]=RET;
    }
    sk.nb_full=3;sk.nb_lod=2;
    sk.b[0].nw=3;sk.b[0].nidx=6;sk.b[0].mats[0]=1;sk.b[0].mats[1]=3;sk.b[0].mats[2]=0xffff;
    sk.b[1].nw=3;sk.b[1].nidx=9;sk.b[1].mats[0]=1;sk.b[1].mats[1]=3;sk.b[1].mats[2]=9; /* fallback to matrix 0 */
    sk.b[2].nw=2;sk.b[2].nidx=3;sk.b[2].mats[0]=1;sk.b[2].mats[1]=0;
    sk.b[3].nw=2;sk.b[3].nidx=6;sk.b[3].mats[0]=2;sk.b[3].mats[1]=1;
    sk.b[4].nw=2;sk.b[4].nidx=12;sk.b[4].mats[0]=2;sk.b[4].mats[1]=1;
    ent.sk=&sk;ent.h=&head;ent.gpu_skin=ent.gpu;
    for(u32 q=0;q<5;q++){make_draw(draws[q],sk.b+q,q);ent.gpu[q].draw=draws[q];}

    SkPacket *near=sk_packet_get(&ent,(const u8 *)palette,0);
    CHECK(near,"build near packet");
    u32 builds=skin_packet_builds;
    CHECK(sk_packet_get(&ent,(const u8 *)palette,0)==near,"cache hit preserves packet identity");
    CHECK(skin_packet_builds==builds && skin_packet_hits==1,"cache hit counter/build count");
    CHECK(near->batches==3 && near->triangles==6 && near->bones==4 && near->skipped==3,"near packet stats");
    CHECK(interpret(near,&ent,(const u8 *)palette,0,0),"near BASE/CALL/BOFS/RET and draw ordering");
    CHECK(near->mask==7 && near->tail[0]==1 && near->tail[1]==0 && near->tail[2]==0,"near tail shadow");

    SkPacket *far=sk_packet_get(&ent,(const u8 *)palette,1);
    CHECK(far && far!=near,"separate far packet");
    CHECK(far->batches==2 && far->triangles==6 && far->bones==2 && far->skipped==2,"far packet stats");
    CHECK(interpret(far,&ent,(const u8 *)palette,1,0),"far packet BASE/CALL/BOFS/RET and draw ordering");
    CHECK(far->mask==3 && far->tail[0]==2 && far->tail[1]==1,"far tail shadow");

    u32 near_words[64];u32 pos=0;while(pos<64 && near->commands[pos]!=RET){near_words[pos]=near->commands[pos];pos++;}
    CHECK(pos<64,"near terminator");near_words[pos]=RET;u32 count=pos+1;
    u32 live=0x2b654321u;((u32 *)(palette+4+1*16))[1]=live;
    CHECK(interpret(near,&ent,(const u8 *)palette,0,live),"CALL observes changed live palette matrix");
    CHECK(near->commands[count-1]==RET && !memcmp(near_words,near->commands,count*4),"packet stays immutable as palette changes");

    for(u32 j=0;j<8;j++){ge_bone[j].pal=(const u8 *)0x1234;ge_bone[j].mi=99;ge_bone[j].frame=3;ge_bone[j].frac=4;}
    stat_frames=42;call_count=0;last_call=NULL;
    CHECK(sk_packet_emit(&ent,(const u8 *)palette,0,7)==1,"emit near packet");
    CHECK(call_count==1 && last_call==near->commands,"near CALL emitted");
    for(u32 j=0;j<8;j++) {
        if(j<3) CHECK(ge_bone[j].pal==(const u8 *)palette && ge_bone[j].mi==near->tail[j] && ge_bone[j].frame==42 && ge_bone[j].frac==7,"near ge_bone tail state");
        else CHECK(ge_bone[j].pal==(const u8 *)0x1234 && ge_bone[j].mi==99,"unused ge_bone slots preserved");
    }
    CHECK(sk_packet_emit(&ent,(const u8 *)palette,1,9)==1 && last_call==far->commands,"emit far packet");
    CHECK(ge_bone[0].mi==2 && ge_bone[1].mi==1 && ge_bone[0].frac==9,"far ge_bone tail state");

    u32 old_bytes=skin_packet_bytes,old_fallback=skin_packet_fallbacks,old_calls=call_count;
    static u32 other_palette[4+4*16] __attribute__((aligned(64)));
    memcpy(other_palette,palette,sizeof palette);
    skin_packet_bytes=SK_PACKET_BUDGET;
    CHECK(sk_packet_emit(&ent,(const u8 *)other_palette,0,0)==0,"budget exhaustion falls back");
    CHECK(skin_packet_fallbacks==old_fallback+1 && call_count==old_calls,"budget fallback emits no stale packet");
    skin_packet_bytes=old_bytes;

    skin_packets_reset_index();
    for(u32 i=0;i<SK_PACKET_HASH;i++) CHECK(sk_packet_index[i]==NULL,"index reset before free");
    skin_packets_free(&ent);
    CHECK(ent.packets==NULL && skin_packet_bytes==0,"free returns packet budget");
    CHECK(!alloc_live && !alloc_bad_free,"no leaked/double-freed packet allocations");
    puts("skin packet semantic checks passed");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="re4-skin-packets-") as td:
    cfile = Path(td) / "check.c"
    binary = Path(td) / "check"
    cfile.write_text(HARNESS)
    subprocess.run(
        ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "port/glue"), str(cfile), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
