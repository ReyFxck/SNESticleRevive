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
        assert(count>=(SNGSU_JIT_FULL?1u:3u) && left>=0);
        ++runs;ops+=count;
        g.m_Runaway=retired;
        Int32 clocks=0;
        for(unsigned i=0;i<count;++i){ref.Run(1);clocks+=ref.m_LastStepClocks;}
        if(clocks!=budget-left){
            fprintf(stderr,"JIT timing mismatch: expected=%d native=%d count=%u\n",clocks,budget-left,count);
            abort();
        }
    }
    hash=14695981039346656037ULL;state(g,ram,ramSize);digest(rom,romSize);
    const Uint64 actual=hash;
    hash=14695981039346656037ULL;state(ref,ram2,ramSize);digest(rom2,romSize);
    if(actual!=hash) {
        fprintf(stderr,"JIT mismatch pc=%04x opcode=%02x budget=%d count=%u left=%d\n",
                ref.m_R[15],ref.m_Pipeline,budget,count,left);
        fprintf(stderr,"plot mode %u por %u color %u X %04x/%04x Y %04x/%04x flags %02x/%02x\n",
                g.m_SCMR,g.m_POR,g.m_Color,g.m_R[1],ref.m_R[1],g.m_R[2],ref.m_R[2],
                g.m_PixFlags[0],ref.m_PixFlags[0]);
        for(unsigned i=0;i<8;++i)fprintf(stderr,"%02x/%02x ",g.m_PixColor[0][i],ref.m_PixColor[0][i]);
        fprintf(stderr,"\n");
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
        // Keep the modified immediate beyond the hint signature and
        // make the trace long enough for normal JIT admission.
        const Uint8 body[]={0x34,0x12,0xd0,0xf1,(Uint8)(trial<40?0x11:0x77),0x33,
                            0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xd1,0xd2,0xd3,0x00};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
    }
    assert(runs>=20 && ops>=100);
    printf("JIT cache warm/reuse/modification: %u native blocks, %u retired; PASS\n",runs,ops);
}

static void repeatDivision()
{
    unsigned cases=0;
    for(Uint32 cost=3;cost<=128;++cost) {
        const Uint32 reciprocal=GsuJit::RepeatReciprocal(cost);
        for(Uint32 n=0;n<=4096;++n) {
            assert(GsuJit::RepeatQuotient(n,cost,reciprocal)==n/cost);
            ++cases;
        }
        // Exercise both signed cycle-budget extremes and the full unsigned
        // arithmetic range, including values just around multiples.
        for(Uint32 n : {0x7fffffffu,0x80000000u,0xffffffffu}) {
            const Uint32 multiple=(n/cost)*cost;
            for(Uint32 value : {n,multiple,multiple-1})
                assert(GsuJit::RepeatQuotient(value,cost,reciprocal)==value/cost);
            cases+=3;
        }
    }
    printf("JIT repeat division: %u exact quotient cases; PASS\n",cases);
}

// Exercise the actual scheduler dispatcher rather than calling one native
// leaf directly. Switch between cold-sized and short slices, and change a
// cached operand from the CPU side while the same loop is still running.
static void slicedDispatch()
{
    unsigned hotHits=0, nativeRuns=0;
    for(unsigned speed=0;speed<2;++speed) {
        Uint8 rom[1024]={},ram[1024]={},rom2[1024]={},ram2[1024]={};
        SNGSU g, ref;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));
        ref.SetMemory(rom2,sizeof(rom2),ram2,sizeof(ram2));
        const Uint8 body[]={0xd1,0xd2,0xd3,0xd4,0xf0,0x34,0x12,
                            0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x05,0xf2,0x01};
        for(SNGSU *chip : {&g,&ref}) {
            chip->Reset();
            chip->m_CLSR=speed;
            chip->m_CBR=0xef00;
            chip->m_CacheValid=~0u;
            chip->m_R[15]=0xef01;
            chip->m_Pipeline=1;
            chip->m_PipelineFetchClocks=2-speed;
            chip->m_bGo=TRUE;
            memset(chip->m_Cache,1,sizeof(chip->m_Cache));
            memcpy(chip->m_Cache+1,body,sizeof(body));
        }
        for(unsigned i=0;i<1200;++i) {
            // R15 and the latched opcode are deliberately left alone:
            // an external write may occur anywhere in the trace.
            if(i==200 || i==700) {
                const Uint8 value=i==200?0x78:0xab;
                // CPU cache writes incorporate the low nine bits of CBR.
                const Uint16 reg=0x3100+((6-(g.m_CBR&511))&511);
                g.WriteReg(reg,value);
                ref.WriteReg(reg,value);
            }
            const Int32 budgets[]={128,1,4,16,64,7,32,96};
            const Int32 budget=budgets[i%8];
            const Int32 nativeLeft=g.RunActiveCycles(budget);
            Int32 refLeft=budget;
            while(refLeft>0 && ref.IsRunning()) {
                ref.Run(1);
                refLeft-=ref.m_LastStepClocks;
            }
            assert(nativeLeft==refLeft && g.IsRunning() && ref.IsRunning());
            hash=14695981039346656037ULL;state(g,ram,sizeof(ram));
            const Uint64 actual=hash;
            hash=14695981039346656037ULL;state(ref,ram2,sizeof(ram2));
            if(actual!=hash) {
                fprintf(stderr,"JIT slice mismatch speed=%u slice=%u budget=%d\n",speed,i,budget);
                abort();
            }
        }
        nativeRuns+=g.JitRuns();
        hotHits+=g.JitHotHits();
    }
    assert(nativeRuns>0 && hotHits>0);
    printf("JIT scheduled slices: 2400 state comparisons, %u native runs, %u hot hits; PASS\n",
           nativeRuns,hotHits);
}

