/* SPDX-License-Identifier: GPL-3.0-or-later
 * MSU-1 rev 2 streaming media unit. No guest media is embedded.
 */
#ifndef SNMSU1_H
#define SNMSU1_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

class SNMSU1 {
    class Stream {
        FILE *file=nullptr;
        uint64_t bytes=0,base=~uint64_t(0);
        size_t count=0;
        uint8_t cache[4096];
    public:
        ~Stream(){Close();}
        void Close(){if(file)fclose(file);file=nullptr;bytes=0;base=~uint64_t(0);count=0;}
        bool Open(const char *path){
            Close();file=fopen(path,"rb");if(!file)return false;
            if(fseek(file,0,SEEK_END)!=0){Close();return false;}
            const long len=ftell(file);
            if(len<0||fseek(file,0,SEEK_SET)!=0){Close();return false;}
            bytes=uint64_t(len);return true;
        }
        uint64_t Size() const{return bytes;}
        bool Read(uint64_t off,uint8_t *out,unsigned len) {
            if(!file||off>bytes||len>bytes-off)return false;
            while(len){
                if(off<base||off-base>=count){
                    base=off&~uint64_t(4095);count=0;
                    if(base>uint64_t(LONG_MAX)||fseek(file,long(base),SEEK_SET)!=0)return false;
                    count=fread(cache,1,sizeof cache,file);
                    if(off-base>=count)return false;
                }
                unsigned n=unsigned(count-(off-base));if(n>len)n=len;
                memcpy(out,cache+(off-base),n);off+=n;out+=n;len-=n;
            }
            return true;
        }
    };
public:
    struct State {
        uint32_t magic,seek,dataPos,frame,phase,resumeFrame;
        uint16_t track,pendingTrack,resumeTrack;
        uint8_t vol,playing,repeat,error,resume,loaded;
    };
private:
    static constexpr uint32_t Magic=0x3255534d;
    Stream data,pcm;
    char prefix[1024]={};
    bool enabled=false;
    uint32_t frames=0,loop=0;
    State s{};
    static uint32_t LE32(const uint8_t *b) {
        return uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);
    }
    static int Sample(const uint8_t *b) {
        unsigned n=b[0]|(unsigned(b[1])<<8);return int(n)-(n&0x8000?65536:0);
    }
    static int16_t Clip(int n){return int16_t(n>32767?32767:n<-32768?-32768:n);}
    bool OpenTrack(unsigned track) {
        char path[1060];snprintf(path,sizeof path,"%s-%u.pcm",prefix,track);
        frames=loop=0;
        uint8_t hdr[8];
        if(!pcm.Open(path)||pcm.Size()<12||((pcm.Size()-8)&3)||
            (pcm.Size()-8)/4>UINT32_MAX||!pcm.Read(0,hdr,8)||memcmp(hdr,"MSU1",4)){
            pcm.Close();return false;
        }
        frames=uint32_t((pcm.Size()-8)/4);loop=LE32(hdr+4);
        if(loop>=frames){pcm.Close();frames=0;return false;}
        return true;
    }
    bool ReadFrame(uint32_t i,int &l,int &r) {
        uint8_t b[4];if(i>=frames||!pcm.Read(8+uint64_t(i)*4,b,4))return false;
        l=Sample(b);r=Sample(b+2);return true;
    }
    void Select(){
        s.playing=s.repeat=0;s.phase=0;s.frame=0;s.loaded=OpenTrack(s.track);s.error=!s.loaded;
        if(!s.error&&s.resume&&s.track==s.resumeTrack){
            s.frame=s.resumeFrame<frames?s.resumeFrame:0;s.resume=0;
        }
    }
