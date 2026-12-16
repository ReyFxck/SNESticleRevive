#!/usr/bin/env python3
"""Check linked scalar and MMI MIPS voice mixer instructions, including delay slots.
Also accepts a generic MIPS relocatable object for host development. Not a timing model.
"""
import argparse
import random
import re
import struct
import subprocess
from pathlib import Path


def signed(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


def read_code(path, symbol="SNSpcMixVoicePS2"):
    syms = subprocess.check_output(['readelf', '-sW', str(path)], text=True)
    matches = [line.split() for line in syms.splitlines()
               if line.split() and line.split()[-1] == symbol
               and 'FUNC' in line and 'UND' not in line]
    assert matches, f"{symbol} missing: use unstripped ELF"
    sym = matches[0]
    addr, size, section = int(sym[1], 16), int(sym[2]), int(sym[6])
    sections = subprocess.check_output(['readelf', '-SW', str(path)], text=True)
    match = re.search(r'^\s*\[\s*' + str(section) + r'\]\s+\S+\s+\S+\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)', sections, re.M)
    assert match and size and size % 4 == 0
    base, offset = (int(x, 16) for x in match.groups())
    start = offset + addr - base
    return struct.unpack('<' + 'I' * (size // 4), path.read_bytes()[start:start + size])


def check(code, rng, n, vl, vr):
    count = max(n, 0)
    pcm = [rng.randrange(-32768, 32768) for _ in range(count)]
    env = [rng.randrange(256) for _ in range(count)]
    left = [rng.randrange(-2**31, 2**31) for _ in range(count)]
    right = [rng.randrange(-2**31, 2**31) for _ in range(count)]
    # Guards also catch writes when n <= 0 and out-of-bounds reads.
    mem = {}
    for addr, data in ((0x1000, struct.pack('<'+'i'*count, *left)),
                       (0x2000, struct.pack('<'+'i'*count, *right)),
                       (0x3000, struct.pack('<'+'h'*count, *pcm)),
                       (0x4000, bytes(env))):
        mem[addr] = bytearray(data)
    def access(addr, size):
        for base, buf in mem.items():
            if base <= addr and addr + size <= base + len(buf):
                return buf, addr - base
        raise AssertionError(('out of bounds', hex(addr), size))
    r = [0]*32
    r[4:11] = [0x1000, 0x2000, 0x3000, 0x4000, n, vl, vr]
    r[31] = -4
    lo = 0
    def execute(w):
        nonlocal lo
        op, rs, rt, rd, sh, fn = w>>26, (w>>21)&31, (w>>16)&31, (w>>11)&31, (w>>6)&31, w&63
        imm = signed(w, 16)
        if w == 0: return
        if op in (0x21, 0x24, 0x23):  # lh, lbu, lw
            sz = {0x21:2, 0x24:1, 0x23:4}[op]
            buf, off = access(r[rs]+imm, sz)
            r[rt] = int.from_bytes(buf[off:off+sz], 'little', signed=op!=0x24)
        elif op == 0x2b:
            buf, off = access(r[rs]+imm, 4)
            buf[off:off+4] = (r[rt]&0xffffffff).to_bytes(4,'little')
        elif op == 9: r[rt] = signed(r[rs]+imm, 32)
        elif op == 0 and fn == 0x18:
            lo = signed(r[rs]*r[rt],32)
            if rd: r[rd] = lo
        elif op == 0 and fn == 0x12: r[rd] = lo
        elif op == 0 and fn == 3: r[rd] = signed(r[rt],32)>>sh
        elif op == 0 and fn == 0x21: r[rd] = signed(r[rs]+r[rt],32)
        else: raise AssertionError(('unexpected instruction', hex(w)))
        r[0] = 0
    pc = 0
    steps = 0
    while pc != -1:
        assert 0 <= pc < len(code) and steps < 100000
        steps += 1
        w = code[pc]
        op, rs = w>>26, (w>>21)&31
        if op in (6,7) or (op == 0 and w&63 == 8):
            if op == 0: target = r[rs]//4
            else:
                taken = r[rs] <= 0 if op == 6 else r[rs] > 0
                target = pc+1+signed(w,16) if taken else pc+2
            execute(code[pc+1]); pc = target
        else:
            execute(w); pc += 1
    def expected(samples, vol):
        return [signed(a+((p*e)>>7)*vol,32) for a,p,e in zip(samples,pcm,env)]
    assert mem[0x1000] == struct.pack('<'+'i'*count, *expected(left,vl))
    assert mem[0x2000] == struct.pack('<'+'i'*count, *expected(right,vr))
    assert mem[0x3000] == struct.pack('<'+'h'*count, *pcm)
    assert mem[0x4000] == bytes(env)


MASK64 = (1 << 64) - 1
MASK128 = (1 << 128) - 1


def lanes(v, bits):
    return [signed(v >> (i * bits), bits) for i in range(128 // bits)]


def pack(values, bits):
    return sum((v & ((1 << bits) - 1)) << (i * bits)
               for i, v in enumerate(values))


def check_mmi(code, rng, n, vl, vr, send_echo):
    """Model the linked leaf using only permitted loads, stores and MMI ops.

    The scalar oracle is independent of lane rearrangement. Poison unused
    register halves; each memory region is exactly as long as its valid
    samples so even an over-read into padding fails.
    """
    count = n if n > 0 and n % 4 == 0 else 0
    pcm = [rng.choice([-32768, 32767, -1, 0, rng.randrange(-32768, 32768)])
           for _ in range(count)]
    env = [rng.choice([0, 1, 127, 128, 255, rng.randrange(256)])
           for _ in range(count)]
    main = [[rng.choice([-2**31, 2**31-1, rng.randrange(-2**31, 2**31)])
             for _ in range(count)] for _ in range(2)]
    echo = [[rng.choice([-32768, 32767, -1, 0, rng.randrange(-32768, 32768)])
             for _ in range(count)] for _ in range(2)]
    mem = {
        0x1000: bytearray(struct.pack('<'+'i'*count, *main[0])),
        0x2000: bytearray(struct.pack('<'+'i'*count, *main[1])),
        0x3000: bytearray(struct.pack('<'+'h'*count, *pcm)),
        0x4000: bytearray(bytes(env)),
        0x5000: bytearray(struct.pack('<'+'h'*count, *echo[0])),
        0x6000: bytearray(struct.pack('<'+'h'*count, *echo[1])),
        0x7000: bytearray(struct.pack('<II', 0x5000, 0x6000)),
    }
    if not send_echo:
        del mem[0x5000], mem[0x6000], mem[0x7000]
    r = [rng.getrandbits(128) for _ in range(32)]
    r[0] = 0
    for reg, value in enumerate([0x1000, 0x2000, 0x3000, 0x4000,
                                 n, vl, vr, 0x7000 if send_echo else 0], 4):
        r[reg] = (r[reg] & ~MASK64) | (value & MASK64)
    r[31] = (r[31] & ~MASK64) | 0x8000

    def access(addr, size):
        assert addr % size == 0, ('unaligned', hex(addr), size)
        for base, buf in mem.items():
            if base <= addr and addr + size <= base + len(buf):
                return buf, addr - base
        raise AssertionError(('out of bounds', hex(addr), size))

    def scalar(reg, value):
        if reg:
            r[reg] = (r[reg] & ~MASK64) | (value & MASK64)

    hi = lo = 0

    def execute(w):
        nonlocal hi, lo
        op, rs, rt, rd, sh, fn = w>>26, (w>>21)&31, (w>>16)&31, (w>>11)&31, (w>>6)&31, w&63
        imm = signed(w, 16)
        if not w:
            return
        if op in (0x23, 0x37, 0x1e):  # lw, ld, lq
            sz = {0x23: 4, 0x37: 8, 0x1e: 16}[op]
            buf, off = access((r[rs]+imm) & 0xffffffff, sz)
            value = int.from_bytes(buf[off:off+sz], 'little', signed=sz == 4)
            if sz == 16:
                r[rt] = value
            else:
                scalar(rt, value)
        elif op in (0x3f, 0x1f):  # sd, sq
            sz = 8 if op == 0x3f else 16
            buf, off = access((r[rs]+imm) & 0xffffffff, sz)
            buf[off:off+sz] = (r[rt] & ((1 << (8*sz))-1)).to_bytes(sz, 'little')
        elif op == 9:
            scalar(rt, signed(r[rs]+imm, 32))
        elif op == 0x0c:
            scalar(rt, r[rs] & (w & 0xffff))
        elif op == 0x1c:
            a, b = r[rs], r[rt]
            sub = w & 0xfc0007ff
            if sub == 0x70000688:  # PEXTLB
                value = pack([x for z in zip(lanes(b,8)[:8], lanes(a,8)[:8]) for x in z], 8)
            elif sub in (0x70000488, 0x700004a8, 0x70000588):
                # PEXTLW, PEXTUW, PEXTLH
                bits = 16 if sub == 0x70000588 else 32
                start = 2 if sub == 0x700004a8 else 0
                length = 64//bits
                value = pack([x for z in zip(lanes(b,bits)[start:start+length],
                                              lanes(a,bits)[start:start+length]) for x in z], bits)
            elif sub == 0x70000709:  # PMULTH
                p = [x*y for x,y in zip(lanes(a,16), lanes(b,16))]
                lo = pack([p[i] for i in (0,1,4,5)], 32)
                hi = pack([p[i] for i in (2,3,6,7)], 32)
                value = pack([p[i] for i in (0,2,4,6)], 32)
            elif sub == 0x70000249:
                value = lo
            elif sub == 0x70000209:
                value = hi
            elif sub == 0x70000389:
                value = ((a & MASK64) << 64) | (b & MASK64)
            elif sub == 0x70000309:  # PMULTW, two signed even words -> two dwords
                aa, bb = lanes(a,32), lanes(b,32)
                value = pack([aa[i]*bb[i] for i in (0,2)], 64)
                lo = pack([signed(aa[i]*bb[i],32) for i in (0,2)],64)
                hi = pack([(aa[i]*bb[i])>>32 for i in (0,2)],64)
            elif sub in (0x700004c8, 0x700005c8):  # PPACW, PPACH
                bits = 32 if sub == 0x700004c8 else 16
                value = pack(lanes(b,bits*2)+lanes(a,bits*2), bits)
            elif sub == 0x70000008:  # PADDW
                value = pack([x+y for x,y in zip(lanes(a,32),lanes(b,32))],32)
            elif sub in (0x700000e8, 0x700000c8):
                f = min if sub == 0x700000e8 else max
                value = pack([f(x,y) for x,y in zip(lanes(a,32),lanes(b,32))],32)
            elif sub == 0x700004e9:  # PNOR
                value = ~(a|b) & MASK128
            elif fn in (0x37, 0x3c, 0x3e, 0x3f):
                bits = 16 if fn == 0x37 else 32
                values = lanes(b,bits)
                value = pack([x<<sh if fn == 0x3c else
                              (x & 0xffffffff)>>sh if fn == 0x3e else
                              x>>sh for x in values],bits)
            else:
                raise AssertionError(('unexpected MMI', hex(w), hex(sub)))
            if rd:
                r[rd] = value
        else:
            raise AssertionError(('unexpected instruction', hex(w)))
        r[0] = 0

    pc = 0
    steps = 0
    while pc != 0x8000//4:
        assert 0 <= pc < len(code) and steps < 200000
        steps += 1
        w = code[pc]
        op, rs, rt = w>>26, (w>>21)&31, (w>>16)&31
        if op in (4, 5, 6, 7) or (op == 0 and w&63 == 8):
            a, b = signed(r[rs],64), signed(r[rt],64)
            if op == 0:
                dest = (r[rs]&0xffffffff)//4
            else:
                taken = {4:a==b, 5:a!=b, 6:a<=0, 7:a>0}[op]
                dest = pc+1+signed(w,16) if taken else pc+2
            execute(code[pc+1])
            steps += 1
            pc = dest
        else:
            execute(w)
            pc += 1

    for i, volume in enumerate((vl,vr)):
        products = [((p*e)>>7)*volume for p,e in zip(pcm,env)]
        expected = [signed(a+b,32) for a,b in zip(main[i],products)]
        assert mem[0x1000+i*0x1000] == struct.pack('<'+'i'*count,*expected), ('main PCM', i,n,vl,vr)
        if send_echo:
            expected_echo = [max(-32768,min(32767,a+(b>>7))) for a,b in zip(echo[i],products)]
            assert mem[0x5000+i*0x1000] == struct.pack('<'+'h'*count,*expected_echo), ('echo PCM', i,n,vl,vr)
    assert mem[0x3000] == struct.pack('<'+'h'*count,*pcm)
    assert mem[0x4000] == bytes(env)
    if send_echo:
        assert mem[0x7000] == struct.pack('<II',0x5000,0x6000)
    return steps


def test_mmi(code):
    rng = random.Random(5900)
    for i in range(4096):
        check_mmi(code, rng, rng.choice([-4,-1,0,1,3,4,8,12,16,64,68,128]),
                  rng.choice([-128,-1,0,1,127,rng.randrange(-128,128)]),
                  rng.choice([-128,-1,0,1,127,rng.randrange(-128,128)]), bool(i&1))
    print('PS2 MMI voice instruction model: PASS (4096 cases; main/echo PCM, overflow, saturation, exact bounds)')


def check_fir_mmi(code, rng):
    """Execute the native FIR dot leaf. The oracle uses scalar products."""
    history = [[rng.choice([-32768, 32767, rng.randrange(-32768,32768)])
                for _ in range(8)] for _ in range(2)]
    coeff = [rng.choice([-128,127,0,rng.randrange(-128,128)]) for _ in range(8)]
    mem = {
        0x1000: bytearray(struct.pack('<8h',*history[0])),
        0x2000: bytearray(struct.pack('<8h',*history[1])),
        0x3000: bytearray(struct.pack('<8h',*coeff)),
        0x4000: bytearray(b'\xa5'*24),
    }
    # Poison all unused bits; the dot routine initializes every vector.
    r = [rng.getrandbits(128) for _ in range(32)]
    r[0] = 0
    r[4:8] = [0x1000,0x2000,0x3000,0x4008]
    r[31] = 0x8000

    def access(addr,size):
        assert addr % size == 0
        for base,buf in mem.items():
            if base <= addr and addr+size <= base+len(buf):
                return buf,addr-base
        raise AssertionError(('FIR address',hex(addr),size))

    def execute(w):
        op,rs,rt,rd,sh,fn = w>>26,(w>>21)&31,(w>>16)&31,(w>>11)&31,(w>>6)&31,w&63
        if not w: return
        if op==0x1e:
            buf,off=access((r[rs]+signed(w,16))&0xffffffff,16)
            r[rt]=int.from_bytes(buf[off:off+16],'little')
        elif op==0x2b:
            buf,off=access((r[rs]+signed(w,16))&0xffffffff,4)
            buf[off:off+4]=(r[rt]&0xffffffff).to_bytes(4,'little')
        elif op==0 and fn==0x3e:
            r[rd]=(r[rd]&~MASK64)|((r[rt]&MASK64)>>(sh+32))
        elif op==0 and fn==0x21:
            r[rd]=(r[rd]&~MASK64)|(signed(r[rs]+r[rt],32)&MASK64)
        elif op==0x1c:
            a,b=r[rs],r[rt]
            sub=w&0xfc0007ff
            if sub==0x70000449:  # PHMADH, four adjacent halfword pair sums
                p=[x*y for x,y in zip(lanes(a,16),lanes(b,16))]
                r[rd]=pack([p[i]+p[i+1] for i in range(0,8,2)],32)
            elif sub==0x700003a9:  # PCPYUD
                r[rd]=(a>>64)|(b&(~MASK64&MASK128))
            elif sub==0x70000008:
                r[rd]=pack([x+y for x,y in zip(lanes(a,32),lanes(b,32))],32)
            else: raise AssertionError(('FIR MMI',hex(w),hex(sub)))
        else: raise AssertionError(('FIR opcode',hex(w)))
        r[0]=0

    pc=0
    while pc != 0x8000//4:
        assert 0<=pc<len(code)
        w=code[pc]
        if w>>26==0 and w&63==8:
            execute(code[pc+1])
            pc=(r[(w>>21)&31]&0xffffffff)//4
        else:
            execute(w); pc+=1
    expected=[sum(a*b for a,b in zip(channel,coeff)) for channel in history]
    assert mem[0x4000]==b'\xa5'*8+struct.pack('<ii',*expected)+b'\xa5'*8
    assert mem[0x1000]==struct.pack('<8h',*history[0])
    assert mem[0x2000]==struct.pack('<8h',*history[1])
    assert mem[0x3000]==struct.pack('<8h',*coeff)


def test_fir_mmi(code):
    rng=random.Random(8300)
    for _ in range(8192):
        check_fir_mmi(code,rng)
    print('PS2 MMI FIR instruction model: PASS (8192 stereo dot products; exact sums and guards)')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    code = read_code(parser.parse_args().elf)
    rng = random.Random(6516)
    for i in range(2048):
        check(code, rng, rng.choice([-3,0,1,2,3,7,8,17,67,68,69]),
              rng.choice([-128,-1,0,1,127,rng.randrange(-128,128)]),
              rng.choice([-128,-1,0,1,127,rng.randrange(-128,128)]))
    print('PS2 voice instruction model: PASS (2048 cases; PCM, overflow, zero count, bounds)')
    test_mmi(read_code(parser.parse_args().elf, 'SNSpcMixVoiceMMIPS2'))
    test_fir_mmi(read_code(parser.parse_args().elf, 'SNSpcFIRDotMMIPS2'))