// Persistent byte proofs must survive scheduler slices, but never a
// different chip instance, a reset at the same address, CPU cache writes
// or refill after invalidation. Use identical PCs with differing operands.
static void persistentCacheProof()
{
    unsigned validated=0, samples=0;
    for(unsigned speed=0;speed<2;++speed) {
        Uint8 rom[2][1024]={}, refRom[2][1024]={};
        Uint8 ram[2][1024]={}, refRam[2][1024]={};
        SNGSU chip[2], ref[2];
        auto setup=[&](unsigned n, Uint8 immediate) {
            const Uint8 body[]={0xd1,0xd2,0xd3,0xd4,0xf0,immediate,0x12,
                                0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x05,0xf2,0x01};
            memset(rom[n],1,sizeof(rom[n]));
            memcpy(rom[n]+1,body,sizeof(body));
            memcpy(refRom[n],rom[n],sizeof(rom[n]));
            chip[n].SetMemory(rom[n],1024,ram[n],1024);
            ref[n].SetMemory(refRom[n],1024,refRam[n],1024);
            for(SNGSU *g:{&chip[n],&ref[n]}) {
                g->Reset();g->m_CLSR=speed;g->m_CBR=0xe800;
                g->m_CacheValid=~0u;g->m_R[15]=0xe801;
                g->m_Pipeline=1;g->m_PipelineFetchClocks=2-speed;
                g->m_bGo=TRUE;
                memcpy(g->m_Cache,rom[n],sizeof(g->m_Cache));
            }
        };
        setup(0,0x34);setup(1,0x67);
        for(unsigned i=0;i<640;++i) {
            const unsigned n=(i/80)&1;
            SNGSU &g=chip[n], &r=ref[n];
            // Reset the same live object, with changed code at the same PC.
            if(i==190 || i==510) {
                validated+=g.JitValidatedHits();
                setup(n,(Uint8)(i+speed));
            }
            if(i%80==40) {
                const Uint16 reg=0x3100+((6-(g.m_CBR&511))&511);
                g.WriteReg(reg,(Uint8)(0x99+i));
                r.WriteReg(reg,(Uint8)(0x99+i));
            }
            // Invalidate and refill from the guest ROM (which still has
            // the old immediate rather than the CPU-written cache byte).
            if(i%80==60) {g.FlushCodeCache();r.FlushCodeCache();}
            const Int32 budgets[]={128,64,32,4,7,96,16,1};
            const Int32 budget=budgets[i%8];
            const Int32 left=g.RunActiveCycles(budget);
            Int32 old=budget;
            while(old>0 && r.IsRunning()) {
                r.Run(1);old-=r.m_LastStepClocks;
            }
            assert(left==old && g.IsRunning()==r.IsRunning());
            hash=14695981039346656037ULL;state(g,ram[n],sizeof(ram[n]));
            const Uint64 actual=hash;
            hash=14695981039346656037ULL;state(r,refRam[n],sizeof(refRam[n]));
            if(actual!=hash) {
                fprintf(stderr,"persistent JIT proof mismatch speed=%u chip=%u slice=%u\n",speed,n,i);
                abort();
            }
            ++samples;
        }
        validated+=chip[0].JitValidatedHits()+chip[1].JitValidatedHits();
    }
    assert(validated>0);
    printf("JIT persistent cache proof: %u states, %u validated hits; PASS\n",samples,validated);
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

static void repeatMemory()
{
    unsigned runs=0,ops=0,repeat=0;
    for(unsigned mode=0;mode<3;++mode)
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned trial=0;trial<120;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        for(unsigned i=0;i<1024;++i)ram[i]=(Uint8)(i+trial);
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CBR=0xca00;g.m_CacheValid=~0u;
        g.m_R[15]=g.m_R[13]=(Uint16)(0xca01+mode*64);
        g.m_R[12]=3;g.m_R[1]=(Uint16)(trial*2+1);g.m_R[0]=0x1234;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2-speed;g.m_bGo=TRUE;
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        // NOP / store / load sees that store / INC / LOOP / NOP;
        // second fixture carries a pending byte into the next iteration.
        const Uint8 body0[]={0x31,0x41,0xd1,0x3c,1,0};
        const Uint8 body1[]={0x31,0xd1,0x3c,1,0};
        const Uint8 body2[]={0xd1,0xd2,0x05,0xfc,1,0};
        if(mode==1) {
            g.m_RamDelay=(4+2-speed)-2*(2-speed);
            g.m_RamBufValid=TRUE;g.m_RamPendingAddr=1023;g.m_RamPendingData=0x5a;
        }
        const Uint8 *body=mode==0?body0:mode==1?body1:body2;
        const unsigned len=mode==0?sizeof(body0):mode==1?sizeof(body1):sizeof(body2);
        memcpy(g.m_Cache+1+mode*64,body,len);
        verify(g,rom,sizeof(rom),ram,sizeof(ram),128,runs,ops);
        repeat+=g.JitRepeatOps();
    }
    assert(repeat>1000);
    printf("JIT RAM read/write/steady pending and BRA: %u extra native-loop instructions; PASS\n",repeat);
}

