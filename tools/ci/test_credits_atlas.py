"""Host call-recorder for the production IIF and scrolling credits UI."""
from pathlib import Path
import subprocess
import tempfile
import struct
import hashlib

root=Path(__file__).resolve().parents[2]
atlas=(root/'src/platform/ps2/ui/assets/ui_icons.iif').read_bytes()
assert len(atlas)==16+256*128*4
assert struct.unpack('<4sIII',atlas[:16])==(b'IIF1',256,128,0)
assert max(atlas[19::4])==128
for name, digest in (
    ('mesen.png','468cfc577da8c1b6370117a0cfc2f85c07eca48d549e566b0aa5d94c8ee0c0d9'),
    ('eclipse.png','186d3526648b2c92ecf38a2462f7ff187c12fac43a35bea3884f2f0f9b911291')):
    assert hashlib.sha256((root/'assets/credits'/name).read_bytes()).hexdigest()==digest
code=r'''
#include <cassert>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include "types.h"
#include "texture.h"
#include "poly.h"
#include "font.h"
#include "uiLog.h"
#include "uiIcons.h"
#include "libpad.h"

static TextureT *tex=nullptr;
static int uploads=0, U,V,W,H;
struct Draw {int u,v,w,h,x,y,dx,dy,filter;};
static std::vector<Draw> draws;
static std::vector<std::string> labels;
static std::vector<int> ys;
void TextureNew(TextureT *t, Uint32 w, Uint32 h, TexFormatE f) {
    t->uWidth=w;t->uHeight=h;t->eFormat=f;
    assert(w==256&&h==128&&f==0);
}
void TextureSetAddr(TextureT *t,Uint32 a){t->uVramAddr=a;}
void TextureSetFilter(TextureT *t,Uint32 f){t->eFilter=f;}
void TextureUpload(TextureT *,Uint8 *p){assert(p);++uploads;}
void PolyUV(Int32 u,Int32 v,Int32 w,Int32 h){U=u;V=v;W=w;H=h;}
void PolyTexture(TextureT *t){tex=t;}
void PolyColor4f(Float32,Float32,Float32,Float32){}
void PolyBlend(Uint32){}
void PolyRect(Float32 x,Float32 y,Float32 w,Float32 h){
    if(tex) {
        assert(U>=0&&V>=0&&U+W<=256&&V+H<=128);
        draws.push_back({U,V,W,H,int(x),int(y),int(w),int(h),int(tex->eFilter)});
    }
}
void FontSelect(Int32){}
void FontColor4f(Float32,Float32,Float32,Float32){}
void FontColorExact4f(Float32,Float32,Float32,Float32){}
Int32 FontGetHeight(){return 10;}
Int32 FontGetStrWidth(const Char *s){return std::strlen(s)*4;}
void FontPuts(Float32,Float32 y,const Char *s){labels.emplace_back(s);ys.push_back(int(y));}
const Char *I18nTranslate(const Char *s){return s;}
int main(){
    assert(UiIconsGetVramSize()==128*1024);
    assert(UiIconsInit(0x1000)&&uploads==1);
    CLogScreen log;
    log.AddMessage("Boot check");
    log.SetCredits(TRUE);
    log.Draw();
    std::vector<Draw> logos;
    for(auto d:draws) if(d.filter)logos.push_back(d);
    assert(logos.size()==3);
    const int uv[][4]={{2,34,252,57},{144,1,100,32},{2,93,77,34}};
    for(int i=0;i<3;i++){
        auto d=logos[i];
        assert(d.u==uv[i][0]&&d.v==uv[i][1]&&d.w==uv[i][2]&&d.h==uv[i][3]);
        assert(d.x>=0&&d.x+d.dx<=256&&d.y>=24&&d.y+d.dy<=88);
        for(int j=0;j<i;j++){
            auto p=logos[j];
            assert(d.x>=p.x+p.dx||p.x>=d.x+d.dx||d.y>=p.y+p.dy||p.y>=d.y+d.dy);
        }
    }
    assert(labels[1]=="SNESticle Revive Emulator for PS2");
    assert(labels[2]=="Modder - ReyFxck - Thomas Reis.");
    for(unsigned i=1;i<=10;i++)assert(ys[i]>=88&&ys[i]+10<=198);
    // The button icons after the logos must use nearest filtering.
    assert(!draws.back().filter);
    for(int n=0;n<80;n++)log.Input(0,PAD_DOWN);
    labels.clear();ys.clear();draws.clear();log.Draw();
    bool license=false;for(const auto &s:labels)if(s=="GPL v3+ / original MIT / NOTICE")license=true;
    assert(license&&uploads==1);
    log.Input(0,PAD_SQUARE);assert(!log.IsCredits());
    labels.clear();log.Draw();bool boot=false;for(const auto &s:labels)if(s=="Boot check")boot=true;
    assert(boot);
    puts("Credits: one IIF upload, three nonoverlapping logos, full scroll and log return PASS");
}
'''
with tempfile.TemporaryDirectory(prefix='credit-test-') as tmp:
    out=Path(tmp)
    (out/'kernel.h').write_text('')
    (out/'gs.h').write_text('#define GS_PSMCT32 0\n')
    (out/'libpad.h').write_text('#define PAD_UP 1\n#define PAD_DOWN 2\n#define PAD_SQUARE 4\n')
    # bin2c-compatible temporary header with actual production bytes
    (out/'ui_icons_iif.h').write_text(
        'static unsigned char ui_icons_iif[]={' + ','.join(map(str,atlas)) +
        '};\nstatic const unsigned int size_ui_icons_iif=sizeof(ui_icons_iif);\n')
    (out/'test.cpp').write_text(code)
    ui=root/'src/platform/ps2/ui'
    subprocess.run(['c++','-std=c++11','-O2','-DCODE_PLATFORM=1','-DCODE_DEBUG=0','-DCODE_PROFILE=0',
                    '-I'+str(out),'-I'+str(root/'src/common/base'),
                    '-I'+str(root/'src/common/render'),'-I'+str(ui),
                    str(out/'test.cpp'),str(ui/'uiIcons.cpp'),str(ui/'uiChrome.cpp'),str(ui/'uiLog.cpp'),
                    '-o',str(out/'test')],check=True)
    subprocess.run([str(out/'test')],check=True)
