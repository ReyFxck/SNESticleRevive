/*
 * NEC uPD7725 instruction semantics adapted from ares:
 * https://github.com/ares-emulator/ares/tree/99a40a48677075c4b6b120ef69c656fe48fbed98/ares/component/processor/upd96050
 * Fixed-width PS2 adapter, scheduling and firmware loading: SNESticle Revive.
 *
 * ares
 *
 * Copyright (c) 2004-2025 ares team, Near et al
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "sndsp4.h"
#include <string.h>

SNDSP4::SNDSP4() : crc(0), loaded(false)
{
    SetPAL(false);
    Reset();
}

static Uint32 DSP4CRC(const Uint8 *bytes, Uint32 size)
{
    Uint32 hash = 0xffffffffu;
    for (Uint32 i = 0; i < size; ++i) {
        hash ^= bytes[i];
        for (int b = 0; b < 8; ++b)
            hash = (hash >> 1) ^ (0xedb88320u & (0u - (hash & 1)));
    }
    return ~hash;
}

bool SNDSP4::IsKnownFirmware(const Uint8 *bytes, Uint32 size)
{
    // Canonical split CRCs from libretro-database/dat/System.dat.
    // Validate both halves independently; a DSP1/2/3 or old byte-order
    // dump has the same total length but is not interchangeable.
    return bytes && size == FirmwareBytes &&
        DSP4CRC(bytes, ProgramBytes) == 0x14b77ae3u &&
        DSP4CRC(bytes + ProgramBytes, DataBytes) == 0xefa8b9b2u;
}

bool SNDSP4::LoadFirmware(const Uint8 *bytes, Uint32 size)
{
    UnloadFirmware();
    if (!bytes || size != FirmwareBytes) return false;
    // Canonical little-endian uPD7725 dump: 2048 24-bit opcodes,
    // followed by 1024 16-bit data ROM words. Reject blank dumps.
    Uint32 diff = 0;
    for (Uint32 i = 0; i < size; ++i)
        diff |= bytes[i] ^ bytes[0];
    if (!diff) return false;
    for (Uint32 i = 0; i < 2048; ++i)
        programROM[i] = bytes[i*3] | (Uint32(bytes[i*3+1]) << 8) |
            (Uint32(bytes[i*3+2]) << 16);
    for (Uint32 i = 0; i < 1024; ++i)
        dataROM[i] = bytes[ProgramBytes+i*2] | (Uint16(bytes[ProgramBytes+i*2+1]) << 8);
    crc = DSP4CRC(bytes, size);
    loaded = true;
    Reset();
    return true;
}

void SNDSP4::UnloadFirmware()
{
    loaded = false;
    crc = 0;
    Reset();
}

void SNDSP4::SetPAL(bool pal)
{
    // 7.6 MHz uPD7725 against regional SNES master oscillator.
    // Reduced fractions fit 32-bit multiplication for one scanline.
    numerator = pal ? 760000u : 950000u;
    denominator = pal ? 2128137u : 2684659u;
    phase = 0;
}

void SNDSP4::Reset()
{
    memset(&regs, 0, sizeof(regs));
    memset(&flags, 0, sizeof(flags));
    memset(dataRAM, 0, sizeof(dataRAM));
    phase = instructions = idle = 0;
}

void SNDSP4::RunMasterCycles(Uint32 clocks)
{
    if (!loaded) return;
    while (clocks) {
        const Uint32 part = clocks > 1364 ? 1364 : clocks;
        clocks -= part;
        phase += part * numerator;
        Uint32 count = phase / denominator;
        phase %= denominator;
        while (count) {
            const Uint32 oldPC = regs.pc;
            const Uint32 op = programROM[oldPC];
            exec();
            ++instructions;
            --count;
            // A taken self-branch has no observable effects except the
            // multiplier update already performed by exec(). The SNES
            // cannot change its condition until the next synchronized access.
            if ((op >> 22) == 2 && regs.pc == oldPC) {
                const Uint32 branch = (op >> 13) & 511;
                // Exclude calls (which change SP) and allow only branches.
                if (branch != 0x140 && branch != 0x141) {
                    idle += count;
                    break;
                }
            }
        }
    }
}

Uint8 SNDSP4::ReadStatus(Uint32)
{
    return loaded ? (Uint8)((Uint32)regs.sr >> 8) : 0x80;
}
Uint8 SNDSP4::ReadData(Uint32)
{
    if (!loaded) return 0xff;
    if (!regs.sr.drc && !regs.sr.drs) {
        regs.sr.drs = true;
        return (Uint8)regs.dr;
    }
    const bool high = !regs.sr.drc;
    regs.sr.rqm = false;
    if (!regs.sr.drc) regs.sr.drs = false;
    return high ? (Uint8)(regs.dr >> 8) : (Uint8)regs.dr;
}
void SNDSP4::WriteData(Uint32, Uint8 data)
{
    if (!loaded) return;
    if (!regs.sr.drc && !regs.sr.drs) {
        regs.sr.drs = true;
        regs.dr = (regs.dr & 0xff00) | data;
        return;
    }
    regs.dr = regs.sr.drc ? ((regs.dr & 0xff00) | data) :
        ((regs.dr & 0x00ff) | (Uint16(data) << 8));
    regs.sr.rqm = false;
    if (!regs.sr.drc) regs.sr.drs = false;
}

void SNDSP4::exec() {
  Uint32 opcode = programROM[regs.pc];
  regs.pc = (regs.pc + 1) & 0x7ff;
  switch(opcode >> 22) {
  case 0: execOP(opcode); break;
  case 1: execRT(opcode); break;
  case 2: execJP(opcode); break;
  case 3: execLD(opcode); break;
  }

  Int32 result = (Int32(regs.k) - (regs.k & 0x8000 ? 65536 : 0)) *
      (Int32(regs.l) - (regs.l & 0x8000 ? 65536 : 0));  //sign + 30-bit result
  regs.m = (Uint16)((result < 0 ? (result + 1) / 32768 - 1 : result / 32768));  //store sign + top 15-bits
  regs.n = (Uint16)((Uint32)result << 1);  //store low 15-bits + zero
}

void SNDSP4::execOP(Uint32 opcode) {
  Uint32 pselect = (opcode >> 20) & 3;  //P select
  Uint32 alu     = (opcode >> 16) & 15;  //ALU operation mode
  Uint32 asl     = (opcode >> 15) & 1;  //accumulator select
  Uint32 dpl     = (opcode >> 13) & 3;  //DP low modify
  Uint32 dphm    = (opcode >>  9) & 15;  //DP high XOR modify
  Uint32 rpdcr   = (opcode >>  8) & 1;  //RP decrement
  Uint32 src     = (opcode >>  4) & 15;  //move source
  Uint32 dst     = (opcode >>  0) & 15;  //move destination

  Uint16 idb = 0;
  switch(src) {
  case  0: idb = regs.trb; break;
  case  1: idb = regs.a; break;
  case  2: idb = regs.b; break;
  case  3: idb = regs.tr; break;
  case  4: idb = regs.dp; break;
  case  5: idb = regs.rp; break;
  case  6: idb = dataROM[regs.rp]; break;
  case  7: idb = 0x8000 - flags.a.s1; break;  //ASL ignored; always SA1
  case  8: idb = regs.dr; regs.sr.rqm = 1; break;
  case  9: idb = regs.dr; break;
  case 10: idb = regs.sr; break;
  case 11: idb = regs.si; break;  //MSB
  case 12: idb = regs.si; break;  //LSB
  case 13: idb = regs.k; break;
  case 14: idb = regs.l; break;
  case 15: idb = dataRAM[regs.dp]; break;
  }

  if(alu) {
    Uint16 p = 0, q = 0, r = 0;
    Flag flag;
    bool c = false;

    switch(pselect) {
    case 0: p = dataRAM[regs.dp]; break;
    case 1: p = idb; break;
    case 2: p = regs.m; break;
    case 3: p = regs.n; break;
    }

    switch(asl) {
    case 0: q = regs.a; flag = flags.a; c = flags.b.c; break;
    case 1: q = regs.b; flag = flags.b; c = flags.a.c; break;
    }

    switch(alu) {
    case  1: r = q | p; break;                //OR
    case  2: r = q & p; break;                //AND
    case  3: r = q ^ p; break;                //XOR
    case  4: r = q - p; break;                //SUB
    case  5: r = q + p; break;                //ADD
    case  6: r = q - p - c; break;            //SBB
    case  7: r = q + p + c; break;            //ADC
    case  8: r = q - 1; p = 1; break;         //DEC
    case  9: r = q + 1; p = 1; break;         //INC
    case 10: r = ~q; break;                   //CMP
    case 11: r = (q >> 1) | (q & 0x8000); break;  //SHR1 (ASR)
    case 12: r = q << 1 | c; break;           //SHL1 (ROL)
    case 13: r = q << 2 | 3; break;           //SHL2
    case 14: r = q << 4 | 15; break;          //SHL4
    case 15: r = q << 8 | q >> 8; break;      //XCHG
    }

    flag.z = r == 0;
    flag.s0 = r & 0x8000;
    if(!flag.ov1) flag.s1 = flag.s0;

    switch(alu) {

    case  1:    //OR
    case  2:    //AND
    case  3:    //XOR
    case 10:    //CMP
    case 13:    //SHL2
    case 14:    //SHL4
    case 15: {  //XCHG
      flag.ov0 = 0;
      flag.ov1 = 0;
      flag.c = 0;
      break;
    }

    case  4:    //SUB
    case  5:    //ADD
    case  6:    //SBB
    case  7:    //ADC
    case  8:    //DEC
    case  9: {  //INC
      Uint16 carries = q ^ p ^ r;
      Uint16 overflow = (q ^ r) & (p ^ (alu & 1 ? r : q));
      flag.ov0 = overflow & 0x8000;
      flag.ov1 = flag.ov0 & flag.ov1 ? flag.s0 == flag.s1 : flag.ov0 | flag.ov1;
      flag.c = (carries ^ overflow) & 0x8000;
      break;
    }

    case 11: {  //SHR1 (ASR)
      flag.ov0 = 0;
      flag.ov1 = 0;
      flag.c = q & 1;
      break;
    }

    case 12: {  //SHL1 (ROL)
      flag.ov0 = 0;
      flag.ov1 = 0;
      flag.c = q >> 15;
      break;
    }

    }

    switch(asl) {
    case 0: regs.a = r; flags.a = flag; break;
    case 1: regs.b = r; flags.b = flag; break;
    }
  }

  execLD(idb << 6 | dst);

  if(dst != 4) {  //if LD does not write to DP
    switch(dpl) {
    case 1: regs.dp = (regs.dp & 0xf0) + ((regs.dp + 1) & 0x0f); break;  //DPINC
    case 2: regs.dp = (regs.dp & 0xf0) + ((regs.dp - 1) & 0x0f); break;  //DPDEC
    case 3: regs.dp = (regs.dp & 0xf0); break;  //DPCLR
    }
    regs.dp ^= dphm << 4;
  }

  if(dst != 5) {  //if LD does not write to RP
    if(rpdcr) regs.rp = (regs.rp - 1) & 0x3ff;
  }
}

void SNDSP4::execRT(Uint32 opcode) {
  execOP(opcode);
  regs.sp = (regs.sp - 1) & 15;
  regs.pc = regs.stack[regs.sp] & 0x7ff;
}

void SNDSP4::execJP(Uint32 opcode) {
  Uint32 brch = (opcode >> 13) & 511;  //branch
  Uint32 na  = (opcode >>  2) & 2047;  //next address
  Uint32 bank = (opcode >>  0) & 3;  //bank address

  Uint32 jp = (regs.pc & 0x2000) | (bank << 11) | na;

  switch(brch) {
  case 0x000: regs.pc = regs.so & 0x7ff; return;  //JMPSO

  case 0x080: if(flags.a.c == 0) regs.pc = jp & 0x7ff; return;  //JNCA
  case 0x082: if(flags.a.c == 1) regs.pc = jp & 0x7ff; return;  //JCA
  case 0x084: if(flags.b.c == 0) regs.pc = jp & 0x7ff; return;  //JNCB
  case 0x086: if(flags.b.c == 1) regs.pc = jp & 0x7ff; return;  //JCB

  case 0x088: if(flags.a.z == 0) regs.pc = jp & 0x7ff; return;  //JNZA
  case 0x08a: if(flags.a.z == 1) regs.pc = jp & 0x7ff; return;  //JZA
  case 0x08c: if(flags.b.z == 0) regs.pc = jp & 0x7ff; return;  //JNZB
  case 0x08e: if(flags.b.z == 1) regs.pc = jp & 0x7ff; return;  //JZB

  case 0x090: if(flags.a.ov0 == 0) regs.pc = jp & 0x7ff; return;  //JNOVA0
  case 0x092: if(flags.a.ov0 == 1) regs.pc = jp & 0x7ff; return;  //JOVA0
  case 0x094: if(flags.b.ov0 == 0) regs.pc = jp & 0x7ff; return;  //JNOVB0
  case 0x096: if(flags.b.ov0 == 1) regs.pc = jp & 0x7ff; return;  //JOVB0

  case 0x098: if(flags.a.ov1 == 0) regs.pc = jp & 0x7ff; return;  //JNOVA1
  case 0x09a: if(flags.a.ov1 == 1) regs.pc = jp & 0x7ff; return;  //JOVA1
  case 0x09c: if(flags.b.ov1 == 0) regs.pc = jp & 0x7ff; return;  //JNOVB1
  case 0x09e: if(flags.b.ov1 == 1) regs.pc = jp & 0x7ff; return;  //JOVB1

  case 0x0a0: if(flags.a.s0 == 0) regs.pc = jp & 0x7ff; return;  //JNSA0
  case 0x0a2: if(flags.a.s0 == 1) regs.pc = jp & 0x7ff; return;  //JSA0
  case 0x0a4: if(flags.b.s0 == 0) regs.pc = jp & 0x7ff; return;  //JNSB0
  case 0x0a6: if(flags.b.s0 == 1) regs.pc = jp & 0x7ff; return;  //JSB0

  case 0x0a8: if(flags.a.s1 == 0) regs.pc = jp & 0x7ff; return;  //JNSA1
  case 0x0aa: if(flags.a.s1 == 1) regs.pc = jp & 0x7ff; return;  //JSA1
  case 0x0ac: if(flags.b.s1 == 0) regs.pc = jp & 0x7ff; return;  //JNSB1
  case 0x0ae: if(flags.b.s1 == 1) regs.pc = jp & 0x7ff; return;  //JSB1

  case 0x0b0: if((regs.dp & 0x0f) == 0x00) regs.pc = jp & 0x7ff; return;  //JDPL0
  case 0x0b1: if((regs.dp & 0x0f) != 0x00) regs.pc = jp & 0x7ff; return;  //JDPLN0
  case 0x0b2: if((regs.dp & 0x0f) == 0x0f) regs.pc = jp & 0x7ff; return;  //JDPLF
  case 0x0b3: if((regs.dp & 0x0f) != 0x0f) regs.pc = jp & 0x7ff; return;  //JDPLNF

  //serial input/output acknowledge not emulated
  case 0x0b4: if(regs.sr.siack == 0) regs.pc = jp & 0x7ff; return;  //JNSIAK
  case 0x0b6: if(regs.sr.siack == 1) regs.pc = jp & 0x7ff; return;  //JSIAK
  case 0x0b8: if(regs.sr.soack == 0) regs.pc = jp & 0x7ff; return;  //JNSOAK
  case 0x0ba: if(regs.sr.soack == 1) regs.pc = jp & 0x7ff; return;  //JSOAK

  case 0x0bc: if(regs.sr.rqm == 0) regs.pc = jp & 0x7ff; return;  //JNRQM
  case 0x0be: if(regs.sr.rqm == 1) regs.pc = jp & 0x7ff; return;  //JRQM

  case 0x100: regs.pc = jp & 0x7ff; return;  //LJMP
  case 0x101: regs.pc = jp & 0x7ff; return;  //HJMP

  case 0x140: regs.stack[regs.sp] = regs.pc; regs.sp = (regs.sp + 1) & 15; regs.pc = jp & 0x7ff; return;  //LCALL
  case 0x141: regs.stack[regs.sp] = regs.pc; regs.sp = (regs.sp + 1) & 15; regs.pc = jp & 0x7ff; return;  //HCALL
  }
}

void SNDSP4::execLD(Uint32 opcode) {
  Uint16 id = (Uint16)(opcode >> 6);  //immediate data
  Uint32 dst = (opcode >> 0) & 15;  //destination

  switch(dst) {
  case  0: break;
  case  1: regs.a = id; break;
  case  2: regs.b = id; break;
  case  3: regs.tr = id; break;
  case  4: regs.dp = id & 0xff; break;
  case  5: regs.rp = id & 0x3ff; break;
  case  6: regs.dr = id; regs.sr.rqm = 1; break;
  case  7: regs.sr = ((Uint32)regs.sr & 0x907c) | (id & ~0x907c); break;
  case  8: regs.so = id; break;  //LSB
  case  9: regs.so = id; break;  //MSB
  case 10: regs.k = id; break;
  case 11: regs.k = id; regs.l = dataROM[regs.rp]; break;
  case 12: regs.l = id; regs.k = dataRAM[regs.dp | 0x40]; break;
  case 13: regs.l = id; break;
  case 14: regs.trb = id; break;
  case 15: dataRAM[regs.dp] = id; break;
  }
}