// Two hot cached BRA blocks, outside each other's decode window. Warm
// both entries in one instance, then require a fused native IR pair to
// run, including delayed RAM writes, invalidation of the second half and
// both clock selects. Check each slice against single-op execution.
static void nativeChain()
{
    unsigned compiled=0,runs=0,ops=0,cases=0,sideExits=0,direct=0,directExits=0;
    for(unsigned mode=0;mode<((SNGSU_JIT_CONDITIONAL_CHAIN||SNGSU_JIT_DIRECT_TRACE)?23u:3u);++mode)
    for(unsigned speed=0;speed<2;++speed)
    {
        alignas(4) Uint8 rom[1024],otherRom[1024],ram[1024]={},otherRam[1024]={};
        memset(rom,1,sizeof(rom));
        for(unsigned i=0;i<10;++i){rom[0x20+i]=(Uint8)(0xd2+i%6);rom[0x70+i]=(Uint8)(0xd3+i%5);}
        rom[0x2a]=5;rom[0x2b]=0x70-0x2c;rom[0x2c]=1;
        rom[0x7a]=5;rom[0x7b]=(Uint8)(0x20-0x7c);rom[0x7c]=1;
        if(mode==1 || mode==2 || (mode>=3 && (mode&1)==0)) {rom[0x20]=0x31;rom[0x70]=0x41;}
        if(mode>=3) {
            rom[0x2a]=(Uint8)(6+(mode-3)/2); // All ten Bxx conditions.
            for(unsigned i=0;i<10;++i)rom[0x2d+i]=(Uint8)(0xd6+i%6);
            rom[0x37]=5;rom[0x38]=(Uint8)(0x20-0x39);rom[0x39]=1;
        }
        if(mode==2)rom[0x29]=0x31;
        memcpy(otherRom,rom,sizeof(rom));
        SNGSU g,r;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));
        r.SetMemory(otherRom,sizeof(otherRom),otherRam,sizeof(otherRam));
        for(SNGSU *chip:{&g,&r}) {
            chip->Reset();chip->m_CBR=(Uint16)(0xd000+mode*0x200);
            chip->m_CLSR=speed;chip->m_CacheValid=~0u;
            memcpy(chip->m_Cache,rom,sizeof(chip->m_Cache));
        }
        for(unsigned i=0;i<640;++i) {
            const bool second=i&1;
            // Both cold entries are observed repeatedly, at the precise
            // pending-delay boundary expected after the first BRA.
            for(SNGSU *chip:{&g,&r}) {
                chip->m_R[15]=(Uint16)(chip->m_CBR+(second?0x70:0x20));
                chip->m_Pipeline=1;chip->m_PipelineFetchClocks=2-speed;
                chip->m_bGo=TRUE;chip->m_Sreg=chip->m_Dreg=0;chip->m_bAlt1=chip->m_bAlt2=chip->m_bB=FALSE;chip->m_R[1]=0x100;
                if(mode>=3) {
                    static const Uint16 seeds[]={0,0xfffe,0x7ffe,0xfffd};
                    chip->m_R[5]=seeds[(i>>1)&3];
                    chip->m_bCY=(i>>3)&1;chip->m_bOV=(i>>4)&1;
                }
                // Store has one byte pending; BRA consumes two fetches.
                chip->m_RamDelay=mode==2 && second?(6-speed)-2*(2-speed):0;
                chip->m_RamBufValid=chip->m_RamDelay!=0;
                chip->m_RamPendingAddr=0x101;chip->m_RamPendingData=0x67;
            }
            if(i==320){
                const Uint16 address=(Uint16)(0x3100+((0x75-(g.m_CBR&511))&511));
                g.WriteReg(address,0xe5);r.WriteReg(address,0xe5);
            }
            if(i==480){g.FlushCodeCache();r.FlushCodeCache();}
            const Int32 budget=128;
            const Int32 left=g.RunActiveCycles(budget);
            Int32 old=budget;
            while(old>0 && r.IsRunning()){r.Run(1);old-=r.m_LastStepClocks;}
            assert(left==old && g.IsRunning()==r.IsRunning());
            hash=14695981039346656037ULL;state(g,ram,sizeof(ram));
            const Uint64 actual=hash;
            hash=14695981039346656037ULL;state(r,otherRam,sizeof(otherRam));
            if(actual!=hash){
                fprintf(stderr,"native chain mismatch mode=%u speed=%u slice=%u\n",mode,speed,i);
                abort();
            }
            ++cases;
        }
        compiled+=g.JitChainCompiles();runs+=g.JitChainRuns();ops+=g.JitChainRetired();sideExits+=g.JitChainSideExits();direct+=g.JitDirectRuns();directExits+=g.JitDirectSideExits();
    }
    assert(compiled>0 && runs>0 && ops>100);
    if(SNGSU_JIT_CONDITIONAL_CHAIN)assert(sideExits>0);
    if(SNGSU_JIT_DIRECT_TRACE)assert(direct>0 && directExits>0);
    printf("JIT native linked IR: %u slices, %u builds, %u runs, %u retired, %u side exits, %u direct joins, %u direct exits; PASS\n",cases,compiled,runs,ops,sideExits,direct,directExits);
}

