#ifndef CF_CP_H
#define CF_CP_H

#include <stdint.h>
#include "cf_buf.h"

#define CF_TAG_UTF8   1
#define CF_TAG_INT    3
#define CF_TAG_FLOAT  4
#define CF_TAG_LONG   5
#define CF_TAG_DOUBLE 6
#define CF_TAG_CLASS  7
#define CF_TAG_STRING 8
#define CF_TAG_FIELDREF 9
#define CF_TAG_METHODREF 10
#define CF_TAG_IFMETHODREF 11
#define CF_TAG_NAMEANDTYPE 12

typedef struct {
    uint8_t tag;
    uint32_t a, b;    /* u2 indices or fixed-width numeric payload */
    uint64_t wide;    /* long/double bits */
    char *utf;        /* MUTF-8 bytes for tag 1 */
    uint32_t utf_len;
} cf_cp_entry;

typedef struct {
    cf_cp_entry *e;   /* index 0 unused; cp slots are 1..count-1 */
    uint16_t count;   /* next free index (also the classfile cp_count) */
    uint16_t cap;
} cf_cp;

void cf_cp_init(cf_cp *cp);
void cf_cp_free(cf_cp *cp);
int cf_cp_write(const cf_cp *cp, cf_buf *out);

uint16_t cf_cp_utf8(cf_cp *cp, const char *s);
uint16_t cf_cp_class(cf_cp *cp, const char *internal_name);
uint16_t cf_cp_string(cf_cp *cp, const char *s);
uint16_t cf_cp_int(cf_cp *cp, int32_t v);
uint16_t cf_cp_float_bits(cf_cp *cp, uint32_t bits);
uint16_t cf_cp_long(cf_cp *cp, int64_t v);
uint16_t cf_cp_double_bits(cf_cp *cp, uint64_t bits);
uint16_t cf_cp_nat(cf_cp *cp, const char *name, const char *desc);
uint16_t cf_cp_fieldref(cf_cp *cp, const char *cls, const char *name,
                        const char *desc, int is_iface);
uint16_t cf_cp_methodref(cf_cp *cp, const char *cls, const char *name,
                         const char *desc, int is_iface);

#endif
