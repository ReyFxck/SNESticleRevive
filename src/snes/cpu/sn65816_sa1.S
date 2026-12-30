/* Coprocessor specialization: no host bus recorder in the hot path. */
#define SNCPU_ASM_EXECUTE SNCPUExecute_ASM_SA1Special
#define SNCPU_ASM_OPTABLE _SNCPU_OpTable_SA1Special
#define SNCPU_ASM_VARIANT_SA1 1
#define SNCPU_ASM_SA1_BURST SNCPUExecute_ASM_SA1SpecialBurst
#include "sn65816.S"

