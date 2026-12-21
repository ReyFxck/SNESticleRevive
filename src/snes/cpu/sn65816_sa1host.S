/* S-CPU for SA-1 cartridges: keep exact bus recording, omit coprocessor paths. */
#define SNCPU_ASM_EXECUTE SNCPUExecute_ASM_SA1Host
#define SNCPU_ASM_OPTABLE _SNCPU_OpTable_SA1Host
#define SNCPU_ASM_VARIANT_HOST 1
#include "sn65816.S"
