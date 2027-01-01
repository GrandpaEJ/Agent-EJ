#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t reg; uint8_t kind; } argreg;

static void class_desc(const char *name, char *out, size_t cap)
{
    if (!name) { out[0] = '\0'; return; }
    if (name[0] == '[') snprintf(out, cap, "%s", name);
    else snprintf(out, cap, "L%s;", name);
}

int jvm_emit_invoke_op(jctx *x, const jvm_insn *in, jstate *st)
{
    uint8_t op = in->op;
    if (op == 0xba) return jvm_emit_indy_op(x, in, st);
    uint16_t cp = (uint16_t)in->imm;
    const char *cls = jcf_cp_class_name(x->c, jcf_cp_member_class(x->c, cp));
    const char *nm = jcf_cp_member_name(x->c, cp);
    const char *ds = jcf_cp_member_desc(x->c, cp);
    if (!cls || !nm || !ds) { x->err = 1; return -1; }
    int is_static = (op == 0xb8);
    char cdesc[512];
    class_desc(cls, cdesc, sizeof(cdesc));

    /* Collect parameter kinds from the descriptor. */
    uint8_t pk[32];
    int np = 0;
    const char *p = strchr(ds, '(');
    if (!p) { x->err = 1; return -1; }
    p++;
    while (*p && *p != ')' && np < 32) {
        uint8_t k = (uint8_t)desc_kind(p);
        pk[np++] = k;
        if (k == JK_OBJ) {
            if (*p == '[') { while (*p == '[') p++; if (*p == 'L') { while (*p && *p != ';') p++; if (*p) p++; } else if (*p) p++; }
            else { while (*p && *p != ';') p++; if (*p) p++; }
        } else p++;
    }
    const char *ret = p && *p == ')' ? p + 1 : "V";

    argreg args[32];
    for (int i = np - 1; i >= 0; i--) {
        st_pop(st);
        args[i].reg = rstack(x, st_words(st));
        args[i].kind = pk[i];
    }
    uint32_t recv = 0;
    if (!is_static) {
        st_pop(st);
        recv = rstack(x, st_words(st));
    }
    const char *mn = "invoke-virtual";
    if (is_static) mn = "invoke-static";
    else if (op == 0xb9) mn = "invoke-interface";
    else if (op == 0xb7) {
        if (strcmp(nm, "<init>") == 0) mn = "invoke-direct";
        else if (x->c->super_name && strcmp(x->c->super_name, cls) == 0) mn = "invoke-super";
        else mn = "invoke-direct";
    }
    char regs[512];
    size_t rl = 0;
    regs[0] = '\0';
    if (!is_static) rl += (size_t)snprintf(regs + rl, sizeof(regs) - rl, "v%u", recv);
    for (int i = 0; i < np && rl < sizeof(regs) - 32; i++) {
        rl += (size_t)snprintf(regs + rl, sizeof(regs) - rl, "%sv%u", (rl ? ", " : ""), args[i].reg);
        if (jk_width(args[i].kind) == 2 && rl < sizeof(regs) - 32)
            rl += (size_t)snprintf(regs + rl, sizeof(regs) - rl, ", v%u", args[i].reg + 1);
    }
    uint32_t first = 0;
    int total = 0;
    int uses_range = 0;
    {
        /* The register list is contiguous on the operand stack: wide args take
         * two consecutive stack words. Use the /range form when the list is
         * longer than 5 registers (or leaves the 4-bit register field). */
        first = is_static ? (np ? args[0].reg : 0) : recv;
        uint32_t cur = first + (is_static ? 0 : 1);
        total = is_static ? 0 : 1;
        int contiguous = 1;
        for (int i = 0; i < np; i++) {
            int w = jk_width(args[i].kind);
            if (args[i].reg != cur) contiguous = 0;
            total += w;
            cur += (uint32_t)w;
        }
        uses_range = contiguous && (total > 5 || (total > 0 && first + (uint32_t)total - 1 > 15));
    }
    if (uses_range) {
        char rmn[64];
        snprintf(rmn, sizeof(rmn), "%s/range", mn);
        jsb_addf(&x->out, "    %s {v%u .. v%u}, %s->%s%s\n", rmn, first,
                 first + (uint32_t)total - 1, cdesc, nm, ds);
    } else {
        jsb_addf(&x->out, "    %s {%s}, %s->%s%s\n", mn, regs, cdesc, nm, ds);
    }

    if (ret[0] != 'V') {
        uint8_t rk = (uint8_t)desc_kind(ret);
        int pos = st_words(st);
        const char *mr = (rk == JK_OBJ) ? "move-result-object"
                       : (rk == JK_LONG || rk == JK_DOUBLE) ? "move-result-wide" : "move-result";
        jsb_addf(&x->out, "    %s v%u\n", mr, rstack(x, pos));
        st_push(st, rk);
    }
    return 0;
}

