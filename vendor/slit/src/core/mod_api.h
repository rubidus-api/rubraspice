/* Internal L3-to-module bridge. Never include src/mod/ from src/core/. */
#ifndef SLIT_GUI_MOD_API_H
#define SLIT_GUI_MOD_API_H
#include "panel.h"

typedef struct slit_gui_win slit_gui_win;
slit__panel *slit__win_panel(slit_gui_win *w);
slit__panel *slit__win_idle_panel(slit_gui_win *w);           /* as above, but 0 inside describe */
void slit__win_after(slit_gui_win *w, const slit__event *e);  /* deliver e (if any), then repaint */

#endif