// Conditional self-loop: NOP / DEC R1 / BNE back to entry. The native
// leaf must iterate until the condition fails or the slice budget ends,
// retiring exactly the reference instruction/clock count either way.
static void condSelfLoop()
{
    unsigned runs=0,ops=0,repeat=0;
    for(unsigned trial=0;trial<96;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xab00;g.m_CacheValid=~0u;g.m_R[15]=0xab01;
        g.m_R[1]=(trial&1)?100:5; // budget-limited vs condition-limited
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        const Uint8 body[]={0xe1,0x08,0xfd,1,0};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
        repeat+=g.JitRepeatOps();
    }
    if(SNGSU_JIT_LINK)assert(repeat>100);
    printf("JIT conditional self-loop: %u extra native-loop instructions; PASS\n",repeat);
}

// Lazy link: successor B is too short for standalone admission and is
// never entered on its own (slice budget ends exactly after B). The
// link must compile B on demand and join A+B without the dispatcher.
static void lazyLink()
{
    unsigned chainRuns=0,chainOps=0,cases=0;
    for(unsigned speed=0;speed<2;++speed) {
        alignas(4) Uint8 rom[1024],otherRom[1024],ram[1024]={},otherRam[1024]={};
        memset(rom,1,sizeof(rom));
        for(unsigned i=0;i<10;++i)rom[0x20+i]=(Uint8)(0xd2+i%6);
        rom[0x2a]=5;rom[0x2b]=0x70-0x2c;rom[0x2c]=1;
        for(unsigned i=0;i<5;++i)rom[0x70+i]=(Uint8)(0xd3+i%5);
        rom[0x75]=5;rom[0x76]=(Uint8)(0x20-0x77);rom[0x77]=1;
        memcpy(otherRom,rom,sizeof(rom));
        SNGSU g,r;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));
        r.SetMemory(otherRom,sizeof(otherRom),otherRam,sizeof(otherRam));
        for(SNGSU *chip:{&g,&r}) {
            chip->Reset();chip->m_CBR=0xd000;chip->m_CLSR=speed;
            chip->m_CacheValid=~0u;
            memcpy(chip->m_Cache,rom,sizeof(chip->m_Cache));
        }
        const Int32 budget=(26+16)/(speed+1); // exactly A+B at this clock
        for(unsigned i=0;i<200;++i) {
            for(SNGSU *chip:{&g,&r}) {
                chip->m_R[15]=0xd020;chip->m_Pipeline=1;
                chip->m_PipelineFetchClocks=2-speed;chip->m_bGo=TRUE;
                chip->m_Sreg=chip->m_Dreg=0;
                chip->m_bAlt1=chip->m_bAlt2=chip->m_bB=FALSE;
            }
            const Int32 left=g.RunActiveCycles(budget);
            Int32 old=budget;
            while(old>0 && r.IsRunning()){r.Run(1);old-=r.m_LastStepClocks;}
            assert(left==old && g.IsRunning()==r.IsRunning());
            hash=14695981039346656037ULL;state(g,ram,sizeof(ram));
            const Uint64 actual=hash;
            hash=14695981039346656037ULL;state(r,otherRam,sizeof(otherRam));
            assert(actual==hash);
            ++cases;
        }
        chainRuns+=g.JitChainRuns();chainOps+=g.JitChainRetired();
    }
    if(SNGSU_JIT_LINK)assert(chainRuns>0 && chainOps>100);
    printf("JIT lazy link: %u slices, %u joined runs, %u retired; PASS\n",
           cases,chainRuns,chainOps);
}

static void branchTrace()
{
    unsigned runs=0,ops=0;
    for(unsigned trial=0;trial<100;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xac00;g.m_CacheValid=~0u;g.m_R[15]=0xac01;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        const Uint8 body[]={0xd1,5,4,0xa2,0,0,0,0x7f,0xd3,0xd4,0xd5,
                            0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xd1,0xd2,0};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),trial&1?8:64,runs,ops);
    }
    assert(ops>100);
    printf("JIT forward BRA trace including immediate delay slot: %u retired; PASS\n",ops);
}

