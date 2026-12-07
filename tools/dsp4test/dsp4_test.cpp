// GPL-3.0-or-later. Revive integration tests using only synthetic transfers.
#include "sndsp4.h"
#include <cassert>
#include <cstdio>

static void send(SNDSP4 &d, Uint16 word)
{
    assert(d.ReadStatus(0)==0x80);
    d.WriteData(0,Uint8(word));
    assert(d.ReadStatus(0)==0x90);
    d.WriteData(0,Uint8(word>>8));
    assert(d.ReadStatus(0)==0x80);
}
static Uint16 recv(SNDSP4 &d)
{
    assert(d.ReadStatus(0)==0x80);
    Uint16 lo=d.ReadData(0);
    assert(d.ReadStatus(0)==0x90);
    Uint16 hi=d.ReadData(0);
    assert(d.ReadStatus(0)==0x80);
    return lo | (hi<<8);
}
int main()
{
    SNDSP4 d;
    // Game does not need an external firmware or even a filesystem.
    send(d,0x14);
    assert(recv(d)==0x0400);
    assert(recv(d)==0xffff);
    const Int32 cases[][2]={{3,-5},{-32768,-32768},{32767,32767},{0,42},{-16384,2}};
    for (auto &p:cases) {
        send(d,0);
        send(d,Uint16(p[0]));
        send(d,Uint16(p[1]));
        Uint32 lo=recv(d),hi=recv(d);
        assert((lo|(hi<<16))==Uint32(p[0]*p[1]));
    }
    // Reset in the middle of a command and a half-word.
    send(d,1);
    d.WriteData(0,0xab);
    d.Reset();
    assert(d.ReadStatus(0)==0x80);
    assert(recv(d)==0xffff);
    send(d,0x14);
    assert(recv(d)==0x0400);
    // Independent cartridge instances do not share the byte phase.
    SNDSP4 other;
    d.WriteData(0,0x11);
    assert(other.ReadStatus(0)==0x80);
    assert(recv(other)==0xffff);
    puts("DSP-4 direct HLE adapter: version, signed multiplication, status, reset PASS");
}
