#include "sngsuplanes.h"
#include "sngsustore.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
extern "C" void TestGsuPack(const Uint8*,Uint32,Uint32,Uint8*);
extern "C" void TestGsuLegacyPack(const Uint8*,Uint32,Uint32,Uint8*);
static Uint32 rng=0xb714fed;
static Uint8 randomByte() { rng=rng*1664525u+1013904223u; return rng>>24; }
int main() {
 for(unsigned pixel=0;pixel<8;++pixel) for(unsigned bit=0;bit<8;++bit) {
  Uint8 colors[9]={0}; colors[pixel+1]=1u<<bit;
  assert(SNGSUPackPixelPlanes(colors+1)==((Uint64)(1u<<(7-pixel))<<(bit*8)));
 }
 unsigned cases=0;
 for(unsigned pass=0;pass<65536;++pass) {
  alignas(8) Uint8 colors[8];
  for(auto &c:colors) c=randomByte();
  assert(SNGSUPackAlignedPixelPlanesMSB(colors)==SNGSUPackPixelPlanesMSB(colors));
 }
 for(unsigned shift=0;shift<16;++shift) {
  Uint8 input[32]; alignas(16) Uint8 output[48];
  for(auto &c:input) c=randomByte();
  memset(output,0xa5,sizeof output);
  SNGSUCopyCodeLine(output+16,input+shift);
  assert(!memcmp(output+16,input+shift,16));
  for(unsigned i=0;i<16;++i) assert(output[i]==0xa5 && output[i+32]==0xa5);
 }
 unsigned spans=0;
 for(unsigned start=0;start<8;++start) for(unsigned count=0;count<=8-start;++count)
  for(unsigned pass=0;pass<256;++pass) {
   alignas(8) Uint8 actual[8], expected[8];
   for(auto &c:actual) c=randomByte();
   memcpy(expected,actual,8);
   Uint8 even=randomByte(), odd=randomByte();
   for(unsigned k=start;k<start+count;++k) expected[k]=(k&1)?odd:even;
   SNGSUFillAlignedPixelSpan(actual,start,count,even,odd);
   assert(!memcmp(actual,expected,8)); ++spans;
  }
 for(unsigned word=0;word<65536;++word) for(unsigned bit=0;bit<8;++bit) {
  const Uint8 p[3]={0,(Uint8)word,(Uint8)(word>>8)};
  assert(SNGSUReadPlanePair(p+1,bit)==(((p[1]>>bit)&1)|(((p[2]>>bit)&1)<<1)));
 }
 printf("Pixel spans: PASS (%u); plane pairs: PASS (524288)\n",spans);
 unsigned stores=0;
 for(unsigned start=0;start<16;++start) for(unsigned count=0;count<=64;++count)
  for(unsigned pass=0;pass<16;++pass) {
   alignas(16) Uint8 actual[160], expected[160];
   memset(actual,0x5a,sizeof actual); memcpy(expected,actual,sizeof actual);
   Uint16 value=(Uint16)(randomByte() | (randomByte()<<8));
   for(unsigned i=0;i<count;++i) { expected[start+2*i]=(Uint8)value; expected[start+2*i+1]=(Uint8)(value>>8); }
   SNGSUStoreCompleteWords(actual+start,count,value);
   assert(!memcmp(actual,expected,sizeof actual)); ++stores;
  }
 printf("Aligned planes: PASS (65536); packed store: PASS (%u guard/alignment cases)\n",stores);

 for(unsigned flags=0;flags<256;++flags) for(unsigned pass=0;pass<128;++pass)
  for(unsigned bpp=2;bpp<=8;bpp*=2) {
   Uint8 colors[9], actual[10], expected[10];
   for(auto &c:colors) c=randomByte();
   for(auto &c:actual) c=randomByte();
   memcpy(expected,actual,sizeof actual);
   TestGsuPack(colors+1,flags,bpp,actual+1);
   TestGsuLegacyPack(colors+1,flags,bpp,expected+1);
   assert(!memcmp(actual,expected,sizeof actual)); ++cases;
  }
 printf("GSU planes: PASS (%u cases, every coverage mask, 2/4/8bpp, unaligned colors, guards)\n",cases);
}