static void plotInteriorCases()
{
    unsigned runs=0,ops=0;
    for(unsigned mode=0;mode<4;++mode)
    for(unsigned por=0;por<32;++por)
    for(unsigned x=0;x<8;++x)
    for(unsigned variant=0;variant<8;++variant) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xcd00;g.m_CacheValid=~0u;g.m_R[15]=0xcd01;
        g.m_Pipeline=0x4c;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        g.m_R[1]=0xfff0+x;g.m_R[2]=0x12a1+(variant&1);
        g.m_SCMR=mode;g.m_POR=por;
        const Uint8 colors[]={0,0x10,0x01,0xab,0xff,0x80,0x08,0x37};
        g.m_Color=colors[variant];
        g.m_PixOffset[0]=(Uint16)(((g.m_R[2]&255)*32)+((g.m_R[1]&255)>>3));
        if(variant==7)g.m_PixOffset[0]++;
        g.m_PixFlags[0]=variant==6?0xfe:0x20;
        memset(g.m_PixColor,0x5a,sizeof(g.m_PixColor));
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        const Uint8 body[]={0xd2,0xd3,0x01,0xd4,0xd5,0xd6,0xd7,0};
        memcpy(g.m_Cache+1,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
    }
    assert(runs>1000);
    printf("JIT PLOT interior: %u native blocks, %u guest instructions; PASS\n",runs,ops);
}

// Mid/multiple PLOT in one leaf (SNGSU_JIT_PLOT_MID): same open line, no
// completion/flush, R1/R2 untouched by other ops. Crossing, completing,
// offset-mismatch and XY-writing variants must fall back or truncate with
// identical guest state either way.
static void plotMidCases()
{
    unsigned runs=0,ops=0;
    static const Uint8 bodies[][12]={
        {0xd3,0xd4,0x4c,0x4c,0x4c,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0xd3,0x4c,0xd4,0x4c,0x4c,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0xd1,0x4c,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0x4c,0x4c,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        // Prefixed R1/R2 writes before PLOT: leaf must truncate at PLOT.
        {0x21,0x53,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0x12,0x53,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0x25,0x11,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0x21,0xb5,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00,0x00},
        {0x21,0x3d,0x9f,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0x00},
    };
    for(unsigned kind=0;kind<9;++kind)
    for(unsigned mode=0;mode<4;++mode)
    for(unsigned por=0;por<32;por+=5)
    for(unsigned x=0;x<8;++x)
    for(unsigned variant=0;variant<6;++variant)
    for(unsigned trial=0;trial<3;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xcd00;g.m_CacheValid=~0u;g.m_R[15]=0xcd01;
        g.m_Pipeline=kind==3?0x4c:0x01;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        g.m_R[1]=(variant==5?0xfff8:0x1200)+x;g.m_R[2]=0x12a1+(variant&1);
        g.m_R[3]=8;g.m_R[5]=(Uint16)(g.m_R[1]+8);g.m_R[6]=0x4000;
        g.m_SCMR=mode;g.m_POR=por;
        const Uint8 colors[]={0,0x10,0x01,0xab,0xff,0x37};
        g.m_Color=colors[variant];
        g.m_PixOffset[0]=(Uint16)(((g.m_R[2]&255)*32)+((g.m_R[1]&255)>>3));
        if(variant==4)g.m_PixOffset[0]++;
        g.m_PixFlags[0]=variant==3?0xf8:variant==2?0xfe:0x20;
        memset(g.m_PixColor,0x5a,sizeof(g.m_PixColor));
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        memcpy(g.m_Cache+1,bodies[kind],sizeof(bodies[kind]));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),96,runs,ops);
    }
    if(SNGSU_JIT_PLOT_MID)assert(runs>500 && ops>5000);
    printf("JIT PLOT mid/multiple (flag=%d): %u native blocks, %u guest instructions; PASS\n",
           SNGSU_JIT_PLOT_MID,runs,ops);
}

// Store cost model: STB only queues its byte (no latency wait), while
// STW and SBK (which ignores ALT1) wait one bus latency for byte one.
static void storeCostCases()
{
    unsigned runs=0,ops=0;
    static const Uint8 bodies[][12]={
        {0x3d,0x31,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0x00,0x00}, // STB
        {0x3d,0x90,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0x00,0x00}, // SBK+ALT1
        {0x3f,0x90,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0x00,0x00}, // SBK+ALT3
        {0x31,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x00,0x00}, // STW
        {0x90,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x00,0x00}, // SBK
    };
    for(unsigned kind=0;kind<5;++kind)
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned trial=0;trial<24;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xcd00;g.m_CacheValid=~0u;g.m_R[15]=0xcd01;
        g.m_Pipeline=0x01;g.m_PipelineFetchClocks=speed?1:2;g.m_bGo=TRUE;
        g.m_CLSR=(Uint8)speed;
        g.m_R[0]=0x12a5;g.m_R[1]=0x0100;g.m_LastRamAddr=0x0100;
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        memcpy(g.m_Cache+1,bodies[kind],sizeof(bodies[kind]));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),96,runs,ops);
    }
    // Admission varies by config (slice/FULL); timing equality is the assert in verify().
    printf("JIT store cost STB/SBK/STW: %u native blocks, %u guest instructions; PASS\n",runs,ops);
}

