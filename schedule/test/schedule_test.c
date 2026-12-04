/* schedule's headless check: date arithmetic, the file format, sorting, live re-reading, the month grid and keys. */
#include <SDL3/SDL.h>
#ifndef SCHEDULE_SOURCE
#define SCHEDULE_SOURCE "../schedule.c"
#endif
#define SDL_RenderPresent(renderer) ((void)(renderer))
#define main schedule_entry
#include SCHEDULE_SOURCE
#undef main
#include <unistd.h>

static int checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { fprintf(stderr, "schedule FAIL %s\n", what); exit(1); } }
static void press(SDL_Keycode k) { SDL_Event e = {.key = {.type = SDL_EVENT_KEY_DOWN, .key = k}}; event(&e); }

int main(int argc, char **argv)
{
    int y, m, d;
    check(days_from(1970, 1, 1) == 0 && days_from(2026, 11, 27) == 20784, "days from 1970");
    civil(20784, &y, &m, &d); check(y == 2026 && m == 11 && d == 27, "days back to a date");
    check(weekday(days_from(2026, 11, 27)) == 4 && weekday(days_from(2026, 11, 1)) == 6, "weekdays, Monday first");
    check(days_in_month(2028, 2) == 29 && days_in_month(2026, 2) == 28 && days_in_month(2026, 12) == 31, "month lengths");

    char dir[512], cfg[600], file[700];
    snprintf(dir, sizeof dir, "%s/build/test-%d", getenv("PWD") ? getenv("PWD") : ".", (int)getpid());
    snprintf(cfg, sizeof cfg, "%s/schedule", dir);
    snprintf(file, sizeof file, "%s/events.tsv", cfg);
    check(SDL_CreateDirectory(cfg), "test folder");
    FILE *f = fopen(file, "w");
    fprintf(f, "# events\n2026-12-03\t14:30\tDentist\tmanual\n2026-12-01\t\tTrash and recycling\tpickups\n"
               "2026-12-01\t07:00\tEarly\n\n2026-02-30\t\tNo such day\tx\n2026-12-05\t25:00\tBad time\tx\n2026-12-06\t\t\tx\n");
    fclose(f);
    setenv("XDG_CONFIG_HOME", dir, 1);
    check(view_init("schedule check", "schedule-test", "test") == 0, "window");
    find_file();
    load_events();
    check(event_count == 3 && bad_lines == 3 && first_bad == 6, "three events read, three bad lines counted");
    check(events[0].day == days_from(2026, 12, 1) && events[0].minute == -1 && !strcmp(events[0].title, "Trash and recycling") &&
          !strcmp(events[0].source, "pickups"), "all-day event first on its day");
    check(events[1].minute == 7 * 60 && !strcmp(events[1].source, "") && events[2].minute == 14 * 60 + 30, "timed events in order");
    check(first_on(days_from(2026, 12, 2)) == 2, "first event on or after a day");

    selected = days_from(2026, 12, 15);
    check(month_first() == days_from(2026, 11, 30), "month grid starts on the Monday before the 1st");
    press(SDLK_M); check(shown == MONTH, "M shows the month");
    render();
    int x, yy, w, h;
    month_cell(1, &x, &yy, &w, &h);
    SDL_Event c = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .button = SDL_BUTTON_LEFT, .x = (float)(x + w / 2), .y = (float)(yy + h / 2)}};
    event(&c);
    check(selected == days_from(2026, 12, 1), "clicking a month cell selects its day");
    press(SDLK_PAGEDOWN); check(selected == days_from(2027, 1, 1), "PgDn: a month on");
    selected = days_from(2026, 1, 31); press(SDLK_PAGEDOWN); check(selected == days_from(2026, 2, 28), "PgDn keeps the day inside short months");
    press(SDLK_DOWN); check(selected == days_from(2026, 3, 7), "Down: a week on");
    press(SDLK_D); check(shown == DAYS, "D shows the days");
    render();

    f = fopen(file, "a"); fprintf(f, "2026-12-02\t\tAdded later\timporter\n"); fclose(f);
    load_events();
    check(event_count == 4 && events[2].day == days_from(2026, 12, 2), "file read again when it changes");
    f = fopen(file, "a");
    fprintf(f, "26-12-01\t\tShort year\tx\n2026-12-04\t 9:30\tSpace in the time\tx\n2026-12-04\t10:00\t");
    for (int i = 0; i < 5000; i++) fputc('L', f);
    fprintf(f, "\tx\n2026-12-04\t11:00\tAfter the long line\tx\n2026-12-05\t\tCR one\tx\r2026-12-06\t\tCR two\tx\r\n");
    fclose(f);
    load_events();
    bool odd_read = false;
    for (int i = 0; i < event_count; i++) odd_read = odd_read || !strcmp(events[i].title, "Short year") || !strcmp(events[i].title, "Space in the time");
    check(!odd_read, "a date or time not in the format is not read");
    int at4 = first_on(days_from(2026, 12, 4));
    check(at4 + 1 < event_count && strlen(events[at4].title) == 5000 && !strcmp(events[at4].source, "x") &&
          !strcmp(events[at4 + 1].title, "After the long line"), "a long title read whole");
    check(event_count == 6 && bad_lines == 6 && first_bad == 6, "both counted as bad lines; a long line is one line; a CR inside a line is a bad line");
    if (argc > 1) {
        selected = days_from(2026, 12, 1); today = days_from(2026, 11, 27); shown = MONTH;
        render();
        SDL_Surface *s = SDL_RenderReadPixels(ren, NULL);
        check(s && SDL_SavePNG(s, argv[1]), "picture written");
        SDL_DestroySurface(s);
    }
    press(SDLK_Y); check(shown == DAYS && selected == today, "y: today, in the days list");
    press(SDLK_ESCAPE); check(running, "one Escape stays open");
    press(SDLK_ESCAPE); check(!running, "two Escapes close");
    clear_events();
    remove(file); SDL_RemovePath(cfg); SDL_RemovePath(dir);
    SDL_Quit();
    printf("schedule PASS %d assertions\n", checks);
    return 0;
}
