/* Optional comparison against personally supplied DSP-3 microcode.
 * The existing NEC model is used as a functional oracle only, with a padded
 * program/data buffer; the DSP-3 HLE itself never loads a firmware file.
 */
#include "sndsp3.h"
#include "snst011.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <cassert>
#include <vector>
struct Test {
 unsigned char ram[4096]={},rom[53248]={}; SNST011 ref; SNDSP3 hle;
 explicit Test(const char *path){unsigned char b[8192];FILE*f=fopen(path,"rb");assert(f);assert(fread(b,1,sizeof b,f)==sizeof b && fgetc(f)==EOF);fclose(f);memcpy(rom,b,6144);memcpy(rom+49152,b+6144,2048);assert(ref.Load(rom,sizeof rom));run();}
 void run(){ref.Run(ram,2000000);}
 void reset(){memset(ram,0,sizeof ram);ref.Reset();hle.Reset();run();}
 void check(){if(uint8_t(ref.GetState().sr>>8)!=hle.ReadStatus(0)){printf("status %x vs %x at pc %x\n",ref.GetState().sr>>8,hle.ReadStatus(0),ref.GetState().pc);abort();}}
 void w(unsigned v){check();ref.WritePort(ram,0,v);hle.WriteData(0,v);run();}
 void ww(unsigned v){w(v&255);w(v>>8);}
 unsigned r(){check();unsigned a=ref.ReadPort(ram,0),b=hle.ReadData(0);run();if(a!=b){printf("data %x vs %x at pc %x\n",a,b,ref.GetState().pc);abort();}return a;}
 unsigned rr(){unsigned a=r();return a|(r()<<8);}
 void finish(){check();assert(hle.ReadStatus(0)==0x84);}
};
int main(int argc,char **argv){assert(argc==2);setbuf(stdout,nullptr);Test t(argv[1]);std::mt19937 rng(0x5350);
 for(int i=0;i<100;i++){unsigned x=rng()%32,y=rng()%32;t.w(6);t.ww(0x2020);t.w(3);t.ww(x|(y<<8));t.rr();t.finish();t.w(7);t.w(rng()%6);t.ww(x|(y<<8));t.rr();t.rr();t.finish();t.w(0x3e);t.ww(x|(y<<8));t.rr();t.finish();}
 puts("geometry 300 cmds");
 for(unsigned i=0;i<200;i++){
   t.reset();unsigned ox=rng()%1024,oy=rng()%1024;
   int dx=int(rng()%1600)-800,dy=int(rng()%800)-400;
   t.w(0x10);for(unsigned j=0;j<3;j++)t.ww(0);t.ww(0x8000);t.finish();
   t.w(2);t.ww(ox);t.ww(oy);t.ww((rng()%4)*2);t.ww(uint16_t(ox+dx));t.ww(uint16_t(oy+dy));
   unsigned flag=t.rr();t.rr();
   if(!(flag&0x8000))t.rr();
   if(flag&0x8000)t.rr();else {t.ww(0);t.ww(0x8000);}
   t.finish();
 }
 puts("coordinate stream 200 cases");
 for(unsigned test=0;test<120;test++){
   t.reset();unsigned w=8+rng()%56,h=8+rng()%56,x=rng()%w,y=rng()%h;
   unsigned radius=3+rng()%9;
   t.w(6);t.ww(w|(h<<8));t.w(0x3e);t.ww(x|(y<<8));t.rr();
   t.w(0x1e);t.ww(radius<<8);
   unsigned count=0;
   while(t.rr()!=0xffff){t.w((rng()%7==0?128:0)|(rng()&127));t.w(rng()%8);++count;assert(count<=396);}
   assert(count==3*radius*(radius+1));
   t.ww((1+rng()%radius)<<8);
   count=0;while(t.rr()!=0xffff){t.r();++count;assert(count<=396);}
   t.finish();
 }
 puts("pathfinding 120 maps");
 for(unsigned test=0;test<80;test++){
   t.reset();unsigned w=8+rng()%56,h=8+rng()%56,x=rng()%w,y=rng()%h;
   t.w(6);t.ww(w|(h<<8));t.w(0x3e);t.ww(x|(y<<8));t.rr();
   for(unsigned pass=0;pass<3;pass++){
     unsigned lo=pass?rng()%5+1:0,hi=lo+3+rng()%(9-lo);
     t.w(0x1e);t.ww(lo|(hi<<8));
     unsigned count=0;
     while(t.rr()!=0xffff){t.w((rng()%5==0?128:0)|(rng()&127));t.w(rng()&255);++count;assert(count<=396);}
     unsigned outlo=rng()%hi; t.ww(outlo|(hi<<8));
     count=0;while(t.rr()!=0xffff){t.r();++count;assert(count<=396);}
     t.finish();
   }
 }
 puts("pathfinding 240 incremental maps");


 for(int i=0;i<100;i++){t.w(0x18);t.ww(2);for(int j=0;j<2;j++){for(int k=0;k<8;k++)t.w(rng()&255);for(int k=0;k<4;k++)t.rr();}t.finish();}
 puts("bitmap 200 blocks");
 for(unsigned cmd:{0x0f,0x2f,0x1f}){t.w(cmd);t.ww(0);for(unsigned i=0;i<(cmd==0x1f?1024:1);i++)t.rr();t.finish();}
 puts("ROM/test/version");
 for(unsigned test=0;test<120;test++) {
  std::vector<unsigned> bits, symbols, groups, offsets;
  auto append=[&](unsigned x,unsigned n){for(unsigned i=n;i>0;--i)bits.push_back((x>>(i-1))&1);};
  unsigned groupCount=test&1?8:4,total=0;
  for(unsigned i=0;i<groupCount;i++){offsets.push_back(total);groups.push_back(1+rng()%5);total+=1u<<groups.back();}
  unsigned sym=0;
  for(unsigned i=0;i<total;i++){unsigned c=i&&sym<=492?rng()%4:0;append(c,2);if(c==0){sym=rng()%512;append(sym,9);}else if(c==1){sym=(sym+1)&511;}else if(c==2){unsigned n=rng()%2;append(n,1);sym=(sym+2+n)&511;}else{unsigned n=rng()%16;append(n,4);sym=(sym+4+n)&511;}symbols.push_back(sym);}
  append(groupCount==8,1);for(unsigned n:groups)append(n-1,3);
  unsigned count=100;
  for(unsigned i=0;i<count;i++){unsigned a=rng()%groupCount,b=rng()%(1u<<groups[a]);append(a,groupCount==8?3:2);append(b,groups[a]);if(symbols[offsets[a]+b]&256){unsigned wide=rng()%2;append(wide,1);append(rng()& (wide?4095:255),wide?12:8);}}
  while(bits.size()%16)bits.push_back(0);
  t.w(0x38);t.ww(total);t.ww(count);
  unsigned pos=0,outputs=0;
  while(t.hle.ReadStatus(0)!=0x84){if(t.hle.ReadStatus(0)&0x40){assert(pos<bits.size());unsigned w=0;for(int j=0;j<16;j++)w=(w<<1)|bits[pos++];t.ww(w);}else {t.rr();outputs++;}assert(outputs<=count*2);}
  t.finish();
 }
 puts("decode 120 varied streams");
}
