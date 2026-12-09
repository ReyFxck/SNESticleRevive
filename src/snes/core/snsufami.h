/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SNSUFAMI_H
#define SNSUFAMI_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace SNSufami {
constexpr unsigned MiB=0x100000, BiosBytes=0x40000;
inline bool Bios(const uint8_t *r,size_t n){
    return r&&n>=BiosBytes&&!memcmp(r,"BANDAI SFC-ADX",14)&&!memcmp(r+16,"SFC-ADX BACKUP",14);
}
inline bool Mini(const uint8_t *r,size_t n){
    if(!r||n<64||memcmp(r,"BANDAI SFC-ADX",14)||!memcmp(r+16,"SFC-ADX BACKUP",14))return false;
    const unsigned declared=unsigned(r[0x36])*0x20000;
    return declared>=0x20000&&declared<=MiB&&(declared&(declared-1))==0&&n>=declared&&r[0x37]<=64;
}
inline unsigned RomBytes(const uint8_t *r,size_t n){return Mini(r,n)?unsigned(r[0x36])*0x20000:0;}
inline unsigned RamBytes(const uint8_t *r,size_t n){return Mini(r,n)?unsigned(r[0x37])*2048:0;}
inline bool Expand(uint8_t *p,size_t size){
    const unsigned n=RomBytes(p,size);
    if(!n)return false;
    for(unsigned i=n;i<MiB;i+=n)memcpy(p+i,p,n);
    return true;
}
}
#endif
