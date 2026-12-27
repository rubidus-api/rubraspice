/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_MCP_H
#define RUBRASPICE_CLI_MCP_H

/* The Model Context Protocol side of `rubraspice-cli --mcp` (R6.9): one JSON-RPC message in, at most
 * one out, tools turned into script commands. Pure: no session, no standard streams. It speaks the
 * stateless revision 2026-07-28 and, after an `initialize`, the older ones. */

#include "proven.h"
#include "rs_script.h"

enum {
    RS_MCP_CMDS_MAX = 64u,          /* commands in one `run` call */
    RS_MCP_WAIT_MAX_MS = 60000u,    /* the longest wait of one command: clients give up at some point */
};

typedef struct {
    void       *ctx;
    const char *files_dir;   /* nullptr: no command that reads or writes files on this computer */
    /* Connects when needed and runs the commands until one fails. Appends one JSON line for each to
     * `out`; a SHOT without a file name goes to `png` (created there). False: something failed. */
    bool      (*run)(void *ctx, const rs_script_cmd_t *cmds, size_t n, proven_u8str_t *out, proven_u8str_t *png);
} rs_mcp_host_t;

typedef struct {
    proven_allocator_t  alloc;
    rs_mcp_host_t       host;
    bool                legacy;      /* an `initialize` came: requests need no `_meta` */
    proven_u8str_view_t current;     /* the id of the request being worked on, as written */
    bool                cancelled;   /* the client no longer wants its answer */
} rs_mcp_t;

/* Works on one message (a line without its end). True: `out` holds the answer, one line with its end;
 * the caller destroys `out` either way. False: nothing is to be sent. */
bool rs_mcp_handle(rs_mcp_t *m, proven_u8str_view_t line, proven_u8str_t *out);

/* A line that came while a request is being worked on: notes when it cancels that request. The line
 * is still to be given to rs_mcp_handle in its turn. */
void rs_mcp_peek(rs_mcp_t *m, proven_u8str_view_t line);

/* The answer to a line over the size limit. */
bool rs_mcp_too_long(rs_mcp_t *m, proven_u8str_t *out);

/* `name` as a path inside `dir`. False: absolute, with "..", or a name Windows does not take. */
bool rs_mcp_path(const char *dir, const char *name, char *out, size_t cap);

#endif /* RUBRASPICE_CLI_MCP_H */
