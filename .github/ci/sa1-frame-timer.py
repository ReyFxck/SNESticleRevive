from pathlib import Path
path=Path('src/snes/core/snes.cpp')
s=path.read_text()
start='ModeE eMode)\n{\n    m_uLine = 0;'
end='\tm_uFrame++;\n}'
if s.count(start)!=1 or s.count(end)!=1:
    raise SystemExit('Could not find ExecuteFrame boundaries')
s=s.replace(start,'''ModeE eMode)
{
    const Uint32 sa1BenchStart=ProfCtrGetCycle();
    m_uLine = 0;''',1)
s=s.replace(end,'''    if (m_bSA1) {
        static Uint64 elapsed=0;
        static Uint32 frames=0;
        elapsed+=(Uint32)(ProfCtrGetCycle()-sa1BenchStart);
        if (++frames%120u==0u) {
            const SNCpuT *cart=m_SA1.GetCpu();
            DLog("[sa1-release-bench] frame=%u ticks=%llu host=%06X/%02X sa1=%06X/%02X conflicts=%u",
                (unsigned)frames,(unsigned long long)elapsed,
                (unsigned)m_Cpu.Regs.rPC,(unsigned)m_Cpu.Regs.rP,
                (unsigned)cart->Regs.rPC,(unsigned)cart->Regs.rP,
                (unsigned)SNCPUSA1BusGetConflictTicks());
            elapsed=0;
        }
    }
\tm_uFrame++;
}''',1)
path.write_text(s)