// Generational arena reset: many distinct leaves overflow a small arena
// (test config) or simply compile in a normal one; native execution must
// keep working with identical state after every generation change.
static void arenaGenerations()
{
    unsigned runs=0,ops=0;
    for(unsigned trial=0;trial<2400;++trial) {
        const unsigned variant=trial/24; // repeat: admission warm-up + cooldown
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0x5a00;g.m_CacheValid=~0u;
        const unsigned off=1+(variant%30)*16;
        g.m_R[15]=(Uint16)(0x5a00+off);
        g.m_Pipeline=0xf0;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        const Uint8 body[]={0x34,(Uint8)variant,0xd0,0xf1,(Uint8)(variant>>3),0x33,
                            0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xd1,0x00};
        memcpy(g.m_Cache+off,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),64,runs,ops);
    }
    assert(runs>50 && ops>500);
    printf("JIT arena generations: %u native blocks, %u retired; PASS\n",runs,ops);
}

// Delay slots carry real work (R15 store after jr, commit store after the
// repeat bne and after the side-exit guard) and a repeat leaf touching
// more registers than host slots pins the hottest subset across iterations.
static void delaySlotsAndPinning()
{
    struct State {
        Uint16 reg[16]; Int32 zs; Uint8 cy,ov;
        Uint32 mask; Uint8 bank; Uint16 last; Uint8 rom,color,por;
        Int32 delay; Uint8 valid; Uint32 addr; Uint8 data;
        Uint8 scmr,pixColor[8],pixFlags;
    };
    const GsuJit::Layout layout={offsetof(State,reg),offsetof(State,zs),offsetof(State,cy),
        offsetof(State,ov),offsetof(State,mask),offsetof(State,bank),offsetof(State,last),
        offsetof(State,rom),offsetof(State,color),offsetof(State,por),offsetof(State,delay),
        offsetof(State,valid),offsetof(State,addr),offsetof(State,data),
        offsetof(State,scmr),offsetof(State,pixColor),offsetof(State,pixFlags)};
    // Plain leaf: jr ra followed by the R15 store, not a NOP.
    {
        const Uint8 body[]={0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0x00};
        GsuJit::Plan p;
        assert(GsuJit::Decode(p,1,body,sizeof(body),0x100,{0,0,0,0,0},
                              2,2,64,2,false,true,true,true,GsuJit::MaxOps));
        GsuJit::Compiler c(layout);assert(c.finish(p,6,false));
        assert(c.code[c.size-2]==0x03e00008u); // jr ra
        assert((c.code[c.size-1]>>26)==0x29);  // sh in delay slot
        State s={};s.reg[15]=0x100;
        GsuJit::ExecuteWords(c.code,c.size,&s,sizeof(s),nullptr,0,1);
        assert(s.reg[1]==1 && s.reg[8]==1 && s.reg[15]==p.pc);
    }
    // Repeat LOOP touching R1..R10+R12+R13 (>7 slots): partial pinning,
    // bne delay slot is a commit store, results exact after 5 iterations.
    {
        const Uint8 body[]={0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0x3c,0x00};
        GsuJit::Plan p;
        assert(GsuJit::Decode(p,1,body,sizeof(body),0x100,{0,0,0,0,0},
                              2,2,128,2,false,true,true,true,GsuJit::MaxOps));
        GsuJit::Compiler c(layout);assert(c.finish(p,6,true));
        unsigned bneDelay=0;
        for(unsigned i=0;i+1<c.size;++i)
            if((c.code[i]>>26)==5 && c.code[i+1])bneDelay=c.code[i+1];
        assert(bneDelay && (bneDelay>>26)==0x29);
        State s={};s.reg[12]=5;s.reg[13]=0x100;s.reg[15]=0x100;
        GsuJit::ExecuteWords(c.code,c.size,&s,sizeof(s),nullptr,0,5);
        for(unsigned n=1;n<=10;++n)assert(s.reg[n]==5);
        assert(s.reg[12]==0 && s.reg[15]==p.pc);
    }
    printf("JIT delay slots + partial repeat pinning: PASS\n");
}

#if SNGSU_JIT_WIDE
// A known long entry must not hide a valid shorter budget, nor should
// compiling the short entry replace the long one for future long slices.
static void alternateBudgetHints()
{
    unsigned runs=0,ops=0,hot=0,longOps=0,shortOps=0;
    for(unsigned phase=0;phase<3;++phase)
    for(unsigned trial=0;trial<64;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xa400;g.m_CacheValid=~0u;g.m_R[15]=0xa401;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        memset(g.m_Cache,0xd1,512);g.m_Cache[28]=0;
        const Int32 budget=phase==0 || (phase==2 && (trial&1))?64:32; // short leaf still above profit gate
        const unsigned prior=ops;
        verify(g,rom,sizeof(rom),ram,sizeof(ram),budget,runs,ops);
        if(phase==2) {
            assert(g.JitHotHits()==1);
            ++hot;
            if(budget==64)longOps+=ops-prior;else shortOps+=ops-prior;
        }
    }
    assert(hot==64 && longOps>shortOps && shortOps>0);
    printf("JIT alternate budget hints: %u direct hits, long/short retired=%u/%u; PASS\n",hot,longOps,shortOps);
}

