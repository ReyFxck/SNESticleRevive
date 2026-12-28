/* Standalone PS2 VIF1/VU1 readback experiment. Never changes game rendering.
 * No BIOS or commercial ROM needed. Bounded waits; report serial/console.
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <tamtypes.h>
#include <kernel.h>
#include <debug.h>
#include <sio.h>
#include <stdarg.h>
#include "quad_packet.h"
#include "quad_micro.h"

#define REG32(a) (*(volatile uint32_t *)(a))
#define VIF_STAT REG32(0x10003c00)
#define D1_CHCR REG32(0x10009000)
#define D1_MADR REG32(0x10009010)
#define D1_QWC REG32(0x10009020)
#define VU1_MEM ((volatile u128 *)0x1100c000)
static union { uint32_t w[4*512]; u128 q[512]; } packet __attribute__((aligned(64)));
static ReviveQuad input[REVIVE_QUAD_MAX], output[1+2*REVIVE_QUAD_MAX];
static int wait_vif(void)
{
    unsigned i;
    for (i=0;i<20000000u;i++) {
        uint32_t status=VIF_STAT;
        if (status&0x00003f00u) return 0;
        if (!(D1_CHCR&0x100u) && !(status&0x1f00000fu)) return 1;
    }
    return 0;
}
static void probe_log(const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap,fmt);
    vsnprintf(buf,sizeof(buf),fmt,ap);
    va_end(ap);
    sio_putsn(buf);
}
static unsigned clock_now(void)
{
    unsigned v; __asm__ volatile("mfc0 %0,$9":"=r"(v)::"memory"); return v;
}
static int send(unsigned words)
{
    unsigned q=(words+3)/4;
    while(words<q*4) packet.w[words++]=0;
    if(!wait_vif()) return 0;
    FlushCache(0);
    __asm__ volatile("sync.l" ::: "memory");
    D1_MADR=(uint32_t)packet.w;
    D1_QWC=q;
    D1_CHCR=0x101;
    __asm__ volatile("sync.l" ::: "memory");
    return wait_vif();
}
static int load_micro(void)
{
    unsigned bytes=sizeof(quad_micro), ops=bytes/8;
    if (!ops || ops>255 || bytes%8) return 0;
    packet.w[0]=packet.w[1]=packet.w[2]=0;
    packet.w[3]=0x4a000000u|(ops<<16); // MPG
    memcpy(packet.w+4,quad_micro,bytes);
    return send(4+bytes/4);
}
static int run(unsigned n, unsigned *cpu_ticks, unsigned *vu_ticks)
{
    unsigned p=4, i;
    ReviveQuad tag=ReviveQuadTag(n), count={{n,0,0,0}};
    for(i=0;i<n;i++)
        input[i]=ReviveQuadMake((int)(i*7%264)-8,(int)(i*13%264)-8,i*73%1024,i%4);
    unsigned begin=clock_now();
    output[0]=tag;
    for(i=0;i<n;i++) ReviveQuadExpand(input[i],output+1+2*i);
    *cpu_ticks=clock_now()-begin;
    begin=clock_now();
    packet.w[0]=0x01000101; // STCYCL 1,1
    packet.w[1]=0x05000000; // STMOD normal
    packet.w[2]=0;
    packet.w[3]=0x6c000000u|((n+2)<<16); // V4_32, absolute QW0
    memcpy(packet.w+p,&tag,16);p+=4;
    memcpy(packet.w+p,&count,16);p+=4;
    memcpy(packet.w+p,input,n*16);p+=n*4;
    packet.w[p++]=0x14000000; // MSCAL 0
    packet.w[p++]=0x10000000; // FLUSHE
    if(!send(p)) return 0;
    *vu_ticks=clock_now()-begin;
    for(i=0;i<1+2*n;i++){
        union { u128 q; ReviveQuad v; } got;
        got.q=VU1_MEM[REVIVE_VU1_OUTPUT+i];
        if(memcmp(&got.v,&output[i],16)) {
            probe_log("VU1 mismatch n=%u q=%u: %08x %08x %08x %08x\n",n,i,
                   (unsigned)got.v.w[0],(unsigned)got.v.w[1],(unsigned)got.v.w[2],(unsigned)got.v.w[3]);
            return 0;
        }
    }
    return 1;
}
int main(void)
{
    init_scr();
    sio_init(38400,0,0,0,0);
    probe_log("Revive VU1 REGLIST readback probe (no XGKICK)\n");
    scr_printf("Revive VU1 REGLIST readback probe\n");
    REG32(0x1000e000) |= 1u; // DMAC enable in this dedicated probe
    if (!load_micro()) { scr_printf("VIF1 upload failed\n"); probe_log("VU1 FAIL upload\n"); }
    else {
        const unsigned sizes[]={1,2,7,16,48,80,176};
        unsigned i;
        for(i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++){
            unsigned cpu_ticks=0, vu_ticks=0;
            if(!run(sizes[i],&cpu_ticks,&vu_ticks)){
                scr_printf("FAIL %u\n",sizes[i]); probe_log("VU1 FAIL %u\n",sizes[i]);break;
            }
            scr_printf("%u quads: PASS, EE=%u VU=%u\n",sizes[i],cpu_ticks,vu_ticks);
            probe_log("VU1 PASS quads=%u ee-pack=%u vu-submit=%u\n",sizes[i],cpu_ticks,vu_ticks);
        }
        if(i==sizeof(sizes)/sizeof(sizes[0])) {scr_printf("ALL PASS\n");probe_log("VU1 ALL PASS\n");}
    }
    // Keep results visible on a physical PS2; do not change VIF/GS state again.
    SleepThread();
    return 0;
}
