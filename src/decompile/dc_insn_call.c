#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dc_pending_flush(dcm *x)
{
    if (x->pend_kind == 0) return;
    if (x->pend_call) dcsb_add(&x->body, "    %s;\n", x->pend_expr);
    x->pend_kind = 0;
    x->pend_expr[0] = '\0';
    x->pend_desc[0] = '\0';
    x->pend_call = 0;
}

void dc_pendnew_clear(dcm *x) { x->npendnew = 0; }

int dc_pendnew_push(dcm *x, uint32_t reg, const char *internal)
{
    if (x->npendnew >= 8) return -1;
    dcpendnew *p = &x->pendnew[x->npendnew++];
    p->reg = (int)reg;
    p->nalias = 0;
    p->alias[p->nalias++] = (int)reg;
    snprintf(p->cls, sizeof(p->cls), "%s", internal);
    return 0;
}

static dcpendnew *pendnew_find(dcm *x, uint32_t reg)
{
    for (int i = 0; i < x->npendnew; i++) {
        dcpendnew *p = &x->pendnew[i];
        for (int k = 0; k < p->nalias; k++)
            if ((uint32_t)p->alias[k] == reg) return p;
    }
    return NULL;
}

int dc_pendnew_alias(dcm *x, uint32_t from, uint32_t to)
{
    dcpendnew *p = pendnew_find(x, from);
    if (!p) return 1;
    if (p->nalias < 8 && from != to) p->alias[p->nalias++] = (int)to;
    return 0;
}

int dc_pendnew_take(dcm *x, uint32_t reg, char *cls, size_t cap, int *aliases, int *nalias)
{
    for (int i = 0; i < x->npendnew; i++) {
        dcpendnew *p = &x->pendnew[i];
        int found = 0;
        for (int k = 0; k < p->nalias; k++)
            if ((uint32_t)p->alias[k] == reg) found = 1;
        if (!found) continue;
        snprintf(cls, cap, "%s", p->cls);
        *nalias = p->nalias;
        for (int k = 0; k < p->nalias; k++) aliases[k] = p->alias[k];
        for (int j = i; j + 1 < x->npendnew; j++) x->pendnew[j] = x->pendnew[j + 1];
        x->npendnew--;
        return 0;
    }
    return -1;
}

int dc_emit_move_result(dcm *x, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    if (x->pend_kind == 0) {
        dc_fail(x, "move-result without a call result");
        return -1;
    }
    uint8_t op = ins->op;
    if (op == 0x0c && x->pend_desc[0] != 'L' && x->pend_desc[0] != '[') {
        dc_fail(x, "move-result-object on non-object result");
        return -1;
    }
    dc_store(x, a, x->pend_desc, x->pend_expr);
    x->pend_kind = 0;
    x->pend_expr[0] = '\0';
    x->pend_desc[0] = '\0';
    x->pend_call = 0;
    return 0;
}

static void build_args(dcm *x, const smali_insn_t *ins, const char *desc,
                       uint32_t start, dcsb *args)
{
    const char *p = strchr(desc, '(');
    p = p ? p + 1 : desc;
    uint32_t pos = start;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        cf_desc_kind(p, &wide, &nx);
        char pdesc[512];
        size_t n = (nx && nx > p) ? (size_t)(nx - p) : strlen(p);
        if (n >= sizeof(pdesc)) n = sizeof(pdesc) - 1;
        memcpy(pdesc, p, n);
        pdesc[n] = '\0';
        uint32_t r = 0;
        if (cf_invoke_reg_at(ins, pos, x->regs, x->ins_count, &r) != 0) break;
        char val[900];
        dc_val(x, r, pdesc, val, sizeof(val));
        dcsb_add(args, "%s%s", args->len ? ", " : "", val);
        pos += (uint32_t)(wide ? 2 : 1);
        if (!nx || nx == p) break;
        p = nx;
    }
}

