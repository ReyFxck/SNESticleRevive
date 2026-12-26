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
int fileXioDopen(const char *);
int fileXioDclose(int);
int fileXioMkdir(const char *, int);
int fileXioOpen(const char *, int, ...);
int fileXioClose(int);
int fileXioRead(int, void *, int);
int fileXioWrite(int, const void *, int);
int fileXioFormat(const char *, const char *, const void *, int);
''')
    (p / 'fileXio_rpc.h').write_text('')
    (p / 'io_common.h').write_text('''
#pragma once
#define FIO_O_RDONLY 1
#define FIO_O_WRONLY 2
#define FIO_O_CREAT 0x200
#define FIO_O_TRUNC 0x400
''')
    (p / 'fixture.cpp').write_text(r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <fcntl.h>
#include "io_common.h"
#include "memcard.h"
#include "fileXio.h"
#include "audio_log.h"
extern "C" void DLog(const char *, ...) {}
static bool transient, rejectStdio, unformatted;
static int mkdirResult, nativeWrites;
static bool rejectHostRelative;
extern "C" int MainBuildHostIOPath(const char *path, char *out, int cap) {
 if(strncmp(path,"host:SNESticle/",15)) return 0;
 return snprintf(out,cap,"mapped:%s",path+5)<cap;
}
extern "C" int MainHostOpenDirectory(const char *path) {
 return fileXioDopen(path);
}
extern "C" FILE *__real_fopen(const char *, const char *);
extern "C" FILE *__wrap_fopen(const char *path, const char *mode) {
 if (rejectHostRelative && !strncmp(path,"host:",5)) { errno=ENOENT; return nullptr; }
 if (rejectStdio && !strncmp(path,"mc",2)) { errno=ENOSYS; return nullptr; }
 return __real_fopen(path,mode);
}
int fileXioGetStat(const char *path, iox_stat_t *) {
 if (unformatted) return -47;
 if (transient) { transient=false; return -EIO; }
 struct stat st;
 return stat(path,&st)==0 ? 0 : -errno;
}
int fileXioDopen(const char *path) {
 if (unformatted) return -47;
 int fd=open(path,O_RDONLY|O_DIRECTORY);
 return fd<0 ? -errno : fd;
}
int fileXioDclose(int fd) { return close(fd); }
int fileXioMkdir(const char *path,int mode) {
 if (unformatted) return -47;
 return mkdir(path,mode)==0 ? mkdirResult : -errno;
}
int fileXioOpen(const char *path,int flags,...) {
 if (unformatted) return -47;
 int hostFlags=flags & FIO_O_WRONLY ? O_WRONLY : O_RDONLY;
 if (flags & FIO_O_CREAT) hostFlags|=O_CREAT;
 if (flags & FIO_O_TRUNC) hostFlags|=O_TRUNC;
 int fd=open(path,hostFlags,0666);
 return fd<0 ? -errno : fd;
}
int fileXioClose(int fd) { return close(fd); }
int fileXioRead(int fd,void *data,int bytes) {
 int n=read(fd,data,bytes>2?2:bytes); return n<0?-errno:n;
}
int fileXioWrite(int fd,const void *data,int bytes) {
 ++nativeWrites;
 int n=write(fd,data,bytes>2?2:bytes); return n<0?-errno:n;
}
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
 assert(MemCardGetLastSaveError()<0);
 assert(!mkdir("mc0:",0777));
 transient=true;
 assert(MemCardGetStatus(0)==MEMCARD_STATUS_READY);
 unformatted=true;
 assert(MemCardGetStatus(0)==MEMCARD_STATUS_UNFORMATTED);
 assert(!MemCardEnsureSaveDirectory("mc0:/SNESticle"));
 assert(MemCardGetLastSaveError()==-47);
 assert(size("mc0:/SNESticle")==-1);
 unformatted=false;
 mkdirResult=1; // native APIs accept any nonnegative success code
 assert(MemCardEnsureSaveDirectory("mc0:/SNESticle")); // fresh card
 assert(size("mc0:/SNESticle/icon.sys")>0);
 assert(size("mc0:/SNESticle/icon.icn")>0);
 assert(MemCardWriteFile(path,config,sizeof(config)));
 unsigned char read[sizeof(config)] = {};
 assert(MemCardReadFile(path,read,sizeof(read)));
 assert(!memcmp(config,read,sizeof(read)));
 // Real stdio operations on a HostFS-shaped path and SAF open fallback.
 assert(MemCardEnsureSaveDirectory("host:SNESticle"));
 assert(MemCardEnsureSaveDirectory("host:SNESticle/SNES"));
 char hostPath[]="host:SNESticle/SNES/game.srm";
 assert(MemCardWriteFile(hostPath,config,sizeof(config)));
 memset(read,0,sizeof(read));
 assert(MemCardReadFile(hostPath,read,sizeof(read)) && !memcmp(config,read,sizeof(read)));
 assert(!mkdir("mapped:SNESticle",0777));
 assert(!mkdir("mapped:SNESticle/SNES",0777));
 rejectHostRelative=true;
 assert(MemCardWriteFile(hostPath,config,sizeof(config)));
 memset(read,0,sizeof(read));
 assert(MemCardReadFile(hostPath,read,sizeof(read)) && !memcmp(config,read,sizeof(read)));
 rejectHostRelative=false;
 // Native file I/O when the POSIX open trampoline fails.
 rejectStdio=true;
 assert(MemCardWriteFile(path,config,sizeof(config)));
 assert(nativeWrites>=3);
 memset(read,0,sizeof(read));
 assert(MemCardReadFile(path,read,sizeof(read)));
 assert(!memcmp(config,read,sizeof(read)));
 rejectStdio=false;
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
                    str(source), str(p/'fixture.cpp'), '-Wl,--wrap=fopen', '-o', str(p/'fixture')], check=True)
    subprocess.run([str(p/'fixture')], cwd=p, check=True)
