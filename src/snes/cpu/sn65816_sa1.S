/* Coprocessor specialization: no host bus recorder in the hot path. */
#define SNCPU_ASM_EXECUTE SNCPUExecute_ASM_SA1Special
#define SNCPU_ASM_OPTABLE _SNCPU_OpTable_SA1Special
#define SNCPU_ASM_VARIANT_SA1 1
#include "sn65816.S"
