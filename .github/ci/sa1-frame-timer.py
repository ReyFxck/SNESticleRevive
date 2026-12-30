from pathlib import Path

# The profiling build already measures complete frames and their major parts.
source = Path('src/snes/core/snes.cpp').read_text()
assert 'ProbeEndFrame(probeFrameStart,m_bSA1)' in source
