/* SPDX-License-Identifier: GPL-3.0-or-later
 * Conservative automatic peripheral selection. Optional mouse/lightgun
 * compatibility alone must not disconnect the regular controller.
 */
#ifndef SNPERIPHERAL_H
#define SNPERIPHERAL_H
#include <string.h>
namespace SNPeripheral {
enum Mode { Pad, Mouse, Scope, Justifier, NTT, TwinTap, Pachinko, Miracle, MACS, Barcode };
inline Mode Detect(const char *title) {
    if(!title)return Pad;
    char t[64]={};unsigned j=0;
    for(unsigned i=0;i<21&&title[i];++i) {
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
    if(!strncmp(t,"MAC:BASICRIFLE",14)||!strncmp(t,"MAC:MOVINGTARGET",16))
        return MACS;
    if(!strcmp(t,"MIRACLE"))return Miracle;
    const char pachinko[]="\xcb\xaf\xbb\xc2\xca\xdf\xc1\xdd";
    if(!strncmp(t,pachinko,8)||!strncmp(t,"HISSATSUPACHINKO",16)||
       !strncmp(t,"GANSOPACHINKO",13))return Pachinko;
    if(!strncmp(t,"BARCODEBATTLER",14)||!strncmp(t,"CONVENIWARS",11))
        return Barcode;
    return Pad;
}
}
#endif
