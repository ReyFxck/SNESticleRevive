#ifndef SETA_TEST_FIXTURE_H
#define SETA_TEST_FIXTURE_H
#include <stdint.h>
#include <vector>
#include "snst011.h"
#include "snst018.h"

namespace SETATest {
inline void NECOp(std::vector<uint8_t> &r,unsigned pc,uint32_t op) {
    for(unsigned i=0;i<3;++i)r[pc*3+i]=uint8_t(op>>(i*8));
}
inline uint32_t LD(unsigned dst,unsigned value){return 0xc00000u|(value<<6)|dst;}
inline uint32_t JRQM(unsigned pc){return 0x800000u|(0xbeu<<13)|(pc<<2);}
inline std::vector<uint8_t> NEC() {
    std::vector<uint8_t> r(SNST011::FirmwareBytes);
    NECOp(r,0,LD(7,0)); // 16-bit host transfers.
    NECOp(r,1,LD(6,0x1234));
    NECOp(r,2,JRQM(2));
    NECOp(r,3,LD(4,0x3ff));
    NECOp(r,4,0x9f); // DR without request -> RAM[DP].
    NECOp(r,5,LD(7,0x0400)); // 8-bit host transfers.
    NECOp(r,6,LD(6,0xabcd));
    NECOp(r,7,JRQM(7));
    NECOp(r,8,0xa00000); // JMP 0
    return r;
}
inline std::vector<uint8_t> ARM() {
    std::vector<uint8_t> r(SNST018::FirmwareBytes);
    // Original synthetic ARM program: mailbox echo plus one, conditional
    // polling, and output acknowledgment. No original firmware data.
    const uint32_t op[]={
        0xe3a00101,0xe5d01020,0xe3110008,0x0afffffc,
        0xe5d02010,0xe2822001,0xe5c02000,
        0xe5d01020,0xe3110001,0x1afffffc,0xeafffff5
    };
    for(unsigned i=0;i<sizeof(op)/sizeof(*op);++i)
        for(unsigned j=0;j<4;++j)r[i*4+j]=uint8_t(op[i]>>(8*j));
    return r;
}
}
#endif
