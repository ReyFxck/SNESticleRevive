/* SPDX-License-Identifier: GPL-3.0-or-later
 * Original DSP-3 command implementation based on documented hardware behavior.
 * No executable firmware or code from another emulator.
 */
#ifndef SNDSP3_H
#define SNDSP3_H
#include "types.h"
#include "sndsp.h"
#include "sndsp3_data.h"
#include <stddef.h>
#include <string.h>

class SNDSP3 : public ISNDSP {
    enum Stage : uint8_t {
        Idle, Grid, Cell, Start, Direction, Adjacent, NeighborXY, NeighborOffset,
        BitmapCount, BitmapInput, BitmapOutput, TestInput, TestOutput,
        VersionInput, VersionOutput, DumpInput, DumpOutput,
        DecodeSymbols, DecodeCount, DecodeInput, DecodeOutput,
        ObjOriginX, ObjOriginY, ObjIndex, ObjX, ObjY, ObjFlag, ObjFirst, ObjSecond,
        ObjCommit, ObjInit, StageCount
    };
    enum Phase : uint8_t { Symbol, SymbolExtra, Tree, TreeLengths, Branch, Leaf, OffsetFlag, Offset, PhaseCount };
    struct State {
        uint32_t magic, buffer;
        uint16_t dr, width, height, start, neighbor, index, remaining,
                 numSymbols, numDecoded, symbol, treeTotal, dumpIndex;
        uint16_t symbols[512], treeOffset[8];
        uint8_t treeBits[8], bitmap[8], plane[8];
        uint8_t stage, half, direction, byteIndex, phase, bits, code,
                groups, branchIndex, offsetBits, unsupported, pendingUnsupported;
        uint16_t objX, objY, objDX, objDY, objAdjusted, objFlags;
    };
    State s{};
    static constexpr unsigned Magic=0x33505344u; // DSP3
    static int32_t Signed(uint16_t a) {return int32_t(a)-(a&0x8000?65536:0);}
    static uint16_t CellOffset(unsigned w,unsigned x,unsigned y) {
        // Firmware doubles a 16-bit product, then arithmetic shifts it right.
        const uint16_t a=uint16_t((w*y+x)&0x7fff);
        return uint16_t(a|((a&0x4000)<<1));
    }
    void StageNext(Stage p) {s.stage=p;s.half=0;}
    void Finish() {StageNext(Idle);s.dr=0x80;}
    void Unsupported(uint8_t op) {s.unsupported=op;s.pendingUnsupported=1;Finish();}
    bool IsByte() const {return s.stage==Idle || s.stage==Direction || s.stage==BitmapInput;}
    bool Take(unsigned n,unsigned &v) {
        if(s.bits<n)return false;
        s.bits=uint8_t(s.bits-n);
        v=(s.buffer>>s.bits)&((1u<<n)-1);
        s.buffer&=(1u<<s.bits)-1;
        return true;
    }
    void DecodePump() {
        if(!s.remaining){Finish();return;}
        unsigned v=0;
        while(true) {
            switch(s.phase) {
            case Symbol:
                if(!Take(2,v)){StageNext(DecodeInput);return;}
                s.code=uint8_t(v);s.phase=SymbolExtra;break;
            case SymbolExtra: {
                static constexpr uint8_t lengths[]={9,0,1,4};
                static constexpr uint8_t increments[]={0,1,2,4};
                if(!Take(lengths[s.code],v)){StageNext(DecodeInput);return;}
                const unsigned next=s.code?s.symbol+increments[s.code]+v:v;
                if(next>511){Unsupported(0x38);return;}
                s.symbol=uint16_t(next);
                s.symbols[s.numDecoded++]=s.symbol;
                s.phase=s.numDecoded==s.numSymbols?Tree:Symbol;
                break;
            }
            case Tree:
                if(!Take(1,v)){StageNext(DecodeInput);return;}
                s.groups=uint8_t(v?8:4);s.branchIndex=0;s.treeTotal=0;s.phase=TreeLengths;break;
            case TreeLengths:
                if(!Take(3,v)){StageNext(DecodeInput);return;}
                s.treeOffset[s.branchIndex]=s.treeTotal;
                s.treeBits[s.branchIndex]=uint8_t(v+1);
                s.treeTotal=uint16_t(s.treeTotal+(1u<<(v+1)));
                if(++s.branchIndex==s.groups)s.phase=Branch;
                break;
            case Branch:
                if(!Take(s.groups==8?3:2,v)){StageNext(DecodeInput);return;}
                s.branchIndex=uint8_t(v);s.phase=Leaf;break;
            case Leaf:
                if(!Take(s.treeBits[s.branchIndex],v)){StageNext(DecodeInput);return;}
                v+=s.treeOffset[s.branchIndex];
                if(v>=s.numSymbols){Unsupported(0x38);return;}
                s.dr=s.symbols[v];s.phase=Branch;
                if(s.dr&0x100){s.dr=uint16_t(0x8000|(s.dr-0x100+2));s.phase=OffsetFlag;}
                else --s.remaining;
                StageNext(DecodeOutput);return;
            case OffsetFlag:
                if(!Take(1,v)){StageNext(DecodeInput);return;}
                s.offsetBits=uint8_t(v?12:8);s.phase=Offset;break;
            case Offset:
                if(!Take(s.offsetBits,v)){StageNext(DecodeInput);return;}
                s.dr=uint16_t(v);--s.remaining;s.phase=Branch;
                StageNext(DecodeOutput);return;
            default:Finish();return;
            }
        }
    }
    void BitmapWord() {
        s.dr=uint16_t(s.plane[s.byteIndex]|(unsigned(s.plane[s.byteIndex+1])<<8));
        s.byteIndex+=2;StageNext(BitmapOutput);
    }
    void BitmapConvert() {
        memset(s.plane,0,sizeof(s.plane));
        for(unsigned row=0;row<8;++row)
            for(unsigned bit=0;bit<8;++bit)
                s.plane[bit]|=uint8_t(((s.bitmap[row]>>bit)&1)<<(7-row));
        s.byteIndex=0;BitmapWord();
    }
    void Complete() {
        const uint16_t word=s.dr;
        switch(s.stage) {
        case Idle:
            switch(uint8_t(word)) {
            case 0x02: StageNext(ObjOriginX);break;
            case 0x10: StageNext(ObjInit);break;
            case 0x03: StageNext(Cell);break;
            case 0x06: StageNext(Grid);break;
            case 0x07: StageNext(Direction);break;
            case 0x18: StageNext(BitmapCount);break;
            case 0x38: StageNext(DecodeSymbols);break;
            case 0x3e: StageNext(Start);break;
            case 0x0f: StageNext(TestInput);break;
            case 0x1f: StageNext(DumpInput);break;
            case 0x2f: StageNext(VersionInput);break;
            default: if(uint8_t(word)==0x80)Finish();else Unsupported(uint8_t(word));break;
            } break;
        case ObjInit:
            // Initialization stream is terminated by the high bit.
            if(word&0x8000)Finish();
            break;
        case ObjOriginX:s.objFlags=0;s.objX=word;StageNext(ObjOriginY);break;
        case ObjOriginY:s.objY=word;StageNext(ObjIndex);break;
        case ObjIndex:
            if(word&0x8000){Finish();break;}
            if(word>=8){Unsupported(0x02);break;}
            s.objFlags=0;StageNext(ObjX);break;
        case ObjX: {
            s.objDX=uint16_t(word-s.objX);
            const int32_t x=Signed(s.objDX);
            s.objAdjusted=s.objDX;
            s.objFlags=uint16_t(x < -64 || x >= 320 ? 0x8000 : 0);
            if(x>=512)s.objAdjusted=uint16_t(x-1024);
            else if(x < -512)s.objAdjusted=uint16_t(x+1024);
            StageNext(ObjY);break;
        }
        case ObjY: {
            s.objDY=uint16_t(word-s.objY);
            const int32_t y=Signed(s.objDY);
            if(y < -64 || y >= 288)s.objFlags|=0x8000;
            if(y>=-64 && y<288)s.objFlags|=1;
            // For a rejected coordinate the status USF1 remains set.
            s.dr=s.objFlags;StageNext(ObjFlag);break;
        }
        case ObjFlag:
            s.dr=(s.objFlags&0x8000)?s.objAdjusted:s.objDX;
            StageNext(ObjFirst);break;
        case ObjFirst:
            if(s.objFlags&0x8000){s.dr=0x8000;StageNext(ObjIndex);}
            else {s.dr=s.objDY;StageNext(ObjSecond);}
            break;
        case ObjSecond:s.dr=0x8000;StageNext(ObjCommit);break;
        case ObjCommit:
            StageNext(ObjIndex);break;
        case Grid:s.width=word&255;s.height=word>>8;Finish();break;
        case Cell:case Start:
            if(s.stage==Start)s.start=word;
            s.dr=CellOffset(s.width,word&255,word>>8);
            StageNext(TestOutput);break;
        case Direction:s.direction=uint8_t(word);StageNext(Adjacent);break;
        case Adjacent: {
            const unsigned p=(0x3b2u+unsigned(s.direction)*2)&1023;
            int32_t x=word&255,y=word>>8;
            const int32_t dx=Signed(SNDSP3Data::Words[(p+1)&1023]),dy=Signed(SNDSP3Data::Words[p]);
            if(x&1)y+=dx&1;
            x+=dx;y+=dy;
            if(y<0)y+=s.height;else if(y>=s.height)y-=s.height;
            if(x<0)x+=s.width;else if(x>=s.width)x-=s.width;
            s.dr=uint16_t(uint16_t(x)|(uint16_t(y)<<8));
            s.neighbor=CellOffset(s.width,uint16_t(x),uint16_t(y));
            StageNext(NeighborXY);break;
        }
        case NeighborXY:s.dr=s.neighbor;StageNext(NeighborOffset);break;
        case NeighborOffset:Finish();break;
        case BitmapCount:
            s.remaining=word;s.byteIndex=0;
            if(word)StageNext(BitmapInput);else Finish();
            break;
        case BitmapInput:
            s.bitmap[s.byteIndex++]=uint8_t(word);
            if(s.byteIndex==8)BitmapConvert();
            break;
        case BitmapOutput:
            if(s.byteIndex<8)BitmapWord();
            else if(--s.remaining){s.byteIndex=0;StageNext(BitmapInput);}
            else Finish();
            break;
        case TestInput:s.dr=0;StageNext(TestOutput);break;
        case VersionInput:s.dr=0x0300;StageNext(VersionOutput);break;
        case TestOutput:case VersionOutput:Finish();break;
        case DumpInput:s.dumpIndex=0;s.dr=SNDSP3Data::Words[0];StageNext(DumpOutput);break;
        case DumpOutput:
            if(++s.dumpIndex==1024)Finish();
            else s.dr=SNDSP3Data::Words[s.dumpIndex];
            break;
        case DecodeSymbols:
            if(!word||word>512){Unsupported(0x38);break;}
            s.numSymbols=word;StageNext(DecodeCount);break;
        case DecodeCount:
            if(!word){Finish();break;}
            s.remaining=word;s.numDecoded=0;s.symbol=0;s.buffer=0;s.bits=0;s.phase=Symbol;
            StageNext(DecodeInput);break;
        case DecodeInput:
            // At most 11 pending bits before the next 16-bit word arrives.
            if(s.bits>15){Unsupported(0x38);break;}
            s.buffer=(s.buffer<<16)|word;s.bits+=16;DecodePump();break;
        case DecodeOutput:DecodePump();break;
        default:Finish();break;
        }
    }
    void Transfer() {
        if(IsByte()||s.half){s.half=0;Complete();}
        else s.half=1;
    }
public:
    static constexpr size_t StateBytes=sizeof(State);
    SNDSP3(){Reset();}
    void Reset() override {memset(&s,0,sizeof(s));s.magic=Magic;Finish();}
    Uint8 ReadStatus(Uint32) override {
        const bool objFlag=(s.stage==ObjY || s.stage==ObjFlag || s.stage==ObjFirst || s.stage==ObjIndex) && (s.objFlags&0x8000);
        return uint8_t(0x80|(IsByte()?4:0)|(s.half?0x10:0)|((s.stage==DecodeInput || objFlag)?0x40:0));
    }
    Uint8 ReadData(Uint32) override {
        const uint8_t out=uint8_t(s.dr>>(s.half?8:0));Transfer();return out;
    }
    void WriteData(Uint32,Uint8 data) override {
        s.dr=s.half?uint16_t((s.dr&0xff)|(unsigned(data)<<8)):uint16_t((s.dr&0xff00)|data);
        Transfer();
    }
    bool ConsumeUnsupported(uint8_t &op) {
        if(!s.pendingUnsupported)return false;
        s.pendingUnsupported=0;op=s.unsupported;return true;
    }
    bool SaveState(Uint8 *data,size_t bytes) const {
        if(!data||bytes!=StateBytes)return false;
        memcpy(data,&s,sizeof(s));return true;
    }
    bool RestoreState(const Uint8 *data,size_t bytes) {
        if(!data||bytes!=StateBytes)return false;
        State v;memcpy(&v,data,sizeof(v));
        if(v.magic!=Magic||v.stage>=StageCount||v.half>1||v.width>255||v.height>255||
           v.byteIndex>8||v.bits>31||v.phase>=PhaseCount||v.code>3||v.numSymbols>512||
           v.numDecoded>v.numSymbols||v.groups>8||v.branchIndex>8||v.dumpIndex>1024||
           v.offsetBits>12||v.pendingUnsupported>1)return false;
        if(v.stage==BitmapInput&&v.byteIndex>=8)return false;
        if(v.stage==BitmapOutput&&(v.byteIndex<2||v.byteIndex>8||(v.byteIndex&1)||!v.remaining))return false;
        if(v.stage==DumpOutput&&v.dumpIndex>=1024)return false;
        if(v.stage==DecodeInput||v.stage==DecodeOutput){
            if(!v.numSymbols || (v.stage==DecodeInput&&(!v.remaining||v.bits>15)))return false;
            if(v.stage==DecodeOutput&&v.phase!=Branch&&v.phase!=OffsetFlag)return false;
            if(v.phase==Symbol||v.phase==SymbolExtra){
                if(v.numDecoded>=v.numSymbols)return false;
            } else if(v.phase!=Tree){
                if(v.groups!=4&&v.groups!=8)return false;
                if(v.phase==TreeLengths&&v.branchIndex>=v.groups)return false;
                if(v.phase==Leaf&&(v.branchIndex>=v.groups||v.treeBits[v.branchIndex]<1||
                                   v.treeBits[v.branchIndex]>8))return false;
                if(v.phase>=Branch)for(unsigned i=0;i<v.groups;++i)
                    if(v.treeBits[i]<1||v.treeBits[i]>8)return false;
                if(v.phase==Offset&&v.offsetBits!=8&&v.offsetBits!=12)return false;
            }
        }
        for(unsigned i=0;i<8;++i)if(v.treeBits[i]>8||v.treeOffset[i]>2048)return false;
        s=v;return true;
    }
};
#endif
