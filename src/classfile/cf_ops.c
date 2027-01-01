#include "cf_internal.h"

/* Dispatch one parsed smali instruction to its JVM emitter. Families return
 * 1 when the opcode is outside them; unknown opcodes become no-ops so one
 * exotic instruction never stops the class from being written. */
int cf_emit_insn(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    int rc = 1;
    if (op <= 0x1c) rc = cf_emit_move_const(x, ins);
    if (rc == 1 && op >= 0x1d && op <= 0x27) rc = cf_emit_object(x, ins);
    if (rc == 1 && op >= 0xfe) rc = cf_emit_object(x, ins);
    if (rc == 1 && ((op >= 0x28 && op <= 0x2c) || (op >= 0x32 && op <= 0x3d)))
        rc = cf_emit_flow(x, ins);
    if (rc == 1 && op >= 0x2d && op <= 0x31) rc = cf_emit_math(x, ins);
    if (rc == 1 && op >= 0x44 && op <= 0x6d) rc = cf_emit_mem(x, ins);
    if (rc == 1 && op >= 0x6e && op <= 0x78) rc = cf_emit_call(x, ins);
    if (rc == 1 && op >= 0x7b && op <= 0xe2) rc = cf_emit_math(x, ins);
    if (op >= 0xfa && op <= 0xfd) return 0; /* polymorphic/callsite: skipped */
    if (rc == 1) return 0;                  /* unknown opcode: dropped */
    return rc;
}
