#ifndef SCHEDULE_GARAGE_SCREEN_H
#define SCHEDULE_GARAGE_SCREEN_H
#include <SDL3/SDL.h>
#include <stdbool.h>
void gs_init(void);
void gs_close(void);
bool gs_changed(void);
void gs_calendar(void (*add)(const char *date,const char *title));
void gs_draw(int top,int bottom);
bool gs_key(SDL_Keycode key);
bool gs_typing(void);
void gs_text(const char *s);
void gs_click(float x,float y);
void gs_web(void);
#endif
