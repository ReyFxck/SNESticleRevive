/* SPDX-License-Identifier: GPL-3.0-or-later
 * Conservative automatic peripheral selection. Optional mouse/lightgun
 * compatibility alone must not disconnect the regular controller.
 */
#ifndef SNPERIPHERAL_H
#define SNPERIPHERAL_H
#include <string.h>
namespace SNPeripheral {
enum Mode { Pad, Mouse, Scope, Justifier, NTT, TwinTap };
inline Mode Detect(const char *title) {
    if(!title)return Pad;
    char t[64]={};unsigned j=0;
    for(unsigned i=0;title[i]&&j<sizeof(t)-1;++i) {
        unsigned char c=title[i];
        if(c>='a'&&c<='z')c-=32;
        if(c==' '||c=='\''||c=='-'||c=='.'||c=='!')continue;
        t[j++]=char(c);
    }
    if(!strncmp(t,"SUPERSCOPE6",11)||!strncmp(t,"YOSHISSAFARI",12)||
       !strncmp(t,"BATTLECLASH",11)||!strncmp(t,"METALCOMBAT",11)||
       !strncmp(t,"XZONES",6)||!strcmp(t,"XZONE"))return Scope;
    if(!strncmp(t,"LETHALENFORCERS",15))return Justifier;
    if(!strncmp(t,"MARIOPAINT",10)||!strncmp(t,"MARIO&WARIO",11)||
       !strncmp(t,"MARIOANDWARIO",13))return Mouse;
    if(!strcmp(t,"NTTJRAPAT"))return NTT;
    if(!strcmp(t,"QUIZOHSUPER"))return TwinTap;
    return Pad;
}
}
#endif
