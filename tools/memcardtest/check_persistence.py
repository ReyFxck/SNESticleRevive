"""Compile the actual memory-card implementation against host I/O fixtures.
No real PS2 card or SDK is necessary; this does not validate mcman RPC timing.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / 'src/platform/ps2/memcard/memcard.cpp'
with tempfile.TemporaryDirectory(prefix='memcard-persistence-') as tmp:
    p = Path(tmp)
    # Only the PS2-specific declarations are mocked; filesystem operations,
    # icon generation, read/write and directory logic are production code.
    (p / 'kernel.h').write_text('')
    (p / 'libmc.h').write_text('''
#pragma once
typedef int iconIVECTOR[4];
typedef float iconFVECTOR[4];
struct mcIcon {
 unsigned char head[4], title[68];
 int nlOffset, trans;
 iconIVECTOR bgCol[4];
 iconFVECTOR lightDir[3], lightCol[3], lightAmbient;
 char view[64], copy[64], del[64];
};
''')
    (p / 'fileXio.h').write_text('''
#pragma once
struct iox_stat_t { int mode; };
int fileXioGetStat(const char *, iox_stat_t *);
int fileXioFormat(const char *, const char *, const void *, int);
''')
    (p / 'fileXio_rpc.h').write_text('')
    (p / 'fixture.cpp').write_text(r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include "memcard.h"
#include "fileXio.h"
#include "audio_log.h"
extern "C" void DLog(const char *, ...) {}
int fileXioGetStat(const char *, iox_stat_t *) { return -1; }
int fileXioFormat(const char *, const char *, const void *, int) {
 assert(false && "Never format a card implicitly");
 return -1;
}
static long size(const char *path) {
 struct stat st; return stat(path,&st)==0 ? st.st_size : -1;
}
int main() {
 MemCardInit();
 unsigned char config[] = {1,2,3,4,5};
 char path[] = "mc0:/SNESticle/video.cfg";
 assert(!MemCardEnsureSaveDirectory("mc0:/SNESticle")); // absent card
 assert(!mkdir("mc0:",0777));
 assert(MemCardEnsureSaveDirectory("mc0:/SNESticle")); // fresh card
 assert(size("mc0:/SNESticle/icon.sys")>0);
 assert(size("mc0:/SNESticle/icon.icn")>0);
 assert(MemCardWriteFile(path,config,sizeof(config)));
 unsigned char read[sizeof(config)] = {};
 assert(MemCardReadFile(path,read,sizeof(read)));
 assert(!memcmp(config,read,sizeof(read)));
 // Preserve valid metadata when another subsystem saves.
 struct stat before,after;
 assert(!stat("mc0:/SNESticle/icon.icn",&before));
 assert(MemCardEnsureSaveDirectory("mc0:/SNESticle"));
 assert(!stat("mc0:/SNESticle/icon.icn",&after));
 assert(before.st_mtim.tv_sec==after.st_mtim.tv_sec &&
        before.st_mtim.tv_nsec==after.st_mtim.tv_nsec);
 // First write with failed browser metadata still saves the config.
 assert(!mkdir("mc1:",0777));
 assert(!mkdir("mc1:/SNESticle",0777));
 assert(!mkdir("mc1:/SNESticle/icon.sys",0777)); // block icon.sys creation
 assert(MemCardEnsureSaveDirectory("mc1:/SNESticle"));
 assert(MemCardWriteFile("mc1:/SNESticle/video.cfg",config,sizeof(config)));
 assert(!rmdir("mc1:/SNESticle/icon.sys"));
 assert(MemCardEnsureSaveDirectory("mc1:/SNESticle"));
 assert(size("mc1:/SNESticle/icon.sys")>0); // retry repairs metadata
 // State and SRAM share the root and do not clobber settings.
 assert(MemCardEnsureSaveDirectory("mc0:/SNESticle/SNES"));
 assert(MemCardEnsureSaveDirectory("mc0:/SNESticle/NES"));
 assert(MemCardWriteFile("mc0:/SNESticle/SNES/test.srm",config,sizeof(config)));
 assert(MemCardReadFile(path,read,sizeof(read)));
 assert(!memcmp(config,read,sizeof(read)));
 // Truncated files cannot overwrite live cartridge data.
 unsigned char untouched[8]; memset(untouched,0x5a,sizeof(untouched));
 assert(!MemCardReadFile(path,untouched,sizeof(untouched)));
 for (auto c: untouched) assert(c==0x5a);
 // fwrite may buffer successfully, then fflush/fclose fails.
 assert(!MemCardWriteFile("/dev/full",config,sizeof(config)));
 // Existing non-directory must not pass the directory check.
 assert(MemCardWriteFile("blocked",config,sizeof(config)));
 assert(!MemCardEnsureSaveDirectory("blocked"));
 puts("Memory Card persistence: PASS");
}
''')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-I'+str(p), '-I'+str(root/'src/common/base'),
                    '-I'+str(source.parent), '-I'+str(root/'src/modules/audio'),
                    str(source), str(p/'fixture.cpp'), '-o', str(p/'fixture')], check=True)
    subprocess.run([str(p/'fixture')], cwd=p, check=True)
