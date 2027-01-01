#include "cf_internal.h"
#include "cf_jvm.h"
#include <stdio.h>
#include <string.h>

/* Loads the registers of one invoke argument list (wide args span two DEX
 * registers; only the first one carries the value). */
static int load_args(cf_x *x, const smali_insn_t *ins, const char *desc,
                     uint32_t *idx, int is_static, int want_receiver)
{
    if (want_receiver && !is_static) {
        uint32_t r;
        if (cf_invoke_reg_at(ins, *idx, x->regs, x->ins_count, &r) != 0) return -1;
        if (cf_load_kind(x, CF_T_OBJ, r) != 0) return -1;
        (*idx)++;
    }
    const char *p = desc;
    if (*p == '(') p++;
    while (*p && *p != ')') {
        int wide = 0;
        const char *next = NULL;
        int kind = cf_desc_kind(p, &wide, &next);
        uint32_t r;
        if (cf_invoke_reg_at(ins, *idx, x->regs, x->ins_count, &r) != 0) return -1;
        if (cf_load_kind(x, kind == CF_T_UNK ? CF_T_INT : kind, r) != 0) return -1;
        *idx += wide ? 2 : 1;
        if (!next || next == p) break;
        p = next;
    }
    return 0;
}

int cf_emit_call(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    if (op < 0x6e || op > 0x78) return 1;
    if (op == 0x73 || op == 0x79) return 1; /* unused encodings */
    char cls[256], nm[256], desc[768];
    if (cf_parse_method_ref(ins->ref_str, cls, sizeof(cls), nm, sizeof(nm), desc, sizeof(desc)) != 0)
        return -1;
    int is_static = (op == 0x71 || op == 0x77);
    int is_iface = (op == 0x72 || op == 0x78);
    int is_super = (op == 0x6f || op == 0x75);
    int is_direct = (op == 0x70 || op == 0x76);
    int is_ctor = strcmp(nm, "<init>") == 0;

    uint32_t idx = 0;
    int receiver = !is_static && !is_ctor;
    if (load_args(x, ins, desc, &idx, is_static, 1) != 0) return -1;

    uint16_t mr = cf_cp_methodref(x->cp, cls, nm, desc, is_iface);
    if (!mr) return -1;
    uint8_t jv;
    if (is_static) jv = JV_INVOKESTATIC;
    else if (is_iface) jv = JV_INVOKEINTERFACE;
    else if (is_super || is_direct || is_ctor) jv = JV_INVOKESPECIAL;
    else jv = JV_INVOKEVIRTUAL;
    if (cf_e1(x, jv) != 0 || cf_e2(x, mr) != 0) return -1;
    if (is_iface) {
        /* argument slot count includes the receiver; wide args count 2 */
        uint32_t slots = is_static ? 0 : 1;
        const char *p = strchr(desc, '(');
        if (p) p++;
        while (p && *p && *p != ')') {
            int wide = 0;
            const char *next = NULL;
            int k = cf_desc_kind(p, &wide, &next);
            (void)k;
            slots += wide ? 2 : 1;
            if (!next || next == p) break;
            p = next;
        }
        if (cf_e1(x, (uint8_t)(slots & 0xFF)) != 0) return -1;
        if (cf_e1(x, 0) != 0) return -1;
    }
    (void)receiver;

    int wide = 0;
    int rk = cf_sig_ret_kind(desc, &wide);
    if (rk == CF_T_UNK) return 0; /* void: nothing to store */
    if (rk != CF_T_INT && rk != CF_T_FLOAT && rk != CF_T_LONG &&
        rk != CF_T_DOUBLE && rk != CF_T_OBJ) rk = CF_T_INT;
    return cf_store_slot(x, rk, x->res_slot);
}
