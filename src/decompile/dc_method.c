#include "dc_internal.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void dc_fail(dcm *x, const char *fmt, ...)
{
    if (x->err) return;
    x->err = 1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(x->errmsg, sizeof(x->errmsg), fmt, ap);
    va_end(ap);
}

static void mods_string(uint32_t acc, char *buf, size_t cap)
{
    static const struct { uint32_t bit; const char *name; } M[] = {
        { 0x0001, "public" }, { 0x0002, "private" }, { 0x0004, "protected" },
        { 0x0008, "static" }, { 0x0010, "final" }, { 0x0020, "synchronized" },
        { 0x0100, "native" }, { 0x0400, "abstract" }, { 0x0800, "strictfp" }
    };
    buf[0] = '\0';
    size_t l = 0;
    for (size_t i = 0; i < sizeof(M) / sizeof(M[0]); i++) {
        if (!(acc & M[i].bit)) continue;
        int n = snprintf(buf + l, cap - l, "%s ", M[i].name);
        if (n > 0 && (size_t)n < cap - l) l += (size_t)n;
    }
}

void dc_emit_param_init(dcm *x)
{
    if (x->regs < x->ins_count) return;
    uint32_t base = x->regs - x->ins_count;
    uint32_t slot = 0;
    char v[32];
    if (!x->is_static) {
        dc_vref(x, x->this_reg, CF_T_OBJ, v, sizeof(v));
        dcsb_add(&x->pre, "    %s = this;\n", v);
        slot = 1;
    }
    const char *p = x->sig ? strchr(x->sig, '(') : NULL;
    if (!p) return;
    p++;
    int pi = 0;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        int k = cf_desc_kind(p, &wide, &nx);
        char pd[512];
        size_t n = (nx && nx > p) ? (size_t)(nx - p) : strlen(p);
        if (n >= sizeof(pd)) n = sizeof(pd) - 1;
        memcpy(pd, p, n);
        pd[n] = '\0';
        uint32_t reg = base + slot;
        if (reg < x->regs) {
            if (pd[0] == 'Z') {
                dc_vref(x, reg, CF_T_INT, v, sizeof(v));
                dcsb_add(&x->pre, "    %s = (p%d ? 1 : 0);\n", v, pi);
            } else if (k == CF_T_LONG || k == CF_T_FLOAT || k == CF_T_DOUBLE ||
                       k == CF_T_INT) {
                dc_vref(x, reg, k, v, sizeof(v));
                dcsb_add(&x->pre, "    %s = p%d;\n", v, pi);
            } else {
                dc_vref(x, reg, CF_T_OBJ, v, sizeof(v));
                dcsb_add(&x->pre, "    %s = p%d;\n", v, pi);
            }
        }
        slot += (uint32_t)(wide ? 2 : 1);
        pi++;
        if (!nx || nx == p) break;
        p = nx;
    }
}

/* A branched constructor can still use the state machine when the super()/
 * this() call is instruction 0 of block 0 and nothing jumps back to it. */
static int ctor_hoist_ok(dcm *x)
{
    if (!x->is_ctor || x->nb <= 1) return 0;
    if (x->bstart[0] >= x->bend[0]) return 0;
    const smali_insn_t *i0 = &x->m->insns[x->orig[x->bstart[0]]];
    if (i0->op != 0x70 && i0->op != 0x76) return 0;
    if (!i0->ref_str || !strstr(i0->ref_str, "-><init>")) return 0;
    uint32_t recv = 0;
    if (cf_invoke_reg_at(i0, 0, x->regs, x->ins_count, &recv) != 0) return 0;
    if (recv != x->this_reg) return 0;
    for (uint32_t r = 0; r < x->n_real; r++) {
        const smali_insn_t *in = &x->m->insns[x->orig[r]];
        if (!dc_is_branch(in->op)) continue;
        int32_t t = dc_label_real(x, in->label_target);
        if (t >= 0 && x->rblock[t] == 0) return 0;
    }
    return 1;
}

