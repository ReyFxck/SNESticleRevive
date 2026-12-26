#include "sncx4.h"
#include <chrono>
#include <cstdio>
static void w(SNCX4& c,int a,int v,int n=2){for(int i=0;i<n;++i)c.Write(a+i,Uint8(unsigned(v)>>(8*i)));}
// Host-only microbenchmark: 1M coordinate commands per measured run.
// The checksum may differ between versions when rotation math is corrected.
int main(){
 SNCX4 c;
 unsigned hash=0;
 const int N=1000000;
 for(int repeat=0;repeat<1;++repeat){
 const auto start=std::chrono::steady_clock::now();
 for(int i=0;i<N;++i){
  w(c,0x7f81,20+(i&63));w(c,0x7f84,-30);w(c,0x7f87,52);
  w(c,0x7f89,i&127,1);w(c,0x7f8a,(i>>3)&127,1);w(c,0x7f8b,(i>>6)&127,1);w(c,0x7f90,256);
  c.Write(0x7f4f,0x2d);hash+=c.Read(0x7f80);
 }
 const auto end=std::chrono::steady_clock::now();
 std::printf("%.3f ms %u\n",std::chrono::duration<double,std::milli>(end-start).count(),hash);
 }
}
