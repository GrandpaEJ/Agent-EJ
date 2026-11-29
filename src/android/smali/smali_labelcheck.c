#include "smali_labelcheck.h"
#include "smali_error.h"
#include <stdio.h>
#include <string.h>

static const smali_label_t *find_label(const smali_method_def_t *m, const char *name) {
    if (!name) return NULL;
    for (uint32_t j = 0; j < m->labels_count; j++) {
        if (m->labels[j].name && strcmp(m->labels[j].name, name) == 0)
            return &m->labels[j];
    }
    return NULL;
}

static void method_name(const smali_method_def_t *m, char *buf, size_t cap) {
    snprintf(buf, cap, "%s%s", m->name ? m->name : "?",
             m->signature ? m->signature : "");
}

static void unresolved(const smali_method_def_t *m, uint32_t line,
                       const char *label, const char *where) {
    char msg[768];
    char name[512];
    method_name(m, name, sizeof(name));
    snprintf(msg, sizeof(msg), "unresolved label '%s' %s in %s",
             label ? label : "<missing>", where, name);
    if (line)
        smali_fail_at(line, "%s", msg);
    else
        smali_fail("%s", msg);
}

int smali_validate_method_labels(smali_method_def_t *m) {
    int bad = 0;
    char name[512];
    method_name(m, name, sizeof(name));

    for (uint32_t i = 0; i < m->insns_count; i++) {
        smali_insn_t *ins = &m->insns[i];
        uint32_t line = ins->src_line > 0 ? (uint32_t)ins->src_line : 0;
        switch (ins->fmt) {
        case 4: case 5: case 6: case 9: case 10: case 18:
            if (!ins->label_target) {
                smali_fail_at(line, "missing label operand for instruction in %s", name);
                bad = 1;
            } else if (!find_label(m, ins->label_target)) {
                unresolved(m, line, ins->label_target, "referenced by an instruction");
                bad = 1;
            } else if (ins->fmt == 18) {
                const smali_label_t *target = find_label(m, ins->label_target);
                int want = ins->op == 0x2b ? 101 : ins->op == 0x2c ? 102
                         : ins->op == 0x26 ? 103 : 0;
                if (want && (target->offset >= m->insns_count ||
                             m->insns[target->offset].fmt != want)) {
                    smali_fail_at(line, "label '%s' does not point at the matching "
                                  "payload for %s in %s", ins->label_target,
                                  ins->op == 0x26 ? "fill-array-data" : "a switch", name);
                    bad = 1;
                }
            }
            break;
        default:
            break;
        }
        for (uint32_t t = 0; t < ins->payload_targets_count; t++) {
            if (!ins->payload_targets[t] || !find_label(m, ins->payload_targets[t])) {
                unresolved(m, line, ins->payload_targets[t], "referenced by a switch");
                bad = 1;
            }
        }
        if (ins->fmt == 101 || ins->fmt == 102 || ins->fmt == 103) {
            const char *payload_label = NULL;
            for (uint32_t j = 0; j < m->labels_count; j++) {
                if (m->labels[j].offset == i) { payload_label = m->labels[j].name; break; }
            }
            if (!payload_label) {
                smali_fail_at(line, "switch/array payload in %s has no label at its data", name);
                bad = 1;
            } else {
                int referenced = 0;
                int want = ins->fmt == 101 ? 0x2b : ins->fmt == 102 ? 0x2c : 0x26;
                for (uint32_t k = 0; k < m->insns_count; k++) {
                    if (m->insns[k].op == want && m->insns[k].label_target &&
                        strcmp(m->insns[k].label_target, payload_label) == 0) {
                        referenced = 1;
                        break;
                    }
                }
                if (!referenced) {
                    smali_fail_at(line, "payload label '%s' is not referenced by its "
                                  "switch/array-data instruction in %s", payload_label, name);
                    bad = 1;
                }
            }
        }
    }

    for (uint32_t c = 0; c < m->catches_count; c++) {
        smali_catch_t *ctch = &m->catches[c];
        const smali_label_t *start = find_label(m, ctch->start_label);
        const smali_label_t *end = find_label(m, ctch->end_label);
        const smali_label_t *handler = find_label(m, ctch->handler_label);
        uint32_t line = 0;
        const smali_label_t *line_lbl = handler ? handler : (start ? start : end);
        if (line_lbl && line_lbl->offset < m->insns_count)
            line = m->insns[line_lbl->offset].src_line > 0
                 ? (uint32_t)m->insns[line_lbl->offset].src_line : 0;
        if (!start) {
            unresolved(m, line, ctch->start_label, "in a .catch range");
            bad = 1;
        }
        if (!end) {
            unresolved(m, line, ctch->end_label, "in a .catch range");
            bad = 1;
        }
        if (!handler) {
            unresolved(m, line, ctch->handler_label, "as a .catch handler");
            bad = 1;
        }
        if (start && end && start->offset >= end->offset) {
            char msg[768];
            snprintf(msg, sizeof(msg), "empty or reversed .catch range (%s .. %s) in %s",
                     ctch->start_label, ctch->end_label, name);
            if (line)
                smali_fail_at(line, "%s", msg);
            else
                smali_fail("%s", msg);
            bad = 1;
        }
    }
    return bad ? -1 : 0;
}