public:
    bool Enabled() const{return enabled;}
    bool Attach(const char *stem){
        Detach();if(!stem||strlen(stem)>=sizeof prefix)return false;
        char path[1040];snprintf(path,sizeof path,"%s.msu",stem);
        if(!data.Open(path))return false;
        strcpy(prefix,stem);enabled=true;Reset();return true;
    }
    void Detach(){data.Close();pcm.Close();enabled=false;prefix[0]=0;Reset();}
    void Reset(){pcm.Close();frames=loop=0;s=State{};s.magic=Magic;}
    uint8_t Read(unsigned reg) {
        switch(reg&7){
        case 0:return uint8_t(2|(s.playing?0x10:0)|(s.repeat?0x20:0)|(s.error?8:0));
        case 1:{uint8_t b=0;if(data.Read(s.dataPos,&b,1)&&s.dataPos!=UINT32_MAX)++s.dataPos;return b;}
        default:return uint8_t("S-MSU1"[(reg&7)-2]);
        }
    }
    void Write(unsigned reg,uint8_t value) {
        unsigned n=reg&7;
        if(n<4){
            s.seek=(s.seek&~(0xffu<<(8*n)))|(uint32_t(value)<<(8*n));
            if(n==3)s.dataPos=s.seek;
        }else if(n==4)s.pendingTrack=uint16_t((s.pendingTrack&0xff00)|value);
        else if(n==5){s.pendingTrack=uint16_t((s.pendingTrack&255)|(unsigned(value)<<8));s.track=s.pendingTrack;Select();}
        else if(n==6)s.vol=value;
        else if(!s.error&&frames){
            if(!(value&1)&&(value&4)){s.resume=1;s.resumeTrack=s.track;s.resumeFrame=s.frame;}
            s.playing=value&1;s.repeat=(value>>1)&1;
            if(s.playing&&s.frame>=frames){s.frame=0;s.phase=0;}
        }
    }
    // Linear 44.1 kHz -> mixer-rate conversion. Integer phase survives chunks.
    void Mix(int16_t *left,int16_t *right,unsigned n,unsigned rate) {
        if(!s.playing||!rate||rate>192000)return;
        // Store fractional phase in 1/32000 units independent of block boundaries;
        // all PS2 mixer calls use 32 kHz. Other host rates use their own phase.
        if(s.phase>=rate)s.phase%=rate;
        for(unsigned i=0;i<n&&s.playing;++i){
            int l,r,nl,nr;
            if(!ReadFrame(s.frame,l,r)){s.playing=0;s.error=1;break;}
            uint32_t next=s.frame+1;
            if(next>=frames)next=s.repeat?loop:s.frame;
            if(!ReadFrame(next,nl,nr)){nl=l;nr=r;}
            if(rate==32000){
                l+=(nl-l)*int(s.phase)/32000;r+=(nr-r)*int(s.phase)/32000;
            }else{
                l+=int((int64_t(nl-l)*s.phase)/rate);r+=int((int64_t(nr-r)*s.phase)/rate);
            }
            l=l*s.vol/255;r=r*s.vol/255;
            if(left)left[i]=Clip(int(left[i])+(right?l:(l+r)/2));
            if(right)right[i]=Clip(int(right[i])+r);
            s.phase+=44100;
            while(s.phase>=rate){
                s.phase-=rate;
                if(++s.frame>=frames){
                    if(s.repeat)s.frame=loop;
                    else {s.playing=0;break;}
                }
            }
        }
    }
    State GetState() const{return s;}
    bool Restore(const State &v) {
        if(v.magic!=Magic||v.playing>1||v.repeat>1||v.error>1||v.resume>1||v.loaded>1||(v.playing&&!v.loaded)||v.phase>=192000)return false;
        // Re-open the selected PCM and reconstruct the stream cursor from logical position.
        if(v.loaded){
            if(!OpenTrack(v.track)||v.frame>frames||(v.playing&&v.frame>=frames)){
                if(s.loaded)OpenTrack(s.track);
                return false;
            }
        }else {pcm.Close();frames=loop=0;}
        s=v;return true;
    }
};
#endif
