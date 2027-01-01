#include "jcf_read.h"
#include <stdlib.h>
#include <string.h>

char *jcf_utf8_dup(const jcf_class *c, uint16_t idx)
{
    const char *u = jcf_cp_utf8(c, idx);
    return u ? strdup(u) : strdup("");
}

const char *jcf_cp_utf8(const jcf_class *c, uint16_t idx)
{
    if (!c || idx == 0 || idx >= c->cp_count) return NULL;
    const jcf_cp *e = &c->cp[idx];
    return e->tag == 1 ? e->utf : NULL;
}

const char *jcf_cp_class_name(const jcf_class *c, uint16_t idx)
{
    if (!c || idx == 0 || idx >= c->cp_count || c->cp[idx].tag != 7) return NULL;
    return jcf_cp_utf8(c, c->cp[idx].a);
}

int jcf_cp_tag(const jcf_class *c, uint16_t idx)
{
    if (!c || idx == 0 || idx >= c->cp_count) return 0;
    return c->cp[idx].tag;
}

uint16_t jcf_cp_member_class(const jcf_class *c, uint16_t member_idx)
{
    if (!c || member_idx == 0 || member_idx >= c->cp_count) return 0;
    return c->cp[member_idx].a;
}

const char *jcf_cp_member_name(const jcf_class *c, uint16_t member_idx)
{
    if (!c || member_idx == 0 || member_idx >= c->cp_count) return NULL;
    uint16_t nt = c->cp[member_idx].b;
    if (nt == 0 || nt >= c->cp_count || c->cp[nt].tag != 12) return NULL;
    return jcf_cp_utf8(c, c->cp[nt].a);
}

const char *jcf_cp_member_desc(const jcf_class *c, uint16_t member_idx)
{
    if (!c || member_idx == 0 || member_idx >= c->cp_count) return NULL;
    uint16_t nt = c->cp[member_idx].b;
    if (nt == 0 || nt >= c->cp_count || c->cp[nt].tag != 12) return NULL;
    return jcf_cp_utf8(c, c->cp[nt].b);
}