int dc_method_emit(dcm *x, dcsb *out, const char *class_simple, int *unsupported)
{
    smali_method_def_t *m = x->m;
    int no_body = (m->access_flags & 0x0400) || (m->access_flags & 0x0100);
    char mods[128];
    mods_string(m->access_flags, mods, sizeof(mods));
    const char *rp = x->sig ? strchr(x->sig, ')') : NULL;
    const char *ret = rp ? rp + 1 : "V";
    char retj[512];
    dc_jtype(ret, retj, sizeof(retj));
    char name[256];
    const char *mname = m->name ? m->name : "m";
    if (mname[0] == '<') {
        if (strcmp(mname, "<init>") == 0) {
            snprintf(name, sizeof(name), "%s", class_simple);
        } else {
            snprintf(name, sizeof(name), "__ejClinit");
        }
    } else {
        dc_ident(mname, name, sizeof(name));
    }
    /* header */
    int is_ctor_m = m->name && strcmp(m->name, "<init>") == 0;
    dcsb hdr = {0};
    dcsb_add(&hdr, "    %s", mods);
    if (!is_ctor_m) dcsb_add(&hdr, "%s ", retj);
    dcsb_add(&hdr, "%s(", name);
    const char *p = x->sig ? strchr(x->sig, '(') : NULL;
    int pi = 0;
    if (p) {
        p++;
        while (*p && *p != ')') {
            int wide = 0;
            const char *nx = NULL;
            cf_desc_kind(p, &wide, &nx);
            char pd[512], jt[512];
            size_t n = (nx && nx > p) ? (size_t)(nx - p) : strlen(p);
            if (n >= sizeof(pd)) n = sizeof(pd) - 1;
            memcpy(pd, p, n);
            pd[n] = '\0';
            dc_jtype(pd, jt, sizeof(jt));
            dcsb_add(&hdr, "%s%s p%d", pi ? ", " : "", jt, pi);
            pi++;
            if (!nx || nx == p) break;
            p = nx;
        }
    }
    dcsb_add(&hdr, ")");
    if (no_body) {
        dcsb_add(out, "%s;\n", hdr.buf ? hdr.buf : "");
        dcsb_free(&hdr);
        return 0;
    }
    int is_clinit = m->name && strcmp(m->name, "<clinit>") == 0;
    if (is_clinit) {
        dcsb_free(&hdr);
        dcsb_add(&hdr, "    private static void __ejClinit()");
    }
    if (dc_analyze(x) != 0) dc_fail(x, "analysis failed");
    if (!x->err && x->is_ctor && x->nb > 1) {
        x->ctor_hoist = ctor_hoist_ok(x);
        if (!x->ctor_hoist) dc_fail(x, "constructor call not first");
    }
    dc_emit_param_init(x);
    if (!x->err) dc_emit_blocks(x);
    if (x->err) {
        *unsupported = 1;
        dcsb_add(out, "%s{\n        throw new RuntimeException(", hdr.buf ? hdr.buf : "");
        dcsb q = {0};
        dc_escape(&q, x->errmsg[0] ? x->errmsg : "decompile failed");
        dcsb_add(out, "%s);\n    }\n", q.buf ? q.buf : "\"decompile failed\"");
        dcsb_free(&q);
        dcsb_free(&hdr);
        return 0;
    }
    dcsb_add(out, "%s{\n", hdr.buf ? hdr.buf : "");
    dcsb_free(&hdr);
    int has_catch = x->m->catches_count > 0;
    int need_sm = x->nb > 1;
    for (uint32_t r = 0; r < x->n_real && !need_sm; r++)
        if (dc_is_branch(x->m->insns[x->orig[r]].op)) need_sm = 1;
    if (x->ctor_hoist && x->ctorb.len) dcsb_add(out, "%s", x->ctorb.buf);
    size_t first = 0;
    if (x->is_ctor && x->body.buf && !need_sm && !x->ctor_hoist) {
        /* explicit super()/this() must precede local declarations */
        char *nl = memchr(x->body.buf, '\n', x->body.len);
        first = nl ? (size_t)(nl - x->body.buf) + 1 : x->body.len;
        dcsb_add(out, "%.*s", (int)first, x->body.buf);
    }
    for (uint32_t r = 0; r < x->regs; r++) {
        uint8_t u = x->used[r];
        if (u & DC_U_I) dcsb_add(out, "    int r%ui = 0;\n", r);
        if (u & DC_U_J) dcsb_add(out, "    long r%uj = 0L;\n", r);
        if (u & DC_U_F) dcsb_add(out, "    float r%uf = 0.0f;\n", r);
        if (u & DC_U_D) dcsb_add(out, "    double r%ud = 0.0d;\n", r);
        if (u & DC_U_O) dcsb_add(out, "    Object r%uo = null;\n", r);
    }
    if (has_catch) dcsb_add(out, "    Throwable __exc = null;\n");
    dcsb_add(out, "%s", x->pre.buf ? x->pre.buf : "");
    if (need_sm) {
        dcsb_add(out, "    int __state = 0;\n    while (true) {\n        switch (__state) {\n");
        if (x->body.buf) dcsb_add(out, "%s", x->body.buf);
        dcsb_add(out, "        default:\n            throw new RuntimeException(\"bad state\");\n        }\n    }\n");
    } else if (x->body.buf) {
        dcsb_add(out, "%s", x->body.buf + first);
    }
    dcsb_add(out, "    }\n");
    return 0;
}
