"""Compile actual root selection functions against filesystem/module fixtures."""
from pathlib import Path
import subprocess, tempfile
root = Path(__file__).resolve().parents[2]
state = (root / 'src/platform/ps2/system/mainloop_state.cpp').read_text()
menu = (root / 'src/platform/ps2/system/mainloop_menu.cpp').read_text()
browser = (root / 'src/platform/ps2/ui/uiBrowser.cpp').read_text()
def extract(source, start):
    first = source.index(start)
    end = source.index('{', first) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[first:end]
parts = ['''#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include "mainloop_state.h"
#include "embedded_irx.h"
static Char _RomPath[1024], _RomName[512];
static Char _SramPath[] = "mc0:/SNESticle";
namespace Emu { struct System {
 enum class StringE { STRING_SRAMEXT };
 const Char *GetString(StringE) { return "srm"; }
}; }
static Emu::System nes,snes;
static Emu::System *_pNes=&nes,*_pSystem=&snes;
static Bool s_SramHostFs;

static Uint32 _MainLoop_StateRootHint;
static int usb=1, sd=0, mmce=3, hdd=1, usbEnabled=1, sdEnabled=0;
static int usbLoads, sdLoads;
static int host=1;
int HostFsSupportIsEnabled() { return host; }
int UsbBdmIsLoaded() { return usb; }
int Mx4sioIsLoaded() { return sd; }
int MassStorageIsEnabled() { return usbEnabled; }
int Mx4sioIsEnabled() { return sdEnabled; }
int UsbBdmLoadEmbeddedIrx() { ++usbLoads; return usbEnabled ? (usb=1,0) : -1; }
int Mx4sioLoadIfEnabled() { ++sdLoads; return sdEnabled ? (sd=1,0) : -1; }
int MmceSupportIsEnabled() { return mmce != 0; }
int MmceProbeAvailableSlots() { return mmce; }
int HddIsMounted() { return hdd; }
int HddSupportIsEnabled() { return hdd; }
int HddLoadEmbeddedIrx() { return hdd ? 0 : -1; }
int HddMapPath(const char *, char *out, int size) { snprintf(out,size,"pfs0:/game"); return hdd ? 1 : -1; }
''']
parts += [extract(state, 'enum MainLoopStateRootHintE')+';',
          extract(state, 'struct MainLoopStateRootT')+';',
          next(line for line in state.splitlines() if line.startswith('#define MAINLOOP_STATE_MAX_ROOTS '))]
for fn in ['void MainLoopStateSetPreferredRoot(', 'Bool MainLoopStateDeviceAvailable(',
           'static Bool _MainLoopStateEnsureMassDriver(', 'static Bool _MainLoopStateIsMassRoot(',
           'static Bool _MainLoopStateIsNumberedRoot(', 'static Bool _MainLoopStateIsMemCardRoot(',
           'static Bool _MainLoopStateIsMMCERoot(', 'static Bool _MainLoopStateGetHddRoot(',
           'static void _MainLoopStateAddRoot(', 'static Int32 _MainLoopStateBuildRoots(']:
    parts.append(extract(state, fn))
for fn in ['static Uint32 _PathCalcHash(', 'void PathTruncFileName(',
           'int PathGetMaxFileNameLength(', 'static const Char *_MainLoopSramRoot(',
           'static void _MainLoopSaveLeaf(', 'static const Char *_MainLoopSramGetSystemDirectoryName(',
           'static void _MainLoopSramBuildPath(', 'static void _MainLoopStateBuildBankPathEx(']:
    if fn.startswith('static void _MainLoopStateBuildBankPathEx'):
        # The directory function has a forward declaration; select its definition.
        parts.append(extract(state[state.index('static Bool _MainLoopStateEnsureOneDir(const Char *pPath)\n{'):],
                            'static void _MainLoopStateBuildDirectory('))
    parts.append(extract(state, fn))
