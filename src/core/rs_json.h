/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_JSON_H
#define RUBRASPICE_JSON_H

/* A strict, bounded JSON reader (RFC 8259) for `rubraspice-cli --mcp` (R6.9). It checks the whole
 * text first and keeps slices of it, so the text must outlive the document. Pure: no I/O. */

#include "proven.h"

#include <stdint.h>

enum {
    RS_JSON_MAX_NODES = 4096u,
    RS_JSON_MAX_DEPTH = 32u,
    RS_JSON_MAX_BYTES = 256u * 1024u,
};

typedef enum { RS_JSON_NULL = 0, RS_JSON_BOOL, RS_JSON_NUMBER, RS_JSON_STRING, RS_JSON_ARRAY, RS_JSON_OBJECT } rs_json_type_t;

typedef struct {
    rs_json_type_t type;
    uint32_t start, end;   /* in the text; a string without its quotes */
    uint32_t next;         /* the node after this one and everything in it */
} rs_json_node_t;

typedef struct {
    proven_allocator_t  alloc;
    proven_u8str_view_t text;
    rs_json_node_t     *nodes;   /* node 0 is the whole value; an object holds key, value, key, value ... */
    uint32_t            count;
} rs_json_doc_t;

enum { RS_JSON_NONE = UINT32_MAX };

/* PROVEN_ERR_INVALID_FORMAT: not JSON, not UTF-8 or a lone surrogate. PROVEN_ERR_OUT_OF_BOUNDS: over
 * a limit above. On success the caller calls rs_json_free. */
[[nodiscard]] proven_err_t rs_json_parse(proven_allocator_t alloc, proven_u8str_view_t text, rs_json_doc_t *out);
void rs_json_free(rs_json_doc_t *d);

/* The value of `key` in object `obj`. RS_JSON_NONE when `obj` is not an object, has no such key, or
 * has it twice (which of the two counts would be a guess). */
uint32_t rs_json_get(const rs_json_doc_t *d, uint32_t obj, const char *key);

/* The first child of an array or object, and the one after `node`; RS_JSON_NONE at the end. */
uint32_t rs_json_first(const rs_json_doc_t *d, uint32_t parent);
uint32_t rs_json_after(const rs_json_doc_t *d, uint32_t parent, uint32_t node);

bool rs_json_is(const rs_json_doc_t *d, uint32_t node, rs_json_type_t type);
/* A string node that reads `s`. */
bool rs_json_str_is(const rs_json_doc_t *d, uint32_t node, const char *s);
/* A string, escapes decoded, NUL-ended. False: no string, too long for `cap`, or it holds a NUL. */
bool rs_json_text(const rs_json_doc_t *d, uint32_t node, char *dst, size_t cap);
/* A whole number in lo..hi; 5.0 counts, 5.5 and 5e0 do not. */
bool rs_json_int(const rs_json_doc_t *d, uint32_t node, int64_t lo, int64_t hi, int64_t *out);
bool rs_json_true(const rs_json_doc_t *d, uint32_t node);
/* As written; a string with its quotes. */
proven_u8str_view_t rs_json_raw_view(const rs_json_doc_t *d, uint32_t node);

#endif /* RUBRASPICE_JSON_H */
