/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SCRIPT_H
#define RUBRASPICE_SCRIPT_H

/* The script language of rubraspice-cli (plan script-runner, R6.1): one command per line, read
 * from a file or, one at a time, from standard input. Pure: no I/O, no session. */

#include "proven.h"

#include <stdint.h>

enum {
    RS_SCRIPT_TEXT_CAP = 1024u,   /* `type` text, a file name, a profile or host name (UTF-8, NUL-ended) */
    RS_SCRIPT_KEYS_MAX = 8u,      /* keys in one chord: ctrl+alt+shift+del */
    RS_SCRIPT_ERR_CAP  = 160u,
    RS_SCRIPT_TIMEOUT_DEFAULT_MS = 10000u,
    RS_SCRIPT_RECORD_STOP_MS = 60000u,   /* record-stop: what is still queued has to be encoded */
    RS_SCRIPT_MS_MAX = 3600u * 1000u,   /* no wait longer than an hour */
};

typedef enum {
    RS_CMD_NONE = 0,       /* an empty line or a comment */
    RS_CMD_CONNECT,        /* connect <profile> | connect <host> <port> [tls|plain] [ca=<pem>] | connect ws[s]://... [ca=<pem>] */
    RS_CMD_DISCONNECT,
    RS_CMD_WAIT_DISPLAY,   /* [timeout] */
    RS_CMD_SLEEP,          /* <duration> */
    RS_CMD_KEY,            /* <chord>: press in order, release in reverse */
    RS_CMD_KEY_DOWN,       /* <key> */
    RS_CMD_KEY_UP,         /* <key> */
    RS_CMD_TYPE,           /* "<text>": printable ASCII on a US layout */
    RS_CMD_MOUSE_MOVE,     /* mouse move X Y (also "move X Y") */
    RS_CMD_CLICK,          /* click [left|right|middle] X Y */
    RS_CMD_DOUBLE_CLICK,   /* double-click [button] X Y */
    RS_CMD_DRAG,           /* drag [button] X1 Y1 X2 Y2 */
    RS_CMD_WHEEL,          /* wheel N (negative: up) [X Y] */
    RS_CMD_SHOT,           /* shot <file.png> [X Y W H] */
    RS_CMD_WAIT_CHANGE,    /* wait-change [X Y W H] [timeout] */
    RS_CMD_WAIT_STILL,     /* wait-still [X Y W H] <duration> [timeout] */
    RS_CMD_WAIT_PIXEL,     /* wait-pixel X Y #rrggbb [tolerance] [timeout] */
    RS_CMD_RESOLUTION,     /* resolution W H */
    RS_CMD_CLIP_SET,       /* clip-set "<text>": any UTF-8 */
    RS_CMD_CLIP_GET,       /* clip-get [timeout] */
    RS_CMD_UPLOAD,         /* upload <file> [timeout] */
    RS_CMD_STATUS,
    RS_CMD_AUDIO_STAT,
    RS_CMD_AUDIO_WAV,      /* audio-wav <file.wav> <duration> */
    RS_CMD_RECORD_START,   /* record-start <file.mp4> [X Y W H] [fps=N] */
    RS_CMD_RECORD_STOP,    /* record-stop [timeout] */
    RS_CMD_PRINT,          /* print "<text>": a mark in the output */
    RS_CMD_COUNT_
} rs_cmd_kind_t;

typedef enum { RS_BTN_LEFT = 1, RS_BTN_MIDDLE = 2, RS_BTN_RIGHT = 3 } rs_script_button_t;
typedef enum { RS_TLS_DEFAULT = 0, RS_TLS_ON, RS_TLS_OFF } rs_script_tls_t;

typedef struct {
    rs_cmd_kind_t      kind;
    uint32_t           line;
    char               text[RS_SCRIPT_TEXT_CAP];   /* profile/host, file, type/print text */
    char               ca[RS_SCRIPT_TEXT_CAP];     /* connect: ca=<pem> */
    uint16_t           port;                       /* connect with a host */
    bool               ws;                         /* connect: `text` is a ws:// or wss:// URL */
    rs_script_tls_t    tls;
    uint32_t           keys[RS_SCRIPT_KEYS_MAX];   /* XT make scancodes (0xe0-prefixed as sc << 8 | 0xe0) */
    uint32_t           nkeys;
    rs_script_button_t button;
    int32_t            x, y, x2, y2;
    bool               has_rect;                   /* x, y, w, h */
    int32_t            w, h;
    int32_t            wheel;
    bool               has_pos;                    /* wheel: X Y given (move there first) */
    uint32_t           ms;                         /* sleep, wait-still */
    uint32_t           timeout_ms;
    uint32_t           fps;                        /* record-start */
    uint32_t           rgb;                        /* wait-pixel: 0xRRGGBB */
    uint32_t           tolerance;                  /* wait-pixel: per channel, 0..255 */
} rs_script_cmd_t;

/* Parses one line (without its line ending). PROVEN_OK and RS_CMD_NONE for a blank line or a
 * comment; PROVEN_ERR_INVALID_FORMAT with a message in `err` for anything else it does not take. */
[[nodiscard]] proven_err_t rs_script_parse_line(
    proven_u8str_view_t line, uint32_t lineno, rs_script_cmd_t *out, char *err, size_t err_cap);

/* The XT make scancode for a key name (case ignored): a-z, 0-9, f1-f24, enter, esc, tab, space,
 * backspace, del, ins, home, end, pgup, pgdn, up, down, left, right, ctrl, alt, shift (left ones),
 * rctrl, ralt/altgr, rshift, win, rwin, menu, capslock, numlock, scrolllock, printscreen,
 * punctuation by name (minus, equal, lbracket, ...) and kp0-kp9, kpenter, ...; hangul, hanja.
 * 0 when unknown. */
uint32_t rs_script_key_code(proven_u8str_view_t name);

/* For `type`: the scancode of an ASCII character on a US layout and whether it needs Shift;
 * false for a character that has none (non-ASCII, controls other than \n and \t). */
bool rs_script_ascii_key(uint8_t ch, uint32_t *scancode, bool *shift);

const char *rs_script_cmd_name(rs_cmd_kind_t kind);

/* The screen region a command names (x, y, w, h), or the whole screen when it names none. False
 * when the screen is empty or the region does not lie wholly inside it. */
bool rs_script_region(const rs_script_cmd_t *c, uint32_t screen_w, uint32_t screen_h,
                      uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h);

/* A 64-bit FNV-1a of the region's blue, green and red bytes (the fourth byte of a pixel is ignored)
 * of a 32-bit BGRX image `stride` bytes per row; the region must lie inside the image. */
uint64_t rs_script_region_hash(const uint8_t *pixels, size_t stride,
                               uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* True when the BGRX pixel is within `tolerance` of 0xRRGGBB on every channel. */
bool rs_script_pixel_match(const uint8_t bgrx[4], uint32_t rgb, uint32_t tolerance);

/* Appends `s` to `out` as a JSON string body (no quotes): ", \, controls escaped; bytes >= 0x80
 * copied (the text is UTF-8). */
[[nodiscard]] proven_err_t rs_script_json_escape(proven_allocator_t alloc, proven_u8str_t *out, proven_u8str_view_t s);

#endif /* RUBRASPICE_SCRIPT_H */