parts.append(extract(browser, 'static Bool BrowserIsStateManagerBasePath('))
parts += [extract(menu, 'enum MainLoopStateManagerStorageE')+';',
          extract(menu, 'struct MainLoopStateManagerStorageT')+';',
          extract(menu, 'static const MainLoopStateManagerStorageT _MainLoop_StateManagerStorage[]')+';',
          extract(menu, 'static Bool _MainLoopStateManagerStorageAvailable('),
          extract(menu, 'static MainLoopStateDeviceE _MainLoopStateManagerStorageDevice(')]
parts.append('''
int main() {
 MainLoopStateRootT roots[MAINLOOP_STATE_MAX_ROOTS];
 strcpy(_RomPath,"mass0:/game.sfc");
 int count = _MainLoopStateBuildRoots(MAINLOOP_STATEDEVICE_AUTO,roots);
 assert(count==16);
 std::set<std::string> names;
 for (int i=0;i<count;i++) assert(names.insert(roots[i].Root).second);
 for (int i=0;i<MAINLOOP_STATEMANAGER_STORAGE_NUM;i++) {
  const char *path=_MainLoop_StateManagerStorage[i].pPath;
  auto device=_MainLoopStateManagerStorageDevice(i);
  if (!_MainLoopStateManagerStorageAvailable(i)) {
   // mass: and mass2..9 are also intentionally hidden from the menu.
   if (i==MAINLOOP_STATEMANAGER_MASS ||
       (i>=MAINLOOP_STATEMANAGER_MASS2 && i<=MAINLOOP_STATEMANAGER_MASS9))
     continue;
   assert(i>=MAINLOOP_STATEMANAGER_MC2 && i<=MAINLOOP_STATEMANAGER_MC7);
   MainLoopStateSetPreferredRoot(path);
   count=_MainLoopStateBuildRoots(device,roots);
   assert(count==2 && !strcmp(roots[0].Root,"mc0:") && !strcmp(roots[1].Root,"mc1:"));
   continue;
  }
  MainLoopStateSetPreferredRoot(path);
  count=_MainLoopStateBuildRoots(device,roots);
  char expected[16]; int bytes=(int)(strchr(path,':')-path)+1;
  if (device==MAINLOOP_STATEDEVICE_HDD) strcpy(expected,"pfs0:");
  else { memcpy(expected,path,bytes); expected[bytes]=0; }
  assert(count>0 && !strcmp(roots[0].Root,expected));
  assert(roots[0].bMemCard==(device==MAINLOOP_STATEDEVICE_MEMCARD || device==MAINLOOP_STATEDEVICE_MMCE));
 }
 assert(MAINLOOP_STATE_ROOT_HINT_MC0==4 && MAINLOOP_STATE_ROOT_HINT_HDD==8);
 assert(MAINLOOP_STATE_ROOT_HINT_HOSTFS==23 && MAINLOOP_STATEDEVICE_HOSTFS==5);
 assert(MainLoopStateDeviceAvailable(MAINLOOP_STATEDEVICE_HOSTFS));
 assert(_MainLoopStateManagerStorageAvailable(MAINLOOP_STATEMANAGER_HOSTFS));
 assert(_MainLoopStateManagerStorageDevice(MAINLOOP_STATEMANAGER_HOSTFS)==MAINLOOP_STATEDEVICE_HOSTFS);
 MainLoopStateSetPreferredRoot("host:SNESticle/");
 assert(_MainLoop_StateRootHint == MAINLOOP_STATE_ROOT_HINT_HOSTFS);
 count=_MainLoopStateBuildRoots(MAINLOOP_STATEDEVICE_HOSTFS,roots);
 assert(count==1 && !strcmp(roots[0].Root,"host:") && !roots[0].bMemCard);
 char path[1024], sanitized[256], ordinary[256];
 strcpy(_RomName,"host:demo");
 s_SramHostFs=TRUE;
 _MainLoopSramBuildPath(path,sizeof(path),FALSE);
 assert(!strcmp(path,"host:SNESticle/SNES/demo.srm"));
 _MainLoopStateBuildBankPathEx(&roots[0],1,1,FALSE,path,sizeof(path));
 assert(!strcmp(path,"host:SNESticle/SNES/demo.s2b"));
 _pSystem=_pNes;
 _MainLoopSramBuildPath(path,sizeof(path),FALSE);
 assert(!strcmp(path,"host:SNESticle/NES/demo.srm"));
 _MainLoopStateBuildBankPathEx(&roots[0],0,0,FALSE,path,sizeof(path));
 assert(!strcmp(path,"host:SNESticle/NES/demo.n1a"));
 strcpy(_RomName,"demo?test");
 _MainLoopSaveLeaf(sanitized,252,TRUE);
 strcpy(_RomName,"demo_test");
 _MainLoopSaveLeaf(ordinary,252,TRUE);
 assert(strcmp(sanitized,ordinary) && !strchr(sanitized,'?'));
 memset(_RomName,'x',sizeof(_RomName)-1); _RomName[sizeof(_RomName)-1]=0;
 _MainLoopSaveLeaf(sanitized,252,TRUE);
 assert(strlen(sanitized)<=252);
 s_SramHostFs=FALSE; _pSystem=&snes;
 strcpy(_RomName,"demo");
 _MainLoopSramBuildPath(path,sizeof(path),FALSE);
 assert(!strcmp(path,"mc0:/SNESticle/SNES/demo.srm"));
 _MainLoopSramBuildPath(path,sizeof(path),TRUE);
 assert(!strcmp(path,"mc0:/SNESticle/demo.srm"));
 assert(BrowserIsStateManagerBasePath("host:SNESticle/"));
 assert(BrowserIsStateManagerBasePath("mc0:/SNESticle/"));
 assert(!BrowserIsStateManagerBasePath("host:SNESticle/SNES/"));

 strcpy(_RomPath,"host:game.sfc");
 count=_MainLoopStateBuildRoots(MAINLOOP_STATEDEVICE_AUTO,roots);
 for(int i=0;i<count;i++) assert(strcmp(roots[i].Root,"host:"));
 host=0;
 assert(!MainLoopStateDeviceAvailable(MAINLOOP_STATEDEVICE_HOSTFS));
 assert(!_MainLoopStateManagerStorageAvailable(MAINLOOP_STATEMANAGER_HOSTFS));
 assert(_MainLoopStateBuildRoots(MAINLOOP_STATEDEVICE_HOSTFS,roots)==0);
 // No driver may be started by root enumeration.
 assert(usbLoads==0 && sdLoads==0);
 usb=sd=0; usbEnabled=0; sdEnabled=1;
 assert(MainLoopStateDeviceAvailable(MAINLOOP_STATEDEVICE_USB));
 assert(_MainLoopStateEnsureMassDriver() && sd && !usbLoads && sdLoads==1);
 sdEnabled=0; sd=0;
 assert(!MainLoopStateDeviceAvailable(MAINLOOP_STATEDEVICE_USB));
 assert(!_MainLoopStateEnsureMassDriver());
 strcpy(_RomPath,"smb:/game.sfc"); mmce=0; hdd=0;
 MainLoopStateSetPreferredRoot("smb:");
 count=_MainLoopStateBuildRoots(MAINLOOP_STATEDEVICE_AUTO,roots);
 assert(count==MAINLOOP_MEMCARD_UNITS);
 puts("state roots: PASS (16 roots, native mc0/mc1, hidden old MC preferences, exact preferences, legacy IDs, MX4SIO-only, read-only enumeration, explicit/disabled HostFS, SNES/NES paths and filename handling)");
}
''')
with tempfile.TemporaryDirectory(prefix='state-roots-') as directory:
    source=Path(directory)/'fixture.cpp';binary=Path(directory)/'fixture'
    source.write_text('\n'.join(parts))
    subprocess.run(['g++','-std=c++17','-O2','-Wall','-Wextra','-Werror',
        '-I'+str(root/'src/common/base'),'-I'+str(root/'src/platform/ps2/system'),
        str(source),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
