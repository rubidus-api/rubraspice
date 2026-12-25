/* Internal L3-to-module bridge. Never include src/mod/ from src/core/. */
#ifndef SLIT_GUI_MOD_API_H
#define SLIT_GUI_MOD_API_H
#include <stdint.h>
#include "panel.h"

typedef struct slit_gui_win slit_gui_win;
typedef struct {
    int  (*getobject)(void *ctx, void *hwnd, uintptr_t wp, intptr_t lp, intptr_t *out);
    void (*notify)(void *ctx);
    void (*destroy)(void *ctx, void *hwnd);
} slit__uia_ops;

typedef struct {
    int  (*msg)(void *ctx, unsigned m, uintptr_t wp, intptr_t lp);
    void (*show)(void *ctx, int visible);
    void (*destroy)(void *ctx);
} slit__hook_ops;

slit__panel *slit__win_panel(slit_gui_win *w);
slit__panel *slit__win_idle_panel(slit_gui_win *w);           /* as above, but 0 inside describe */
void slit__win_after(slit_gui_win *w, const slit__event *e);  /* deliver e (if any), then repaint */
int   slit__win_check(const slit_gui_win *w);                 /* slit_gui_status (0 = OK) */
void *slit__win_hwnd(const slit_gui_win *w);                  /* HWND as void *, NULL if dead */
void *slit__win_uia_ctx(const slit_gui_win *w);               /* existing uia ctx or NULL */
void  slit__win_set_uia(slit_gui_win *w, const slit__uia_ops *ops, void *ctx);
void *slit__win_hook_ctx(const slit_gui_win *w);
void  slit__win_set_hook(slit_gui_win *w, const slit__hook_ops *ops, void *ctx);
void  slit__win_route_key(slit_gui_win *w, unsigned vk, unsigned mods);

/* The look now in force (high contrast: the system's colours); returns 1 if dark. */
int   slit__system_look(slit__look *out, int theme, int palette);
void  slit__dwm_dark(void *hwnd, int dark);                   /* the title bar; not for WS_CHILD */

#endif
