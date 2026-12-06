// Compile-only EE fixture. No ROM or hardware access: validates assembler
// syntax and code generation for the opt-in store and cache-fill kernels.
#include "sngsustore.h"
extern "C" void SnesMMIStoreFixture(Uint8 *dst, Uint32 count, Uint16 word)
{
    SNGSUStoreCompleteWords(dst, count, word);
}
extern "C" void SnesMMICopyFixture(Uint8 *dst, const Uint8 *src)
{
    SNGSUCopyCodeLine(dst, src);
}
