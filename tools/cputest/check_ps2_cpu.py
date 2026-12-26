from pathlib import Path
from io import BytesIO
import ctypes,struct,random,json,argparse,subprocess,tempfile
parser=argparse.ArgumentParser(description="Compare linked PS2 CPU assembly against the C interpreter (no hardware FPS claim).")
parser.add_argument("elf",type=Path)
args=parser.parse_args()
root=Path(__file__).resolve().parents[2]
tmp=tempfile.TemporaryDirectory(prefix="sncpu-check-")
fixture=Path(tmp.name)/"fixture.so"
subprocess.run(["gcc","-shared","-fPIC","-O2","-fwrapv","-fno-strict-aliasing","-DCODE_PLATFORM=1","-DCODE_DEBUG=0","-DCODE_PROFILE=0","-DSNDBG_LOG=0",*["-I"+str(root/p) for p in ["src/common/base","src/common/debug","src/snes/core","src/snes/cpu","src/snes"]],str(root/"tools/cputest/cpu_fixture.c"),*[str(root/"src/snes/cpu"/p) for p in ["sncpu.c","sncpu_c.c","sndisasm.c"]],"-o",str(fixture)],check=True)
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_MIPS,UC_MODE_MIPS64,UC_MODE_LITTLE_ENDIAN,UC_HOOK_CODE
import unicorn.mips_const as regs
ELF=args.elf
BASE=0x03000000;SIZE=0x1010000;CPU=0x02800000;STACK=0x02900000;RET=0x02a00000
lib=ctypes.CDLL(str(fixture));lib.FixtureMemory.restype=ctypes.POINTER(ctypes.c_ubyte)
lib.FixtureRun.argtypes=[ctypes.POINTER(ctypes.c_ubyte)]
lib.FixtureTrapCount.restype=ctypes.c_uint32
lib.FixtureTrapGet.argtypes=[ctypes.c_uint32,ctypes.POINTER(ctypes.c_uint32)]
lib.FixtureTrapGet.restype=None
mem=lib.FixtureMemory();elf=ELFFile(BytesIO(Path(ELF).read_bytes()));uc=Uc(UC_ARCH_MIPS,UC_MODE_MIPS64|UC_MODE_LITTLE_ENDIAN)
uc.ctl_set_cpu_model(regs.UC_CPU_MIPS64_MIPS64R2_GENERIC)
pages=set()
for seg in elf.iter_segments():
 if seg['p_type']!='PT_LOAD':continue
 for page in range(seg['p_vaddr']&~4095,(seg['p_vaddr']+seg['p_memsz']+4095)&~4095,4096):
  if page not in pages:uc.mem_map(page,4096);pages.add(page)
 uc.mem_write(seg['p_vaddr'],seg.data())
symbols={s.name:s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols() if s['st_value']}
for a,n in [(BASE,SIZE),(CPU,0x10000),(STACK,0x10000),(RET,4096)]:uc.mem_map(a,n)
for name in ['_SNCpuDecimalADC8','_SNCpuDecimalADC16','_SNCpuDecimalSBC8','_SNCpuDecimalSBC16']:
 getattr(lib,name).argtypes=[ctypes.c_uint32]*3;getattr(lib,name).restype=ctypes.c_uint32
calls={symbols[name]:getattr(lib,name) for name in ['_SNCpuDecimalADC8','_SNCpuDecimalADC16','_SNCpuDecimalSBC8','_SNCpuDecimalSBC16']}
TRAPREAD=RET+64;TRAPWRITE=RET+128
trace=[]
trap_events=[]
abort_writes=False
def hook(cpu,address,size,data):
 if len(trace)<1000:trace.append(address)
 if address in (TRAPREAD,TRAPWRITE):
  addr=cpu.reg_read(regs.UC_MIPS_REG_5)&0xffffffff
  current=struct.unpack('<i',cpu.mem_read(CPU+20,4))[0]
  held=struct.unpack('<i',cpu.mem_read(CPU+44,4))[0]
  line_clock=struct.unpack('<I',cpu.mem_read(CPU+32,4))[0]
  machine=struct.unpack('<I',cpu.mem_read(CPU+56,4))[0]
  write=address==TRAPWRITE
  bus=(cpu.reg_read(regs.UC_MIPS_REG_6)&255) if write else cpu.mem_read(CPU+52,1)[0]
  trap_events.append((addr,(line_clock-current-held)&0xffffffff,machine,bus,int(write)))
  cpu.mem_write(CPU+20,struct.pack('<i',current-3))
  if address==TRAPREAD:
   value=cpu.mem_read(BASE+addr,1)[0]^cpu.mem_read(CPU+52,1)[0]
   cpu.reg_write(regs.UC_MIPS_REG_2,value)
  else:
   value=(cpu.reg_read(regs.UC_MIPS_REG_6)&255)^0x3c
   cpu.mem_write(BASE+addr,bytes([value]))
   if abort_writes and not held and current-3>0:
    cpu.mem_write(CPU+44,struct.pack('<i',current-3))
    cpu.mem_write(CPU+20,struct.pack('<i',0))
  cpu.reg_write(regs.UC_MIPS_REG_PC,cpu.reg_read(regs.UC_MIPS_REG_RA))
 elif address in calls:
  values=[cpu.reg_read(getattr(regs,'UC_MIPS_REG_'+str(i)))&0xffffffff for i in (4,5,6)]
  cpu.reg_write(regs.UC_MIPS_REG_2,calls[address](*values));cpu.reg_write(regs.UC_MIPS_REG_PC,cpu.reg_read(regs.UC_MIPS_REG_RA))
