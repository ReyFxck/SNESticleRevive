/* SA-1 specialization for slices with no remaining ROM contention. */
#define SNCPU_ASM_EXECUTE SNCPUExecute_ASM_SA1NoROM
#define SNCPU_ASM_OPTABLE _SNCPU_OpTable_SA1NoROM
#define SNCPU_ASM_VARIANT_SA1 1
#define SNCPU_ASM_SA1_BURST SNCPUExecute_ASM_SA1NoROMBurst
#define SNCPU_SA1_ROM_EMPTY 1
#include "sn65816.S"

