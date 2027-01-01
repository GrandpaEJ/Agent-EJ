#include "dc_internal.h"
#include <stdio.h>
#include <string.h>

void dc_split_class(const char *internal, char *simple, size_t scap,
                    char *pkg, size_t pcap)
{
    const char *slash = strrchr(internal, '/');
    if (slash) {
        char rawsimple[256];
        snprintf(rawsimple, sizeof(rawsimple), "%s", slash + 1);
        dc_ident(rawsimple, simple, scap);
        size_t pl = (size_t)(slash - internal);
        if (pl >= pcap) pl = pcap - 1;
        memcpy(pkg, internal, pl);
        pkg[pl] = '\0';
        for (size_t i = 0; i < pl; i++) if (pkg[i] == '/') pkg[i] = '.';
    } else {
        dc_ident(internal, simple, scap);
        pkg[0] = '\0';
    }
}

static const char *desc_to_jname(const char *desc, char *buf, size_t cap)
{
    size_t n = desc ? strlen(desc) : 0;
    char tmp[512];
    if (n >= 3 && desc[0] == 'L') {
        size_t m = n - 2;
        if (m >= sizeof(tmp)) m = sizeof(tmp) - 1;
        memcpy(tmp, desc + 1, m);
        tmp[m] = '\0';
        return dc_jname(tmp, buf, cap);
    }
    return dc_jtype(desc, buf, cap);
}

void dc_emit_head(dcsb *src, smali_class_def_t *c, const char *simple,
                  const char *pkg, int is_iface, int is_enum)
{
    if (pkg[0]) dcsb_add(src, "package %s;\n\n", pkg);
    dcsb_add(src, "// Decompiled by Agent EJ\npublic ");
    if (is_enum) {
        dcsb_add(src, "enum %s", simple);
    } else if (is_iface) {
        dcsb_add(src, "interface %s", simple);
    } else {
        if (c->access_flags & 0x0010) dcsb_add(src, "final ");
        if (c->access_flags & 0x0400) dcsb_add(src, "abstract ");
        dcsb_add(src, "class %s", simple);
        if (c->super_class && strcmp(c->super_class, "Ljava/lang/Object;") != 0) {
            char sup[512];
            desc_to_jname(c->super_class, sup, sizeof(sup));
            dcsb_add(src, " extends %s", sup);
        }
    }
    if (c->interface_count) {
        dcsb_add(src, is_iface ? " extends " : " implements ");
        for (uint32_t i = 0; i < c->interface_count; i++) {
            char it[512];
            desc_to_jname(c->interfaces[i], it, sizeof(it));
            dcsb_add(src, "%s%s", i ? ", " : "", it);
        }
    }
    dcsb_add(src, " {\n");
}

/* Output path for a class descriptor: package dirs (sanitized) + Simple.java */
int dc_class_relpath(const char *descriptor, char *out, size_t cap)
{
    size_t n = descriptor ? strlen(descriptor) : 0;
    if (n < 3 || descriptor[0] != 'L' || descriptor[n - 1] != ';') return -1;
    char internal[1024];
    size_t m = n - 2;
    if (m >= sizeof(internal)) return -1;
    memcpy(internal, descriptor + 1, m);
    internal[m] = '\0';
    size_t j = 0;
    char seg[256];
    size_t sl = 0;
    for (size_t i = 0; ; i++) {
        char ch = internal[i];
        if (ch == '/' || ch == '\0') {
            seg[sl] = '\0';
            char id[256];
            dc_ident(seg, id, sizeof(id));
            size_t l = strlen(id);
            if (j + l + 8 >= cap) return -1;
            memcpy(out + j, id, l);
            j += l;
            if (ch == '/') out[j++] = '/';
            sl = 0;
            if (ch == '\0') break;
            continue;
        }
        if (sl + 1 < sizeof(seg)) seg[sl++] = ch;
    }
    strcpy(out + j, ".java");
    return 0;
}
