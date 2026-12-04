/* launchwindow.h: how ../viewer/view.c opens its window on a desktop. Here SDL chooses the screen. Header only. */
#ifndef LAUNCHWINDOW_H
#define LAUNCHWINDOW_H
#include <SDL3/SDL.h>

static SDL_Window *launch_window(const char *title, int w, int h, SDL_WindowFlags flags)
{
    return SDL_CreateWindow(title, w, h, flags);
}
#endif