// R14 is a timed event, not an ordinary register write. Exercise all
// terminal write families, existing ROM delay, and cached/uncached code.
static void terminalRomWrites()
{
    unsigned runs=0,ops=0;
    const Uint8 tail[][5]={{0xde,1,0,0,0},{0xee,1,0,0,0},
        {0xae,0x73,1,0,0},{0xfe,0x34,0x12,1,0},
        {0x22,0x1e,1,0,0},{0x1e,0x51,1,0,0},
        {0x3d,0xae,0x14,1,0},{0x1e,0xef,1,0,0}};
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned cached=0;cached<2;++cached)
    for(unsigned kind=0;kind<8;++kind)
    for(unsigned trial=0;trial<96;++trial) {
        Uint8 rom[1024],ram[1024];
        for(auto &v:rom)v=(Uint8)next();for(auto &v:ram)v=(Uint8)next();
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CBR=cached?0x8100:0x4000;g.m_CacheValid=~0u;
        g.m_R[15]=(Uint16)(0x8101+kind*32);g.m_R[14]=(Uint16)next();g.m_Pipeline=1;
        g.m_PipelineFetchClocks=(cached?2:6)-speed;g.m_bGo=TRUE;
        g.m_R[1]=3;g.m_RomBufValid=TRUE;g.m_RomBuffer=0x72;
        if(trial&16){g.m_RomDelay=5;g.m_RomPendingAddr=0x123;g.m_bRomRead=TRUE;}
        Uint8 *body=(cached?g.m_Cache+1:rom+0x101)+kind*32;
        memset(body,1,32);
        const Uint8 prefix[]={0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda};
        memcpy(body,prefix,sizeof(prefix));memcpy(body+sizeof(prefix),tail[kind],5);
        verify(g,rom,sizeof(rom),ram,sizeof(ram),128,runs,ops);
    }
    assert(runs>500);printf("JIT terminal R14 timed writes: %u native blocks, %u retired; PASS\n",runs,ops);
}

#if SNGSU_JIT_ROM_REGION
static void romRegions()
{
    unsigned runs=0,ops=0,regionRuns=0,regionOps=0;
    // Multiple overlapping R14 requests; immediate and delayed GETB,
    // signed/merged reads, GETC, multiply delay, and a final pending event.
    const Uint8 body[]={0xde,0xef,0xde,0x3d,0xef,0x2e,0x11,0x3e,0xef,
        0xde,0xdf,0x3f,0xef,0xde,0xde,0x9f,0xef,0x2e,0x11,0xde,0,1};
    for(unsigned cached=0;cached<2;++cached)
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned delay=0;delay<=6-speed;++delay)
    for(unsigned trial=0;trial<96;++trial) {
        Uint8 rom[1024],ram[1024];
        for(auto &v:rom)v=(Uint8)next();for(auto &v:ram)v=(Uint8)next();
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CBR=cached?0x9000:0x4000;g.m_CacheValid=~0u;
        g.m_R[15]=(Uint16)((cached?0x9001:0x9201)+delay*32);g.m_Pipeline=0xef;
        g.m_PipelineFetchClocks=(cached?2:6)-speed;g.m_bGo=TRUE;
        g.m_ROMBR=(trial&1)?0x40:0x00;
        g.m_R[14]=(trial&2)?0xffff:(Uint16)next();
        g.m_RomBuffer=next();g.m_RomBufValid=!delay || (trial&4);
        g.m_RomDelay=delay;g.m_bRomRead=delay!=0;
        g.m_RomPendingBank=g.m_ROMBR;g.m_RomPendingAddr=(Uint16)next();
        g.m_POR=trial&31;g.m_CFGR=trial&32;
        Uint8 *code=cached?g.m_Cache+1+delay*32:rom+(g.m_R[15]&1023);
        memcpy(code,body,sizeof(body));
        verify(g,rom,sizeof(rom),ram,sizeof(ram),128,runs,ops);
        regionRuns+=g.JitRomRegionRuns();regionOps+=g.JitRomRegionRetired();
    }
    assert(regionRuns>100 && regionOps>regionRuns*10);
    printf("JIT timed ROM regions: %u native regions, %u retired; PASS\n",regionRuns,regionOps);
}
#endif