uc.hook_add(UC_HOOK_CODE,hook)
banks=b''.join(struct.pack('<IIIBBBB',BASE,0,0,8,255,0,0) for _ in range(SIZE//8192))
rng=random.Random(713);zero=bytes(SIZE)
def check(op,mode=0,p=0x34,dp=0x100,pc=0x018000,cycles=1,core="SNCPUExecute_ASM_Plain",traps=False,operand=0x34,program=None,extra=None,stack=0x1ff,acc=0x1234,index=0x17,trap_timing=False,abort_traps=False,yindex=0x21):
 global trace,trap_events,abort_writes
 abort_writes=abort_traps
 state=bytearray(60);a=acc;x=index;y=yindex;s=stack
 struct.pack_into('<HHHHBBHII',state,0,a,x,y,s,p,mode,dp,pc,0x020000)
 struct.pack_into('<iIIII',state,20,cycles,100,100,100,100);state[49]=1;state[52]=0x75;struct.pack_into('<I',state,56,1000)
 uc.mem_write(BASE,zero);ctypes.memset(mem,0,SIZE)
 updates={pc:bytes([op,operand,0x12,0x03,0xea,0xea]),0xffe0:bytes(range(32)),0x0100:bytes([0x34,0x12,0x07])*85}
 if program is not None:
  del updates[pc]
  # Program fetch wraps the low 16 bits without changing PB.
  for i,value in enumerate(program):
   updates[(pc&0xff0000)|((pc+i)&0xffff)]=bytes([value])
 if extra: updates.update(extra)
 for addr,v in updates.items():uc.mem_write(BASE+addr,v);ctypes.memmove(ctypes.addressof(mem.contents)+addr,v,len(v))
 mapped=bytearray(banks)
 if traps:
  for bank in (1,16): struct.pack_into('<IIIBBBB',mapped,bank*16,0,TRAPREAD,TRAPWRITE,8,0,0,0)
 uc.mem_write(CPU,bytes(state)+mapped)
 lib.FixtureTraps(int(traps))
 lib.FixtureAbortWrites(int(abort_traps))
 cstate=(ctypes.c_ubyte*60).from_buffer_copy(state);lib.FixtureRun(cstate)
 for i in range(1,32):uc.reg_write(getattr(regs,'UC_MIPS_REG_'+str(i)),0)
 uc.reg_write(regs.UC_MIPS_REG_4,CPU);uc.reg_write(regs.UC_MIPS_REG_SP,STACK+0xff00);uc.reg_write(regs.UC_MIPS_REG_RA,RET)
 trace=[];trap_events=[]
 try:uc.emu_start(symbols[core],RET,count=10000)
 except Exception as e:
  print('exception',hex(op),mode,hex(p),hex(uc.reg_read(regs.UC_MIPS_REG_PC)),[hex(a) for a in trace[-8:]],e);raise
 assert uc.reg_read(regs.UC_MIPS_REG_PC)==RET,(op,'no return')
 out=bytearray(uc.mem_read(CPU,60));expected=bytes(cstate)
 # The real SNCPUExecute wrapper restores the held budget after dispatch.
 held=struct.unpack_from('<i',out,44)[0]
 if held:
  struct.pack_into('<i',out,20,struct.unpack_from('<i',out,20)[0]+held)
  struct.pack_into('<i',out,44,0)
 out=bytes(out)
 diffs=[(i,out[i],expected[i]) for i in list(range(40))+[49,52,56,57,58,59] if out[i]!=expected[i]]
 if trap_timing:
  expected_traps=[]
  for i in range(lib.FixtureTrapCount()):
   event=(ctypes.c_uint32*5)()
   lib.FixtureTrapGet(i,event)
   expected_traps.append(tuple(event))
  if trap_events!=expected_traps:
   return {'opcode':hex(op),'trap_events_mips':trap_events,'trap_events_c':expected_traps}
 if diffs:return {'pc':hex(pc),'budget':cycles,'opcode':hex(op),'E':mode,'P':hex(p),'diffs':diffs,'mips':out.hex(),'c':expected.hex()}
 if bytes(uc.mem_read(BASE,SIZE))!=ctypes.string_at(mem,SIZE):return {'pc':hex(pc),'budget':cycles,'opcode':hex(op),'E':mode,'P':hex(p),'memory':'different'}
 return None
if __name__=='__main__':
 fails=[];n=0
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for e,flags in [(1,0x34),(0,0x34),(0,0x24),(0,0x14),(0,0x04)]:
   for op in range(256):
    result=check(op,e,flags,core=core);n+=1
    if result:fails.append(result);print(json.dumps({'core':core,**result}),flush=True)
  for pc in [0x017fff,0x019fff,0x01ffff]:
   for op in [0xea,0xa9,0xa2,0x00,0x42]:
    for cycles in [0,-1,1,40]:
     result=check(op,pc=pc,cycles=cycles,core=core);n+=1
     if result:fails.append(result);print(json.dumps({'core':core,**result}),flush=True)
 # Taken branches: forward/backward, same-page and page-cross cases.
 for e,flags in [(1,0x34),(0,0x34),(1,0xf7),(0,0xf7)]:
  for op in [0x10,0x30,0x50,0x70,0x80,0x90,0xb0,0xd0,0xf0]:
   for pc,operand in [(0x018020,0x10),(0x0180f0,0x34),(0x0180e0,0xc0),(0x018010,0xc0)]:
    result=check(op,e,flags,pc=pc,operand=operand);n+=1
    if result:fails.append(result);print(json.dumps({'core':'plain-branch',**result}),flush=True)
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for e,flags in [(1,0x34),(0,0x34),(0,0x04)]:
   for op in range(256):
    result=check(op,e,flags,dp=0x2100,core=core,traps=True);n+=1
    if result:fails.append(result);print(json.dumps({'core':core,'traps':True,**result}),flush=True)
 # Consecutive mapped opcodes: open bus must reflect the LAST executed
 # opcode/operand, not the first opcode or the terminal budget probe.
 # Also exercise an exit at each side of a program page/bank boundary.
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  program=bytes([0x18,0x38,0xea,0x88,0xe8,0xea,0xa9,0x5a,0xea,0xea,0xea])
  for pc in [0x018000,0x019ffe,0x01fffe]:
   for cycles in [0,14,28,42,70,110]:
    result=check(program[0],pc=pc,cycles=cycles,core=core,program=program);n+=1
    if result:fails.append(result);print(json.dumps({'core':core,'stream':True,**result}),flush=True)
 # LDA [dp] with the 24-bit pointer in a mapped page, across its end,
 # across a 16-bit bank boundary, and in an I/O/trap page.
 for dp,operand,traps in [(0x100,0x34,False),(0x1f00,0xfd,False),(0x1f00,0xfe,False),(0x1f00,0xff,False),(0xff00,0xfe,False),(0xff00,0xff,False),(0x2100,0x34,True)]:
  for e,flags in [(0,0x34),(0,0x04),(1,0x34)]:
   addr=(dp+operand)&0xffff
   extra={((addr+i)&0xffff):bytes([value]) for i,value in enumerate([0x34,0x12,0x03])}
   extra[0x031234]=bytes([0x9a,0x76])
   result=check(0xa7,mode=e,p=flags,dp=dp,operand=operand,traps=traps,extra=extra);n+=1
   if result:fails.append(result);print(json.dumps({'core':'plain-long-pointer','dp':hex(dp),**result}),flush=True)
 # Round 17: 16-bit operand fetch across physical mapping and PB wrap.
 # LDA immediate (M=0) and LDX immediate (X=0), with two bytes exactly
 # at the end of the page, across the page, and across the program bank.
 for pc in [0x019ffc,0x019ffd,0x019ffe,0x019fff,0x01fffd,0x01fffe,0x01ffff]:
  for op in [0xa9,0xa2]:
   for cycles in [1,24,40]:
    program=bytes([op,0x9a,0x76,0xea,0xea,0xea])
    result=check(op,p=0x04,pc=pc,cycles=cycles,program=program);n+=1
    if result:fails.append(result);print(json.dumps({'case':'word-fetch-boundary',**result}),flush=True)
 # LDA (dp) tests low-byte page edges, E wrapping, nonaligned DP, and
 # data reads at the last two bytes of an 8 KiB page.
 for dp,operand in [(0x0000,0xfe),(0x0000,0xff),(0x0100,0xff),(0x01f1,0x0e),(0x1f00,0xff),(0xff00,0xff)]:
  for e,flags in [(0,0x04),(0,0x34),(1,0x34)]:
   addr=(dp+operand)&0xffff
   hi=((dp&0xff00)|((addr+1)&0xff)) if e and not(dp&255) else ((addr+1)&0xffff)
   for dest in [0x1ffe,0x1fff]:
    extra={addr:bytes([dest&255]),hi:bytes([dest>>8]),0x020000+dest:bytes([0x9a,0x76])}
    result=check(0xb2,mode=e,p=flags,dp=dp,operand=operand,extra=extra);n+=1
    if result:fails.append(result);print(json.dumps({'case':'dp-word-pointer','dp':hex(dp),**result}),flush=True)
 # Native stack wraps at 16 bits; E-mode ordinary and raw stack transfers
 # differ at $0100/$01ff. Exercise all widths and return/call operations.
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for e,flags,stacks in [(0,0x04,[0,1,0xfffe,0xffff]),(1,0x34,[0x100,0x101,0x1fe,0x1ff])]:
   for stack in stacks:
    for op in [0x48,0x68,0xda,0xfa,0x0b,0x2b,0xf4,0x20,0x22,0x60,0x6b,0x40]:
     result=check(op,mode=e,p=flags,stack=stack,core=core);n+=1
     if result:fails.append(result);print(json.dumps({'case':'stack-wrap','core':core,'stack':hex(stack),**result}),flush=True)
 # Round 18: ALU delay slots, decimal flags and carry-in.
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for p in [0x04,0x05,0x0c,0x0d,0x34,0x35,0x3c,0x3d]:
   for op in [0x69,0xe9]:
    for a,v in [(0x007f,0x01),(0x8000,0x80),(0xffff,0xff),(0x0099,0x01)]:
     result=check(op,p=p,acc=a,operand=v,core=core);n+=1
     if result:fails.append(result);print(json.dumps({'case':'alu-delay-slots','core':core,**result}),flush=True)
  for dp in [0x2000,0x2100,0x3f00]:
   for op in [0xb2,0x92]:
    result=check(op,mode=1,p=0x34,dp=dp,operand=255,traps=True,core=core,extra={dp+255:b'\x22',dp:b'\x33'});n+=1
    if result:fails.append(result);print(json.dumps({'case':'dp-trap-wrap','core':core,**result}),flush=True)
  for pc in [0x019ffd,0x019ffe,0x019fff,0x01fffd,0x01fffe,0x01ffff]:
   for op in [0x44,0x54]:
    for acc in [0,1,2]:
     for budget in [1,52*(acc+1)+14]:
      result=check(op,pc=pc,p=0x04,acc=acc,core=core,cycles=budget,program=bytes([op,2,3,0xea,0xea]));n+=1
      if result:fails.append(result);print(json.dumps({'case':'blockmove-wrap','core':core,**result}),flush=True)
 for pc in [0x019ffb,0x019ffc,0x019ffd,0x019ffe,0x019fff,0x01fffc,0x01fffd,0x01fffe,0x01ffff]:
  for op in [0x4c,0xaf]:
   for cycles in [1,24,40]:
    program=bytes([op,0x10,0x80,0x03,0xea,0xea])
    result=check(op,p=0x04,pc=pc,cycles=cycles,program=program,extra={0x018010:b'\xea\xea\xea',0x038010:b'\x45\x67'});n+=1
    if result:fails.append(result);print(json.dumps({'case':'jump-long-fetch','core':'plain',**result}),flush=True)
 # Compare observable per-byte timing, not only final cycle totals. DP
 # pointers, absolute/DP word R/W, and a long pointer all hit I/O traps.
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for dp in [0x2100,0x3f00]:
   for op in [0xa5,0x85,0xa1,0xb2,0xa7]:
    for operand in [0x34,0xfe,0xff]:
     result=check(op,p=0x04,dp=dp,operand=operand,index=0,traps=True,
                  core=core,trap_timing=True);n+=1
     if result:fails.append(result);print(json.dumps({'case':'timed-trap','core':core,**result}),flush=True)
  for op in [0xad,0x8d]:
   result=check(op,p=0x04,traps=True,core=core,trap_timing=True);n+=1
   if result:fails.append(result);print(json.dumps({'case':'timed-trap','core':core,**result}),flush=True)
  for budget in [40,100,1000]:
   result=check(0x8d,p=0x04,traps=True,core=core,cycles=budget,
                trap_timing=True,abort_traps=True);n+=1
   if result:fails.append(result);print(json.dumps({'case':'abort-word-trap','core':core,**result}),flush=True)
 # Native plain entry: trapped opcode fetches, transitions between mapped
 # and trapped pages (bus-dependent callbacks), and zero/negative budgets.
 for pc,program in [(0x002000,b'\x9f\x00\x00\x00'),
                    (0x001fff,b'\xea\x00\x00\x00'),
                    (0x003fff,b'\x9f\xea\xea\xea')]:
  for budget in [-1,0,1,14,25,40]:
   result=check(program[0],pc=pc,cycles=budget,program=program,traps=True,trap_timing=True);n+=1
   if result:fails.append(result);print(json.dumps({'case':'plain-entry-trap',**result}),flush=True)
 # Index wrap, sign, zero and preservation of other flags in both widths.
 for op in [0x88,0xca,0xc8,0xe8]:
  for e,p in [(0,0x05),(0,0x35),(1,0x35)]:
   for index in [0,1,0x7f,0x80,0xff,0x7fff,0x8000,0xffff]:
    result=check(op,mode=e,p=p,index=index if op in [0xca,0xe8] else 0x17,
                 yindex=index if op in [0x88,0xc8] else 0x21);n+=1
    if result:fails.append(result);print(json.dumps({'case':'plain-index-wrap',**result}),flush=True)
 for pc in [0x018000,0x019fff,0x01ffff]:
  result=check(0xea,pc=pc,cycles=1);n+=1
  if result:fails.append(result);print(json.dumps({'case':'plain-entry-count',**result}),flush=True)
  print('plain mapped one NOP',hex(pc),'Unicorn instruction trace',len(trace),flush=True)
 # Gilyon CPU regressions: (dp,X), RTL and indexed-indirect JSR.
 # Use deliberately different bytes at the wrapped and nonwrapped pointers.
 for core in ['SNCPUExecute_ASM_Plain','SNCPUExecute_ASM']:
  for e,dp,x,operand,lo,hi in [
      (1,0x100,0x10,0xef,0x1ff,0x100),
      (1,0x11a,0xee,0xf7,0x2ff,0x200),
      (1,0xff00,0x10,0xef,0xffff,0xff00),
      (0,0x100,0x10,0xef,0x1ff,0x200),
      (0,0x11a,0xee,0xf7,0x2ff,0x300),
      (0,0xff00,0x10,0xef,0xffff,0)]:
   for flag in ([0x34] if e else [0x34,0x04]):
    for op in [0x01,0x21,0x41,0x61,0x81,0xa1,0xc1,0xe1]:
     extra={(lo+1)&0xffff:b'\x56',lo&0xff00:b'\x56',
            lo:b'\x34',hi:b'\x12',0x021234:b'\xed\x81',0x025634:b'\x97\x42'}
     result=check(op,mode=e,p=flag,dp=dp,index=x,operand=operand,extra=extra,core=core);n+=1
     if result:fails.append(result);print(json.dumps({'case':'gilyon-dpx','core':core,**result}),flush=True)
  for e in [0,1]:
   for bank in [0,0x7e,0xff]:
    for ret in [0x1234,0xffff]:
     result=check(0x6b,mode=e,stack=0x1ef,extra={0x1f0:bytes([ret&255,ret>>8,bank])},core=core);n+=1
     if result:fails.append(result);print(json.dumps({'case':'gilyon-rtl','core':core,**result}),flush=True)
   result=check(0xfc,mode=e,stack=0x100,index=0x81,program=b'\xfc\xff\xff',
                extra={0x010080:b'\x00\x90'},core=core);n+=1
   if result:fails.append(result);print(json.dumps({'case':'gilyon-jsr','core':core,**result}),flush=True)
 print('cases',n,'failures',len(fails))
 raise SystemExit(bool(fails))