static int emit_ctor(dcm *x, const smali_insn_t *ins, uint32_t recv,
                     const char *owner, const char *cls, const char *args)
{
    if (recv == x->this_reg) {
        char cur[400];
        const char *de = x->cls->descriptor ? x->cls->descriptor : "";
        size_t n = strlen(de);
        if (n >= 3 && de[0] == 'L' && de[n - 1] == ';') {
            size_t m = n - 2;
            if (m >= sizeof(cur)) m = sizeof(cur) - 1;
            memcpy(cur, de + 1, m);
            cur[m] = '\0';
        } else {
            cur[0] = '\0';
        }
        if (x->hoist_next) {
            x->hoist_next = 0;
            dcsb_add(&x->ctorb, "    %s(%s);\n", strcmp(cur, cls) == 0 ? "this" : "super", args);
            return 0;
        }
        dcsb_add(&x->body, "    %s(%s);\n", strcmp(cur, cls) == 0 ? "this" : "super", args);
        return 0;
    }
    char oname[400], e[1400];
    int aliases[8], nalias = 0;
    if (dc_pendnew_take(x, recv, oname, sizeof(oname), aliases, &nalias) != 0) {
        dc_fail(x, "constructor call without matching new-instance");
        return -1;
    }
    dc_jname(oname, oname, sizeof(oname));
    snprintf(e, sizeof(e), "new %s(%s)", oname, args);
    (void)owner; (void)ins;
    char v0[32];
    dc_vref(x, (uint32_t)aliases[0], CF_T_OBJ, v0, sizeof(v0));
    dcsb_add(&x->body, "    %s = %s;\n", v0, e);
    for (int k = 1; k < nalias; k++) {
        char vk[32];
        dc_vref(x, (uint32_t)aliases[k], CF_T_OBJ, vk, sizeof(vk));
        dcsb_add(&x->body, "    %s = %s;\n", vk, v0);
    }
    return 0;
}

int dc_emit_call(dcm *x, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    uint8_t op = ins->op;
    char cls[256], nm[256], desc[512];
    if (cf_parse_method_ref(ins->ref_str, cls, sizeof(cls), nm, sizeof(nm),
                            desc, sizeof(desc)) != 0) {
        dc_fail(x, "bad method ref");
        return -1;
    }
    int is_static = (op == 0x71 || op == 0x77);
    int is_super = (op == 0x6f || op == 0x75);
    int is_direct = (op == 0x70 || op == 0x76);
    int is_ctor = strcmp(nm, "<init>") == 0;
    uint32_t recv = 0, start = 0;
    if (!is_static) {
        if (cf_invoke_reg_at(ins, 0, x->regs, x->ins_count, &recv) != 0) {
            dc_fail(x, "invoke receiver missing");
            return -1;
        }
        start = 1;
    }
    dcsb args = {0};
    build_args(x, ins, desc, start, &args);
    const char *argv = args.buf ? args.buf : "";
    char owner[512], mname[256];
    dc_jname(cls, owner, sizeof(owner));
    dc_ident(nm, mname, sizeof(mname));
    const char *rp = strchr(desc, ')');
    const char *ret = rp ? rp + 1 : "V";

    if (is_direct && is_ctor) {
        int rc = emit_ctor(x, ins, recv, owner, cls, argv);
        dcsb_free(&args);
        return rc;
    }
    char expr[4096];
    if (is_static) {
        snprintf(expr, sizeof(expr), "%s.%s(%s)", owner, mname, argv);
    } else if (is_super) {
        snprintf(expr, sizeof(expr), "super.%s(%s)", mname, argv);
    } else {
        char vr[32];
        dc_vref(x, recv, CF_T_OBJ, vr, sizeof(vr));
        snprintf(expr, sizeof(expr), "((%s) %s).%s(%s)", owner, vr, mname, argv);
    }
    dcsb_free(&args);
    if (ret[0] == 'V') {
        dcsb_add(&x->body, "    %s;\n", expr);
        x->pend_kind = 0;
        return 0;
    }
    snprintf(x->pend_expr, sizeof(x->pend_expr), "%s", expr);
    snprintf(x->pend_desc, sizeof(x->pend_desc), "%s", ret);
    x->pend_kind = cf_desc_kind(ret, NULL, NULL);
    if (x->pend_kind == CF_T_UNK) x->pend_kind = CF_T_OBJ;
    x->pend_call = 1;
    return 0;
}