// Pending writes are allowed across immutable ROM fetches, never across
// writable program RAM. All bus clocks and the pending final byte match.
static void uncachedRamEvents()
{
    unsigned runs=0,ops=0;
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned bank=0;bank<2;++bank)
    for(unsigned delay=1;delay<=5;++delay)
    for(unsigned trial=0;trial<64;++trial) {
        Uint8 rom[1024],ram[1024];
        for(auto &v:rom)v=(Uint8)next();for(auto &v:ram)v=(Uint8)next();
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CBR=0x4000;g.m_PBR=bank?0x70:0;g.BindProgramBank();
        g.m_R[15]=(Uint16)(0x8101+delay*32);g.m_Pipeline=0x31;g.m_PipelineFetchClocks=6-speed;g.m_bGo=TRUE;
        g.m_R[0]=0x3456;g.m_R[1]=0x20;g.m_R[2]=0x36;g.m_RAMBR=trial&1;
        g.m_RamDelay=delay;g.m_RamBufValid=TRUE;g.m_RamPendingAddr=0x22;
        g.m_RamPendingData=0x22;g.m_RomBufValid=TRUE;
        const Uint8 body[]={0xd1,0x31,0xd1,0x41,0xd2,0x32,0x42,0xd3,0xd4,1,0};
        memcpy((bank?ram:rom)+0x101+delay*32,body,sizeof(body));
        const unsigned before=runs;
        verify(g,rom,sizeof(rom),ram,sizeof(ram),128,runs,ops);
        if(bank)assert(runs==before);
    }
    {
        alignas(16) Uint8 shared[1024]={};
        SNGSU g;g.SetMemory(shared,sizeof(shared),shared+128,512);g.Reset();
        g.m_CBR=0x4000;g.m_PBR=0;g.BindProgramBank();g.m_R[15]=0x91a1;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=6;g.m_bGo=TRUE;
        g.m_RamDelay=3;g.m_RamBufValid=TRUE;
        memset(shared+0x1a1,1,32);
        Uint32 retired=0;
        for(unsigned i=0;i<32;++i)assert(g.RunNativeBlock(128,retired)==128 && retired==0);
    }
    assert(runs>100);printf("JIT immutable ROM / pending RAM events: %u native blocks, %u retired; PASS\n",runs,ops);
}
#endif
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

// FULL terminal side effects: STOP/CACHE/LJMP/RAMB/ROMB/RPIX/write-R15
// end a native leaf; the dispatcher applies the architectural effect.
// Differential against the interpreter, including total clocks.
static void terminalCases()
{
    unsigned runs=0,ops=0;
    static const Uint8 bodies[][12]={
        {0xd3,0xd4,0x00,0x01,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc}, // STOP
        {0xd3,0xd4,0x02,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc,0x00}, // CACHE
        {0x3d,0x9d,0xd3,0x00,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc}, // LJMP R5
        {0x3e,0xdf,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x00}, // RAMB
        {0x3d,0x3e,0xdf,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0x00}, // ROMB
        {0x3d,0x4c,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x00}, // RPIX
        {0xff,0x00,0xc0,0xd3,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0x00}, // IWT R15
        {0x23,0x1f,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc,0x00}, // MOVE R15,R3
        {0x1f,0x53,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc,0x00}, // TO R15; ADD R3
    };
    for(unsigned kind=0;kind<9;++kind)
    for(unsigned off=0;off<16;off+=5)
    for(unsigned trial=0;trial<4;++trial) {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0xcd00;g.m_CacheValid=~0u;g.m_R[15]=(Uint16)(0xcd01+off);
        g.m_Pipeline=bodies[kind][0];g.m_PipelineFetchClocks=2;g.m_bGo=TRUE;
        g.m_R[0]=kind==2?0xc000:1;g.m_R[3]=0xc100;g.m_R[5]=8;
        g.m_R[1]=3;g.m_R[2]=4;g.m_SCMR=1;g.m_Color=0xab;
        g.m_PixOffset[0]=(4*32);g.m_PixFlags[0]=0x20;
        memset(g.m_PixColor,0x5a,sizeof(g.m_PixColor));
        memset(g.m_Cache,1,sizeof(g.m_Cache));
        memcpy(g.m_Cache+1+off,bodies[kind]+1,sizeof(bodies[kind])-1);
        verify(g,rom,sizeof(rom),ram,sizeof(ram),96,runs,ops);
    }
    if(SNGSU_JIT_FULL_TERMINAL)assert(runs>100);
    printf("JIT FULL terminals: %u native blocks, %u guest instructions; PASS\n",runs,ops);
}
int main()
{
    repeatDivision();
    delaySlotsAndPinning();
    warmAndModify();
    slicedDispatch();
    persistentCacheProof();
    repeatLoop();
    repeatMemory();
    nativeChain();
    condSelfLoop();
    lazyLink();
    branchTrace();
    plotInteriorCases();
    plotMidCases();
    storeCostCases();
    terminalCases();
#if SNGSU_JIT_WIDE
    alternateBudgetHints();
    terminalRomWrites();
#if SNGSU_JIT_ROM_REGION
    romRegions();
#endif
    uncachedRamEvents();
#endif
#if SNGSU_JIT_FORCE
    randomized();
#endif
    arenaGenerations(); // last: a generation reset clears hints/cooldowns
}
