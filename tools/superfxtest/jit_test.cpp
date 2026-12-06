// The emitted R5900 words are executed by the checked host machine-code
// model, then compared to the single-op reference decoder. No ROM needed.
#define main unused_hotpath_main
#include "hotpath_diff.cpp"
#undef main
#include <cassert>
#include "sngsujit.h"

static void verify(SNGSU &g, Uint8 *rom, unsigned romSize, Uint8 *ram,
                   unsigned ramSize, Int32 budget, unsigned &runs, unsigned &ops)
{
    Uint8 rom2[1024], ram2[1024];
    assert(romSize<=sizeof(rom2) && ramSize<=sizeof(ram2));
    memcpy(rom2,rom,romSize);memcpy(ram2,ram,ramSize);
    SNGSU ref=g;
    ref.m_pRom=rom2;ref.m_pRomFast=rom2;ref.m_pRam=ref.m_pRamFast=ram2;
    for(unsigned i=0;i<96;++i)
        if(g.m_FastRomBank[i].base)
            ref.m_FastRomBank[i].base=rom2+(g.m_FastRomBank[i].base-rom);
    ref.BindProgramBank();

    Uint32 retired=g.m_Runaway, initial=retired;
    const Int32 left=g.RunNativeBlock(budget,retired);
    const unsigned count=retired-initial;
    if(left==budget) {
        assert(count==0);
    } else {
        assert(count>=3 && left>=0);
        ++runs;ops+=count;
        g.m_Runaway=retired;
        ref.Run(count);
    }
    hash=14695981039346656037ULL;state(g,ram,ramSize);digest(rom,romSize);
    const Uint64 actual=hash;
    hash=14695981039346656037ULL;state(ref,ram2,ramSize);digest(rom2,romSize);
    if(actual!=hash) {
        fprintf(stderr,"JIT mismatch pc=%04x opcode=%02x budget=%d count=%u left=%d\n",
                ref.m_R[15],ref.m_Pipeline,budget,count,left);
        abort();
    }
}

static void warmAndModify()
{
    unsigned runs=0,ops=0;
    // Same PC, same first four bytes, changed operand later in block:
    // stale compiled code must never be used. Also exercise line invalidation.
    for(unsigned trial=0;trial<80;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xbe00;g.m_CacheValid=trial==79?0:~0u;g.m_R[15]=0xbe01;
        g.m_Pipeline=0xf0;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        const Uint8 body[]={0x34,0x12,0xd0,0xf1,(Uint8)(trial<40?0x11:0x77),0x33,0xd1,0x00};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
    }
    assert(runs>=20 && ops>=100);
    printf("JIT cache warm/reuse/modification: %u native blocks, %u retired; PASS\n",runs,ops);
}

static void repeatLoop()
{
    unsigned runs=0,ops=0,repeat=0;
    for(unsigned trial=0;trial<96;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xab00;g.m_CacheValid=~0u;g.m_R[15]=0xab01;
        g.m_R[13]=0xab01;g.m_R[12]=(trial&1)?3:0;
        g.m_R[1]=0xfffe;g.m_R[2]=trial;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        const Uint8 body[]={0xd1,0xd2,0x3c,1,0};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
        repeat+=g.JitRepeatOps();
    }
    assert(repeat>100);
    printf("JIT native LOOP: %u extra guest instructions through native back edge; PASS\n",repeat);
}

static void randomized()
{
    Uint8 rom[1024],ram[1024];
    unsigned runs=0,ops=0;
    Uint32 covered[256]={};
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned mode=0;mode<4;++mode)
    for(unsigned op=0;op<256;++op)
    for(unsigned variant=0;variant<32;++variant) {
        for(auto &v:rom)v=(Uint8)next();
        for(auto &v:ram)v=(Uint8)next();
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CFGR=variant&1?0x20:0;g.m_RAMBR=variant&1;
        g.m_bGo=TRUE;g.m_CBR=variant&2?0:0x8000;g.m_CacheValid=~0u;
        const Uint16 pc=(Uint16)(0x8000+((variant&8)?485:next()%400));
        for(auto &r:g.m_R)r=(Uint16)next();
        g.m_R[15]=pc;g.m_PBR=variant&16?0x70:0;g.BindProgramBank();
        g.m_R[12]=(Uint16)(variant&1?0:2);
        g.m_PipelineFetchClocks=(variant&2?6:2)-speed;
        g.m_bCY=next()&1;g.m_bOV=next()&1;g.WriteZS(next()&1,next()&1);
        g.m_RomBuffer=(Uint8)next();g.m_RomBufValid=TRUE;
        g.m_Color=(Uint8)next();g.m_POR=next()&31;
        if(variant&4) {
            g.m_RomDelay=3;g.m_bRomRead=TRUE;g.m_RomPendingBank=0;
            g.m_RomPendingAddr=(Uint16)next();
        }
        if(variant&8) {
            g.m_RamDelay=3;g.m_RamBufValid=TRUE;
            g.m_RamPendingAddr=next()&1023;g.m_RamPendingData=(Uint8)next();
        }
        // Prefix sequence puts the tested opcode after at least two
        // retirements. Operand/displacement bytes and later opcodes vary.
        const unsigned src=next()&15,dst=next()%14;
        g.m_Pipeline=(Uint8)((variant&1?0xb0:0x20)|src);
        Uint8 body[32];
        memset(body,1,sizeof(body));
        unsigned n=0;
        body[n++]=(Uint8)(0x10|dst);
        if(mode)body[n++]=(Uint8)(0x3c+mode);
        body[n++]=(Uint8)op;
        body[n++]=(Uint8)next();
        body[n++]=(Uint8)next();
        body[n++]=0xd2;body[n++]=0xe3;body[n++]=0x4f;body[n++]=0x00;
        if(variant&2) {
            Uint8 *code=(variant&16)?ram:rom;
            memcpy(code+(pc&1023),body,sizeof(body));
        } else {
            memcpy(g.m_Cache+(Uint16)(pc-g.m_CBR),body,
                   ((Uint16)(pc-g.m_CBR)+sizeof(body)>512)?512-(Uint16)(pc-g.m_CBR):sizeof(body));
        }
        const unsigned before=runs;
        verify(g,rom,sizeof(rom),ram,sizeof(ram),32+next()%96,runs,ops);
        covered[op]+=runs!=before;
    }
    unsigned families=0;for(auto x:covered)families+=x!=0;
    assert(runs>5000 && ops>20000 && families>180);
    printf("JIT randomized: 65536 cases; %u native blocks, %u retired, %u opcode-entry variants; PASS\n",runs,ops,families);
}
int main()
{
    warmAndModify();
    repeatLoop();
#if SNGSU_JIT_FORCE
    randomized();
#endif
}
