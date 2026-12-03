/* view: the window and its drawing: the window, the renderer, the monospace font from
   fontconfig (regular and bold), a glyph atlas, and fills. The viewer draws in the
   area below a row of tabs, when there is one: x from 0, y from area_y, to out_w x out_h. */
#ifndef CTG_VIEW_H
#define CTG_VIEW_H
#include <SDL3/SDL.h>
#include <stddef.h>

extern SDL_Window *win;
extern SDL_Renderer *ren;
extern int cw, lh, th, asc, fpx;   /* cell width, line height, the smaller row height, ascent, font pixel size */
extern int out_w, out_h, area_y;   /* window pixels; the top of the area drawn in */
extern int dirty;                  /* something changed: draw a frame */

/* the colours by role, 0xRRGGBB */
enum { G_BG = 0x181818, G_RECESSED = 0x131313, G_SURFACE = 0x212121, G_ELEVATED = 0x282828, G_HOVER = 0x303030,
       G_SEP = 0x414141, G_BOUNDARY = 0x8f8f8f, G_TEXT = 0xdfdfdf, G_SECONDARY = 0xafafaf, G_LINK = 0x99ceff,
       G_FOCUS = 0x339cff, G_SUCCESS = 0x40c977, G_WARNING = 0xff8549, G_ERROR = 0xff6764 };

int view_init(const char *title, const char *app_id, const char *version);
int view_set_font(void);
float view_density(void);
void fill(Uint32 rgb, float x, float y, float w, float h);
void fill_round(Uint32 rgb, int x, int y, int w, int h, int r);
void draw_cp(Uint32 cp, Uint32 rgb, int x, int y, int bold);
void draw_str(const char *s, Uint32 rgb, int x, int y);
void draw_fit(const char *s, Uint32 rgb, int x, int y, int cells);
int text_w(const char *s);
size_t utf8(const unsigned char *b, size_t i, size_t e, Uint32 *cp);
size_t utf8_cells(const char *s);

#endif
