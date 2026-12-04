/* Schedule calendar and local vehicle garage. */
#include "view.h"
#include "esc2.h"
#ifdef SCHEDULE_GARAGE
#include "garage_screen.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define SCHEDULE_VERSION "0.2.0"

typedef struct { int day; int minute; char *title, *source; } Event;   /* day: days since 1970-01-01; minute -1: all day */
static Event *events;
static int event_count, bad_lines, first_bad;
static char path[1024];
static struct timespec file_time;
static off_t file_size = -1;

static int today, selected;
static enum { DAYS, MONTH, VEHICLES } shown = DAYS;
static bool running = true, info;
static float mouse_x = -1, mouse_y = -1;
static esc2 escape_key;

/* Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm), and back. */
static int days_from(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil(int z, int *y, int *m, int *d)
{
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = yoe + era * 400 + (*m <= 2);
}

static int weekday(int z) { return ((z % 7) + 7 + 3) % 7; }   /* 0 Monday .. 6 Sunday; 1970-01-01 was a Thursday */

static int days_in_month(int y, int m) { return days_from(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - days_from(y, m, 1); }

static int compare_events(const void *a, const void *b)
{
    const Event *x = a, *y = b;
    if (x->day != y->day) return x->day < y->day ? -1 : 1;
    if (x->minute != y->minute) return x->minute < y->minute ? -1 : 1;   /* all-day events first */
    return strcmp(x->title, y->title);
}

static bool shaped(const char *s, const char *shape)   /* 'd' a digit, anything else itself, nothing more */
{
    for (; *shape; s++, shape++) if (*shape == 'd' ? !SDL_isdigit((unsigned char)*s) : *s != *shape) return false;
    return !*s;
}

/* One line: date <TAB> time or blank <TAB> title <TAB> source (optional). '#' starts a comment line. */
static bool parse_line(char *line, Event *e)
{
    char *field[4] = {0};
    int n = 0;
    line[strcspn(line, "\n")] = 0;
    size_t len = strlen(line);
    if (len && line[len - 1] == '\r') line[--len] = 0;
    if (strchr(line, '\r')) return false;   /* a carriage return inside a line (or old Mac line ends): not read, counted */
    for (char *p = line; n < 4; n++) {
        field[n] = p;
        char *tab = strchr(p, '\t');
        if (!tab) { n++; break; }
        *tab = 0;
        p = tab + 1;
    }
    int y, m, d, h = -1, mi = 0, used = 0;
    if (n < 3 || !shaped(field[0], "dddd-dd-dd") || sscanf(field[0], "%4d-%2d-%2d%n", &y, &m, &d, &used) != 3 || field[0][used] || m < 1 || m > 12 || d < 1 ||
        d > days_in_month(y, m) || !*field[2]) return false;
    if (*field[1]) {
        used = 0;
        if (!shaped(field[1], "dd:dd") || sscanf(field[1], "%2d:%2d%n", &h, &mi, &used) != 2 || field[1][used] || h < 0 || h > 23 || mi < 0 || mi > 59) return false;
    }
    *e = (Event){days_from(y, m, d), h < 0 ? -1 : h * 60 + mi, strdup(field[2]), strdup(n > 3 ? field[3] : "")};
    return e->title && e->source;
}

static void clear_events(void)
{
    for (int i = 0; i < event_count; i++) { free(events[i].title); free(events[i].source); }
    free(events); events = NULL; event_count = 0; bad_lines = 0; first_bad = 0;
}

#ifdef SCHEDULE_GARAGE
static void calendar_due(const char *date,const char *title)
{
    int y,m,d;
    if(!date || !title || !shaped(date,"dddd-dd-dd") || sscanf(date,"%4d-%2d-%2d",&y,&m,&d)!=3 ||
       m<1 || m>12 || d<1 || d>days_in_month(y,m)) return;
    Event e={days_from(y,m,d),-1,strdup(title),strdup("Vehicles")};
    if(!e.title||!e.source){free(e.title);free(e.source);return;}
    Event *more=realloc(events,(size_t)(event_count+1)*sizeof(*events));
    if(!more){free(e.title);free(e.source);return;}
    events=more;events[event_count++]=e;
}
#endif
static void load_events(void)
{
    struct stat st;
    bool exists = !stat(path, &st);
#ifdef SCHEDULE_GARAGE
    if(gs_changed())file_size=-1;
#endif
    if (exists && st.st_mtim.tv_sec == file_time.tv_sec && st.st_mtim.tv_nsec == file_time.tv_nsec && st.st_size == file_size) return;
    if (!exists && file_size == -2) return;
    file_time = exists ? st.st_mtim : (struct timespec){0};
    file_size = exists ? st.st_size : -2;
    clear_events();
    FILE *f = exists ? fopen(path, "r") : NULL;
    char *line = NULL;   /* a line of any length */
    size_t cap = 0;
    for (int number = 1; f && getline(&line, &cap, f) >= 0; number++) {
        if (line[0] == '#' || line[strspn(line, " \t\r\n")] == 0) continue;
        Event e;
        if (!parse_line(line, &e)) { if (!bad_lines++) first_bad = number; continue; }
        Event *more = realloc(events, (size_t)(event_count + 1) * sizeof *more);
        if (!more) { free(e.title); free(e.source); break; }
        events = more;
        events[event_count++] = e;
    }
    free(line);
    if (f) fclose(f);
#ifdef SCHEDULE_GARAGE
    gs_calendar(calendar_due);
#endif
    if(event_count>1) qsort(events, (size_t)event_count, sizeof *events, compare_events);
    dirty = 1;
}

static int first_on(int day)   /* index of the first event on or after day */
{
    int lo = 0, hi = event_count;
    while (lo < hi) { int mid = (lo + hi) / 2; if (events[mid].day < day) lo = mid + 1; else hi = mid; }
    return lo;
}

static void set_today(void)
{
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    today = days_from(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
}

/* ---- drawing ---- */
static int top_height(void) { return lh + lh / 2 + lh / 4; }
static int footer_height(void) { return lh + lh / 2; }
static bool inside(float x, float y, int l, int t, int w, int h) { return x >= l && x < l + w && y >= t && y < t + h; }
static const char *const tab_name[] = {"Days", "Month", "Vehicles"};
static const char *const tab_key[] = {"D", "M","V"};
static int tab_width(void){return 12*cw;}
static const char *const month_name[12] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                           "September", "October", "November", "December"};
static const char *const day_name[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

static void day_label(int z, char *out, size_t n)
{
    int y, m, d;
    civil(z, &y, &m, &d);
    snprintf(out, n, "%s %04d-%02d-%02d%s", day_name[weekday(z)], y, m, d, z == today ? "   today" : "");
}

static void draw_tabs(void)
{
    int top_h = top_height(), text_y = (top_h - lh) / 2, w = tab_width();
    fill(G_RECESSED, 0, 0, (float)out_w, (float)top_h);
    fill(G_SEP, 0, (float)(top_h - 1), (float)out_w, 1);
    for (int i = 0; i < 3; i++) {
        int x = cw / 2 + i * (w + cw / 2);
        if (i == (int)shown) {
            fill_round(G_SURFACE, x, lh / 4, w, top_h - lh / 2, lh / 3);
            fill(G_FOCUS, (float)(x + cw / 2), (float)(top_h - lh / 4 - 2), (float)(w - cw), 2);
        } else if (inside(mouse_x, mouse_y, x, 0, w, top_h) && !info) fill_round(G_HOVER, x, lh / 4, w, top_h - lh / 2, lh / 3);
        draw_str(tab_name[i], i == (int)shown ? G_TEXT : G_SECONDARY, x + cw, text_y);
        draw_str(tab_key[i], i == (int)shown ? G_SECONDARY : G_BOUNDARY, x + w - 2 * cw, text_y);
    }
    char label[64];
    day_label(selected, label, sizeof label);
    if(out_w>68*cw)draw_str(label, G_SECONDARY, cw / 2 + 3 * (w + cw / 2) + 2 * cw, text_y);
    draw_str("F12 info", info ? G_TEXT : G_BOUNDARY, out_w - 9 * cw, text_y);
}

static void draw_event(const Event *e, int x, int y, int cells)
{
    char line[512], when[16] = "";
    if (e->minute >= 0) snprintf(when, sizeof when, "%02d:%02d", e->minute / 60, e->minute % 60);
    snprintf(line, sizeof line, "%-5s  %s", when, e->title);
    draw_fit(line, G_TEXT, x, y, cells - (e->source[0] ? (int)utf8_cells(e->source) + 3 : 0));
    if (e->source[0] && cells > 30) draw_str(e->source, G_BOUNDARY, x + (cells - (int)utf8_cells(e->source)) * cw, y);
}

/* Days: the selected day, then every later day that has events, until the window is full. */
static void draw_days(void)
{
    int y = top_height() + lh / 2, bottom = out_h - footer_height(), cells = out_w / cw - 4;
    int i = first_on(selected);
    for (int day = selected; y + lh <= bottom; ) {
        bool has = i < event_count && events[i].day == day;
        if (has || day == selected) {
            char label[64];
            day_label(day, label, sizeof label);
            fill(day == selected ? G_HOVER : G_SURFACE, 0, (float)y, (float)out_w, (float)(lh + lh / 4));
            if (day == selected) fill(G_FOCUS, 0, (float)y, 3, (float)(lh + lh / 4));
            draw_str(label, day == today ? G_TEXT : G_SECONDARY, 2 * cw, y + lh / 8);
            y += lh + lh / 4;
            if (!has) { draw_str("nothing scheduled", G_BOUNDARY, 4 * cw, y); y += lh; }
            for (; i < event_count && events[i].day == day && y + lh <= bottom; i++, y += lh) draw_event(&events[i], 4 * cw, y, cells - 2);
            y += lh / 2;
        }
        if (i >= event_count && day >= selected) break;
        day = i < event_count ? SDL_max(day + 1, events[i].day) : day + 1;
    }
}

static void month_cell(int index, int *x, int *y, int *w, int *h)   /* index 0..41, Monday first */
{
    int top = top_height() + 2 * lh + lh / 2, bottom = out_h - footer_height();
    *w = out_w / 7; *h = (bottom - top) / 6;
    *x = (index % 7) * *w; *y = top + (index / 7) * *h;
}

static int month_first(void)   /* the day shown in the grid's first cell */
{
    int y, m, d;
    civil(selected, &y, &m, &d);
    int first = days_from(y, m, 1);
    return first - weekday(first);
}

static void draw_month(void)
{
    int y0, m0, d0;
    civil(selected, &y0, &m0, &d0);
    char title[64];
    snprintf(title, sizeof title, "%s %d", month_name[m0 - 1], y0);
    int x, y, w, h;
    month_cell(0, &x, &y, &w, &h);
    draw_str(title, G_TEXT, cw, top_height() + lh / 4);
    for (int c = 0; c < 7; c++) draw_str(day_name[c], G_BOUNDARY, c * w + cw, y - lh);
    int start = month_first();
    for (int k = 0; k < 42; k++) {
        int day = start + k, yy, mm, dd;
        civil(day, &yy, &mm, &dd);
        month_cell(k, &x, &y, &w, &h);
        fill(mm == m0 ? G_SURFACE : G_RECESSED, (float)x + 1, (float)y + 1, (float)w - 2, (float)h - 2);
        if (day == selected) {
            fill(G_FOCUS, (float)x + 1, (float)y + 1, (float)w - 2, 2);
            fill(G_FOCUS, (float)x + 1, (float)(y + h - 3), (float)w - 2, 2);
        }
        char num[16];
        snprintf(num, sizeof num, day == today ? "%d today" : "%d", dd);
        draw_str(num, mm == m0 ? G_TEXT : G_BOUNDARY, x + cw / 2, y + lh / 8);
        int lines = SDL_max(0, (h - lh - lh / 4) / lh), i = first_on(day), shown_n = 0, cells = w / cw - 1;
        int n = 0;
        for (int j = i; j < event_count && events[j].day == day; j++) n++;
        for (int j = i; j < event_count && events[j].day == day && shown_n < lines; j++, shown_n++) {
            if (shown_n == lines - 1 && n > lines) {
                char more[32];
                snprintf(more, sizeof more, "+%d more", n - shown_n);
                draw_str(more, G_SECONDARY, x + cw / 2, y + lh + lh / 4 + shown_n * lh);
                break;
            }
            char line[256];
            if (events[j].minute >= 0) snprintf(line, sizeof line, "%02d:%02d %s", events[j].minute / 60, events[j].minute % 60, events[j].title);
            else snprintf(line, sizeof line, "%s", events[j].title);
            draw_fit(line, G_SECONDARY, x + cw / 2, y + lh + lh / 4 + shown_n * lh, cells);
        }
    }
}

static void draw_footer(void)
{
    int foot = out_h - footer_height(), y = foot + (footer_height() - lh) / 2;
    fill(G_BG, 0, (float)foot, (float)out_w, (float)footer_height());
    fill(G_SEP, 0, (float)foot, (float)out_w, 1);
    char status[1400];
    if (file_size == -2) snprintf(status, sizeof status, "No events file yet: %s", path);
    else if (bad_lines) snprintf(status, sizeof status, "%d events   %d lines not read (first: line %d)   %s", event_count, bad_lines, first_bad, path);
    else snprintf(status, sizeof status, "%d events   %s", event_count, path);
    draw_fit(status, bad_lines || file_size == -2 ? G_WARNING : G_SECONDARY, cw, y, out_w / cw - 18);
    draw_str("schedule " SCHEDULE_VERSION, G_BOUNDARY, out_w - 16 * cw, y);
}

static void draw_info(void)
{
    static const char *const lines[] = {"schedule   " SCHEDULE_VERSION, "",
        "D / M        Days list or month",
        "V            Vehicles, service, parts and CAN",
        "Left Right   Previous or next day",
        "Up Down      A week back or on",
        "PgUp PgDn    A month back or on",
        "T / Home     Today",
        "y            Today, in the days list",
        "F1 / F12     Show or hide this panel",
        "Esc Esc      Close", "",
        "Events: one a line, date TAB time TAB title TAB source, in"};
    int rows = (int)SDL_arraysize(lines) + 1, pad = 2 * cw;
    int w = SDL_min(out_w - 2 * cw, 62 * cw + 2 * pad), h = rows * lh + 2 * pad, left = (out_w - w) / 2, t = top_height() + lh;
    fill_round(G_SEP, left - 1, t - 1, w + 2, h + 2, lh / 3);
    fill_round(G_ELEVATED, left, t, w, h, lh / 3);
    for (int i = 0; i < rows - 1; i++) draw_fit(lines[i], i ? G_SECONDARY : G_TEXT, left + pad, t + pad + i * lh, (w - 2 * pad) / cw);
    draw_fit(path, G_TEXT, left + pad, t + pad + (rows - 1) * lh, (w - 2 * pad) / cw);
}

static void render(void)
{
    SDL_GetCurrentRenderOutputSize(ren, &out_w, &out_h);
    fill(G_BG, 0, 0, (float)out_w, (float)out_h);
    if (shown == DAYS) draw_days();
#ifdef SCHEDULE_GARAGE
    else if(shown==VEHICLES)gs_draw(top_height(),out_h-footer_height());
#endif
    else draw_month();
    draw_footer();
    draw_tabs();
    if (info) draw_info();
    SDL_RenderPresent(ren);
}

/* ---- input ---- */
static void move_months(int by)
{
    int y, m, d;
    civil(selected, &y, &m, &d);
    int total = y * 12 + (m - 1) + by;
    y = total / 12; m = total % 12 + 1;
    selected = days_from(y, m, SDL_min(d, days_in_month(y, m)));
}

static void key(const SDL_KeyboardEvent *e)
{
#ifdef SCHEDULE_GARAGE
    if(shown==VEHICLES && !info && gs_typing() && e->key!=SDLK_ESCAPE){gs_key(e->key);return;}
#endif
    if (e->key == SDLK_ESCAPE) {
        if (esc2_press(&escape_key, SDL_GetTicks(), e->repeat)) running = false;
#ifdef SCHEDULE_GARAGE
        if(gs_typing())gs_key(SDLK_ESCAPE);
#endif
        info = false;
        dirty = 1;
        return;
    }
    esc2_other(&escape_key);
#ifdef SCHEDULE_GARAGE
    if(shown==VEHICLES && !info && gs_key(e->key))return;
#endif
    switch (e->key) {
    case SDLK_F1: case SDLK_F12: if (!e->repeat) info = !info; break;
    case SDLK_D: shown = DAYS; break;
    case SDLK_M: shown = MONTH; break;
    case SDLK_V: shown = VEHICLES; break;
    case SDLK_LEFT: selected--; break;
    case SDLK_RIGHT: selected++; break;
    case SDLK_UP: selected -= 7; break;
    case SDLK_DOWN: selected += 7; break;
    case SDLK_PAGEUP: move_months(-1); break;
    case SDLK_PAGEDOWN: move_months(1); break;
    case SDLK_T: case SDLK_HOME: set_today(); selected = today; break;
    case SDLK_Y: set_today(); selected = today; shown = DAYS; info = false; break;
    }
    dirty = 1;
}

static void click(float x, float y)
{
    int top_h = top_height(), w = tab_width();
    if (y < top_h) {
        if (x >= out_w - 10 * cw) info = !info;
        for (int i = 0; i < 3 && !info; i++) if (inside(x, y, cw / 2 + i * (w + cw / 2), 0, w, top_h)) {
#ifdef SCHEDULE_GARAGE
            if(gs_typing())gs_key(SDLK_ESCAPE);
#endif
            shown = i==0 ? DAYS : i==1 ? MONTH : VEHICLES;
        }
        return;
    }
    if (info) { info = false; return; }
#ifdef SCHEDULE_GARAGE
    if(shown==VEHICLES){gs_click(x,y);return;}
#endif
    if (shown == MONTH)
        for (int k = 0; k < 42; k++) {
            int cx, cy, cw_, ch;
            month_cell(k, &cx, &cy, &cw_, &ch);
            if (inside(x, y, cx, cy, cw_, ch)) { selected = month_first() + k; break; }
        }
}

static void event(SDL_Event *e)
{
    SDL_ConvertEventToRenderCoordinates(ren, e);
    switch (e->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: running = false; break;
    case SDL_EVENT_KEY_DOWN: key(&e->key); break;
#ifdef SCHEDULE_GARAGE
    case SDL_EVENT_TEXT_INPUT: if(shown==VEHICLES && gs_typing())gs_text(e->text.text);break;
#endif
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: view_set_font(); dirty = 1; break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_FOCUS_GAINED:
        load_events(); dirty = 1; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: esc2_other(&escape_key); break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: mouse_x = mouse_y = -1; dirty = 1; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e->button.button == SDL_BUTTON_LEFT) click(e->button.x, e->button.y); dirty = 1; break;
    case SDL_EVENT_MOUSE_MOTION: mouse_x = e->motion.x; mouse_y = e->motion.y; if (e->motion.y < top_height()) dirty = 1; break;
    case SDL_EVENT_MOUSE_WHEEL: {
        float ticks = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y;
#ifdef SCHEDULE_GARAGE
        if(shown==VEHICLES)gs_key(ticks>0?SDLK_UP:SDLK_DOWN);
        else
#endif
        if (shown == MONTH) move_months(ticks > 0 ? -1 : 1); else selected -= (int)ticks;
        dirty = 1;
        break;
    }
    }
}

static void find_file(void)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (xdg && *xdg) snprintf(path, sizeof path, "%s/schedule/events.tsv", xdg);
    else snprintf(path, sizeof path, "%s/.config/schedule/events.tsv", home ? home : ".");
}

int main(int argc, char **argv)
{
    if (argc > 2 || (argc==2 && strcmp(argv[1],"--garage"))) { fprintf(stderr, "usage: schedule [--garage]\n"); return 2; }
    if(argc==2)shown=VEHICLES;
    SDL_SetHint(SDL_HINT_APP_ID, "schedule");
    if (view_init("Schedule", "schedule", SCHEDULE_VERSION) < 0) return 1;
    SDL_SetWindowMinimumSize(win, 640, 420);
    find_file();
#ifdef SCHEDULE_GARAGE
    gs_init();
#endif
    set_today();
    selected = today;
    load_events();
    while (running) {
        if (dirty) { dirty = 0; render(); }
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 1000)) {
            int was = today;
            load_events();
            set_today();
            if (today != was) dirty = 1;
            continue;
        }
        do { event(&e); } while (running && SDL_PollEvent(&e));
    }
    clear_events();
#ifdef SCHEDULE_GARAGE
    gs_close();
#endif
    SDL_Quit();
    return 0;
}
