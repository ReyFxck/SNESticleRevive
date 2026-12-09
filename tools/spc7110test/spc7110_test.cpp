#include "snspc7110.h"
#include "snrtc4513.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include <random>
using SNSPC7110::Decoder;
// Published Fullsnes hardware research vectors. No retail ROM or firmware.
static const uint8_t compressed[][64]={
 {0x68,0x91,0x36,0x15,0xf8,0xbf,0x42,0x35,0x2f,0x67,0x3d,0xb7,0xaa,0x05,0xb4,0xf7,0x70,0x7a,0x26,0x20,0xea,0x58,0x2c,0x09,0x61,0x00,0xc5,0x00,0x8c,0x6f,0xff,0xd1,0x42,0x9d,0xee,0x7f,0x72,0x87,0xdf,0xd6,0x5f,0x92,0x65,0,0},
 {0x4b,0xf6,0x80,0x1e,0x3a,0x4c,0x42,0x6c,0xda,0x16,0x0f,0xc6,0x44,0xed,0x64,0x10,0x77,0xaf,0x50,0x00,0x05,0xc0,0x01,0x27,0x22,0xb0,0x83,0x51,0x05,0x32,0x4a,0x1e,0x74,0x93,0x08,0x76,0x07,0xe5,0x32,0x12,0xb4,0x99,0x9e,0x55,0xa3,0xf8,0},
 {0x13,0xb3,0x27,0xa6,0xf4,0x5c,0xd8,0xed,0x6c,0x6d,0xf8,0x76,0x80,0xa7,0x87,0x20,0x39,0x4b,0x37,0x1a,0xcc,0x3f,0xe4,0x3d,0xbe,0x65,0x2d,0x89,0x7e,0x0b,0x0a,0xd3,0x46,0xd5,0x0c,0x1f,0xd3,0x81,0xf3,0xad,0xdd,0xe8,0x5c,0xc0,0xbd,0x62,0xaa,0xcb,0xf8,0xb5,0x38,0}
};
int main(){
 const char expected[]="Test123.ABCDABCDAAAAAAAAaaaabbbbccccdddd7654321076543210.Test123";
 for(unsigned mode=0;mode<3;++mode){
   Decoder d;assert(d.Begin(compressed[mode],64,mode,0));
   unsigned char out[64]={};
   for(unsigned i=0;i<sizeof(expected)-1;++i){out[i]=d.Read(compressed[mode],64);if(i==21){Decoder restored;assert(restored.Restore(d.GetState()));d=restored;}}
   if(memcmp(out,expected,sizeof(expected)-1)){printf("mode %u: ",mode);for(unsigned i=0;i<sizeof(expected)-1;i++)printf("%02x ",out[i]);puts("");}
   assert(!memcmp(out,expected,sizeof(expected)-1));
 }
 puts("SPC7110 all three published decompression streams PASS");
 SNSPC7110::Chip c;
 std::vector<uint8_t> data(0x400000);
 for(unsigned mode=0;mode<3;++mode){
   unsigned source=0x100+mode*64;
   data[mode*4]=uint8_t(mode);data[mode*4+2]=uint8_t(source>>8);data[mode*4+3]=uint8_t(source);
   memcpy(data.data()+source,compressed[mode],64);
 }
 auto w=[&](unsigned a,unsigned v){c.Write(a,uint8_t(v),data.data(),data.size());};
 auto r=[&](unsigned a){return unsigned(c.Read(a,data.data(),data.size()));};
 auto ww=[&](unsigned a,unsigned v){w(a,v);w(a+1,v>>8);};
 auto rr=[&](unsigned a){return r(a)|(r(a+1)<<8);};
 auto w32=[&](unsigned a,uint32_t v){ww(a,v);ww(a+2,v>>16);};
 auto r32=[&](unsigned a){return uint32_t(rr(a))|(uint32_t(rr(a+2))<<16);};
 for(unsigned mode=0;mode<3;++mode){
   c.Reset();w(0x4804,mode);ww(0x4809,sizeof(expected)-1);ww(0x4805,0);
   assert(r(0x480c)==0x80&&r(0x480c)==0);
   for(unsigned i=0;i<sizeof(expected)-1;++i)assert(r(0x4800)==uint8_t(expected[i]));
   assert(rr(0x4809)==0);r(0x4800);assert(rr(0x4809)==0xffff);
   w(0x480b,2);ww(0x4805,2);
   assert(r(0x480c)==0x80);
   for(unsigned i=2u<<mode;i<sizeof(expected)-1;++i)assert(r(0x4800)==uint8_t(expected[i]));
 }
 c.Reset();
 data[0x10000]=0x55;assert(r(0x4810)==0);w(0x4813,1);
 assert(r(0x4810)==0x55&&r(0x4811)==1);
 c.Reset();assert(!c.SramEnabled());w(0x4830,0x80);assert(c.SramEnabled());
 data[0x100000+9]=0x12;data[0x300000+9]=0xab;assert(c.ReadMapped(data.data(),data.size(),1,9)==0x12);
 w(0x4832,3);assert(c.ReadMapped(data.data(),data.size(),1,9)==0xab);
 w(0x4811,9);w(0x4812,0);w(0x4813,0x10);assert(r(0x4810)==0x12&&r(0x4811)==10);
 // Signed negative step, paired offset mode activation.
 w(0x4818,5);ww(0x4816,0xffff);ww(0x4814,0);r(0x4810);assert(r(0x4811)==9);
 w(0x4818,2);ww(0x4814,0);assert(r(0x4810)==0x12&&rr(0x4814)==1);
 auto state=c.GetState();SNSPC7110::Chip resumed;assert(resumed.Restore(state));
 assert(resumed.Read(0x4810,data.data(),data.size())==c.Read(0x4810,data.data(),data.size()));
 std::mt19937 gen(7110);
 // Stress arbitrary inputs and confirm exact mid-stream state continuation.
 for(unsigned mode=0;mode<3;++mode){
   for(unsigned trial=0;trial<256;++trial){
     uint8_t bytes[64];
     for(auto &b:bytes)b=uint8_t(gen());
     Decoder d,e;assert(d.Begin(bytes,sizeof bytes,mode,trial&63));
     for(unsigned i=0;i<23;++i)d.Read(bytes,sizeof bytes);
     assert(e.Restore(d.GetState()));
     for(unsigned i=0;i<64;++i){
       const auto a=d.Read(bytes,sizeof bytes), b=e.Read(bytes,sizeof bytes);
       assert(a==b);
     }
   }
 }
 puts("SPC7110 768 randomized stream/state checks PASS");
 for(unsigned i=0;i<2000;++i){
   uint32_t a=gen(),b=gen()&65535;w(0x482e,0);w32(0x4820,a);ww(0x4824,b);
   assert(r32(0x4828)==(a&65535)*b);
   ww(0x4826,b);assert(r32(0x4828)==(b?a/b:0));assert(rr(0x482c)==(b?a%b:a&65535));
 }
 w(0x482e,1);ww(0x4820,0xfffd);ww(0x4824,7);assert(r32(0x4828)==uint32_t(-21));
 w32(0x4820,0x80000000);ww(0x4826,0xffff);assert(r32(0x4828)==0x80000000&&rr(0x482c)==0);
 ww(0x4826,0);assert(r32(0x4828)==0&&rr(0x482c)==0);
 // RTC protocol with deterministic battery time and calendar rollover.
 SNSPC7110::RTC4513 rtc;
 uint8_t battery[SNSPC7110::RTC4513::BatteryBytes]={};
 auto rw=[&](unsigned a,unsigned v,uint32_t t){rtc.Write(a,uint8_t(v),battery,t);};
 const uint32_t base=1709251199; // 2024-02-29 23:59:59 UTC
 rw(0x4840,1,base);rw(0x4841,12,base);rw(0x4841,0,base);
 const uint8_t before[]={9,5,9,5,3,2,9,2,2,0,4,2};
 for(auto v:before)assert(rtc.Read(0x4841,battery,base)==v);
 rw(0x4840,0,base);rw(0x4840,1,base+1);rw(0x4841,12,base+1);rw(0x4841,0,base+1);
 const uint8_t after[]={0,0,0,0,0,0,1,0,3,0,4,2};
 for(auto v:after)assert(rtc.Read(0x4841,battery,base+1)==v);
 rw(0x4840,0,base+1);rw(0x4840,1,base+1);rw(0x4841,3,base+1);
 rw(0x4841,15,base+1);rw(0x4841,6,base+1);rw(0x4840,0,base+1);
 rtc.Reset();rw(0x4840,1,base+3601);rw(0x4841,12,base+3601);rw(0x4841,0,base+3601);
 for(auto v:after)assert(rtc.Read(0x4841,battery,base+3601)==v);
 puts("RTC4513 battery, leap-day rollover, stop and serial protocol PASS");
 puts("SPC7110 register unit: directory/seek, status, bank/offset, 2000 multiply/divide pairs and state PASS");
}
