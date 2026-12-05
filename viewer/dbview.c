/* dbview: SQLite databases and .tree lists, read only. Databases and trees on the left (from settings files
   read live), one tab per table or view at the top, its rows below with sort buttons above them; a tree shows as a
   collapsible outline. Every query runs on one worker thread; a result
   is shown only if nothing newer was asked for since. */
#include "view.h"
#include "esc2.h"
#include "tree.h"
#include "mk_stats.h"
#include <math.h>
#include <sqlite3.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DBVIEW_VERSION "0.5.0"
enum { TEXT, DATE, NUMBER, KINDS };
static const char *const kind_name[KINDS] = {"Text", "Date", "Number"};
static const char *const kind_order[KINDS][2] = {{"A-Z", "Z-A"}, {"oldest first", "newest first"}, {"low to high", "high to low"}};
static const SDL_Keycode kind_key[KINDS] = {SDLK_T, SDLK_D, SDLK_N};
enum { PAGE_ROWS = 400 };

/* ---- the worker ---- */
typedef struct { int generation, what; char *db, *table, *order; long long offset; bool first; } Request;   /* what: 0 tables, 1 page */
typedef struct {
    int generation, what;
    char error[256];
    char **tables; int table_count;
    char **cols; int *kinds, *lengths; int col_count;   /* lengths: each column's longest value, in characters */
    long long total, offset; int rows;
    char **cells;   /* rows x col_count, NULL where the value is missing */
} Result;

static struct {
    SDL_Mutex *lock; SDL_Condition *wake; SDL_Thread *thread;
    Request request; bool pending, quit;
    Result *done;
} worker;
static atomic_int asked;   /* the newest request's generation */
static Uint32 result_event;

static void free_strings(char **s, size_t n) { if (s) for (size_t i = 0; i < n; i++) free(s[i]); free(s); }

static void free_result(Result *r)
{
    if (!r) return;
    free_strings(r->tables, (size_t)r->table_count);
    free_strings(r->cols, (size_t)r->col_count);
    free(r->kinds);
    free(r->lengths);
    free_strings(r->cells, (size_t)r->rows * (size_t)r->col_count);
    free(r);
}

static char *quoted(const char *name)   /* an SQL identifier in double quotes */
{
    size_t n = strlen(name), extra = 0;
    for (size_t i = 0; i < n; i++) extra += name[i] == '"';
    char *q = malloc(n + extra + 3), *p = q;
    if (!q) return NULL;
    *p++ = '"';
    for (size_t i = 0; i < n; i++) { if (name[i] == '"') *p++ = '"'; *p++ = name[i]; }
    *p++ = '"'; *p = 0;
    return q;
}

static char *cell(sqlite3_stmt *s, int i)
{
    int type = sqlite3_column_type(s, i);
    if (type == SQLITE_NULL) return NULL;
    char *out;
    if (type == SQLITE_BLOB) {
        if (asprintf(&out, "[%d bytes]", sqlite3_column_bytes(s, i)) < 0) return strdup("?");
        return out;
    }
    const unsigned char *t = sqlite3_column_text(s, i);
    out = strdup(t ? (const char *)t : "");
    for (char *p = out; p && *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    return out;
}

static bool date_like(const char *t)
{
    return t && strlen(t) >= 10 && SDL_isdigit(t[0]) && SDL_isdigit(t[1]) && SDL_isdigit(t[2]) && SDL_isdigit(t[3]) &&
           t[4] == '-' && SDL_isdigit(t[5]) && SDL_isdigit(t[6]) && t[7] == '-' && SDL_isdigit(t[8]) && SDL_isdigit(t[9]);
}

/* A column's kind from its values (its first 200): dates if most look like YYYY-MM-DD, numbers if most are numbers;
   an empty column falls back on its declared type. count_kind is called for each value read, classify once after. */
static void count_kind(int type, const char *t, int i, int *seen, int *dates, int *numbers)
{
    char *end;
    seen[i]++;
    if (date_like(t)) dates[i]++;
    else if (type == SQLITE_INTEGER || type == SQLITE_FLOAT || (t && *t && (strtod(t, &end), !*end))) numbers[i]++;
}

static void classify(sqlite3_stmt *s, Result *r, const int *seen, const int *dates, const int *numbers)
{
    int n = r->col_count;
    r->kinds = calloc((size_t)(n ? n : 1), sizeof *r->kinds);
    if (r->kinds && seen && dates && numbers) {
        for (int i = 0; i < n; i++) {
            const char *decl = sqlite3_column_decltype(s, i);
            char upper[64] = "";
            for (int j = 0; decl && decl[j] && j < 63; j++) upper[j] = (char)SDL_toupper(decl[j]), upper[j+1] = 0;
            if (seen[i] ? 2*dates[i] > seen[i] : strstr(upper, "DATE") || strstr(upper, "TIME")) r->kinds[i] = DATE;
            else if (seen[i] ? 2*numbers[i] > seen[i] : strstr(upper, "INT") || strstr(upper, "REAL") || strstr(upper, "NUM") ||
                     strstr(upper, "FLOA") || strstr(upper, "DOUB") || strstr(upper, "DEC")) r->kinds[i] = NUMBER;
            else r->kinds[i] = TEXT;
        }
    }
}

/* file:PATH?mode=ro with ?, # and % in the path escaped; an absolute path gets the empty authority (file:///...). */
static char *uri_of(const char *path)
{
    char *u = malloc(3 * strlen(path) + 16), *p = u;
    if (!u) return NULL;
    p += sprintf(p, path[0] == '/' ? "file://" : "file:");
    for (const unsigned char *c = (const unsigned char *)path; *c; c++)
        if (*c == '?' || *c == '#' || *c == '%') p += sprintf(p, "%%%02X", *c);
        else *p++ = (char)*c;
    strcpy(p, "?mode=ro");
    return u;
}

static Result *run(sqlite3 **db, char **db_path, const Request *q)
{
    Result *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->generation = q->generation; r->what = q->what; r->total = -1; r->offset = q->offset;
    if (!*db_path || strcmp(*db_path, q->db)) {
        sqlite3_close(*db); *db = NULL; free(*db_path); *db_path = NULL;
        char *uri = uri_of(q->db);
        if (!uri || sqlite3_open_v2(uri, db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL) != SQLITE_OK) {
            snprintf(r->error, sizeof r->error, "%s", *db ? sqlite3_errmsg(*db) : "could not open");
            sqlite3_close(*db); *db = NULL; free(uri);
            return r;
        }
        free(uri);
        sqlite3_busy_timeout(*db, 2000);
        *db_path = strdup(q->db);
    }
    sqlite3_stmt *s = NULL;
    if (q->what == 0) {
        const char *sql = "SELECT name FROM sqlite_master WHERE type IN ('table','view') AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' "
                          "ORDER BY name = 'android_metadata', name COLLATE NOCASE";   /* Android's own table last, not first */
        if (sqlite3_prepare_v2(*db, sql, -1, &s, NULL) != SQLITE_OK) { snprintf(r->error, sizeof r->error, "%s", sqlite3_errmsg(*db)); return r; }
        int rc;
        while ((rc = sqlite3_step(s)) == SQLITE_ROW) {
            char **more = realloc(r->tables, (size_t)(r->table_count + 1) * sizeof *more);
            if (!more) break;
            r->tables = more;
            const unsigned char *name = sqlite3_column_text(s, 0);   /* as stored: it is asked for as it is */
            r->tables[r->table_count++] = strdup(name ? (const char *)name : "");
        }
        if (rc != SQLITE_DONE && rc != SQLITE_ROW) snprintf(r->error, sizeof r->error, "%s", sqlite3_errmsg(*db));
        sqlite3_finalize(s);
        return r;
    }
    /* A table's first page reads the whole table once, keeping its first PAGE_ROWS rows: on the way it counts the
       rows, measures each column's longest value (so a later page never clips) and classifies the first 200 values,
       so a slow view runs once per open, not once for each. Later pages read only their own rows. */
    char *t = quoted(q->table), *sql = NULL;
    if (!t || (q->first ? asprintf(&sql, "SELECT * FROM %s", t)
                        : asprintf(&sql, "SELECT * FROM %s%s%s LIMIT %d OFFSET %lld", t, q->order ? " ORDER BY " : "",
                                   q->order ? q->order : "", PAGE_ROWS, q->offset)) < 0 ||
        sqlite3_prepare_v2(*db, sql, -1, &s, NULL) != SQLITE_OK) {
        snprintf(r->error, sizeof r->error, "%s", sqlite3_errmsg(*db));
        free(t); free(sql);
        return r;
    }
    r->col_count = sqlite3_column_count(s);
    size_t width = (size_t)(r->col_count ? r->col_count : 1);
    r->cols = calloc(width, sizeof *r->cols);
    for (int i = 0; r->cols && i < r->col_count; i++) r->cols[i] = strdup(sqlite3_column_name(s, i));
    int *seen = NULL, *dates = NULL, *numbers = NULL;
    if (q->first) {
        r->lengths = calloc(width, sizeof *r->lengths);
        seen = calloc(width, sizeof *seen); dates = calloc(width, sizeof *dates); numbers = calloc(width, sizeof *numbers);
    }
    long long scanned = 0;   /* rows read, kept or not */
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(s)) == SQLITE_ROW && atomic_load(&asked) == q->generation) {
        bool keep = r->rows < PAGE_ROWS;
        if (keep) {
            size_t need = (size_t)(r->rows + 1) * (size_t)r->col_count;
            if (need > cap) {
                size_t more_cap = need * 2;
                char **more = realloc(r->cells, more_cap * sizeof *more);
                if (!more) break;
                r->cells = more; cap = more_cap;
            }
        }
        for (int i = 0; i < r->col_count; i++) {
            int type = sqlite3_column_type(s, i);   /* before any conversion: it is undefined after one */
            if (keep) r->cells[(size_t)r->rows * (size_t)r->col_count + (size_t)i] = cell(s, i);
            if (!q->first || type == SQLITE_NULL) continue;
            int length = type == SQLITE_BLOB ? sqlite3_column_bytes(s, i) : 0;
            const char *v = (const char *)sqlite3_column_text(s, i);
            if (type != SQLITE_BLOB) length = (int)utf8_cells(v ? v : "");   /* as SQL's length(): characters */
            if (r->lengths && length > r->lengths[i]) r->lengths[i] = length;
            if (scanned < 200 && seen && dates && numbers) count_kind(type, v, i, seen, dates, numbers);
        }
        if (keep) r->rows++;
        scanned++;
    }
    if (rc != SQLITE_DONE && rc != SQLITE_ROW)   /* stopped by an error: the rows before it stay, and it is said */
        snprintf(r->error, sizeof r->error, "Read stopped after row %lld: %s", q->first ? scanned : q->offset + r->rows, sqlite3_errmsg(*db));
    if (q->first) {
        classify(s, r, seen, dates, numbers);
        r->total = scanned;
    }
    sqlite3_finalize(s);
    free(sql); free(seen); free(dates); free(numbers);
    free(t);
    return r;
}

static int SDLCALL work(void *unused)
{
    (void)unused;
    sqlite3 *db = NULL;
    char *db_path = NULL;
    SDL_LockMutex(worker.lock);
    for (;;) {
        while (!worker.pending && !worker.quit) SDL_WaitCondition(worker.wake, worker.lock);
        if (worker.quit) break;
        Request q = worker.request;
        worker.request = (Request){0};
        worker.pending = false;
        SDL_UnlockMutex(worker.lock);
        Result *r = run(&db, &db_path, &q);
        free(q.db); free(q.table); free(q.order);
        SDL_LockMutex(worker.lock);
        free_result(worker.done);
        worker.done = r;
        SDL_Event e = {.type = result_event};
        SDL_PushEvent(&e);
    }
    SDL_UnlockMutex(worker.lock);
    sqlite3_close(db);
    free(db_path);
    return 0;
}

static bool ask(int what, const char *db, const char *table, const char *order, long long offset, bool first)
{
    if (!worker.thread) {
        result_event = SDL_RegisterEvents(1);
        worker.lock = SDL_CreateMutex();
        worker.wake = SDL_CreateCondition();
        if (!result_event || !worker.lock || !worker.wake ||
            !(worker.thread = SDL_CreateThread(work, "dbview query", NULL))) return false;
    }
    Request q = {.generation = atomic_fetch_add(&asked, 1) + 1, .what = what, .db = strdup(db),
                 .table = table ? strdup(table) : NULL, .order = order ? strdup(order) : NULL, .offset = offset, .first = first};
    SDL_LockMutex(worker.lock);
    free(worker.request.db); free(worker.request.table); free(worker.request.order);
    worker.request = q;
    worker.pending = true;
    SDL_SignalCondition(worker.wake);
    SDL_UnlockMutex(worker.lock);
    return true;
}

static void stop_worker(void)
{
    if (!worker.thread) return;
    atomic_fetch_add(&asked, 1);
    SDL_LockMutex(worker.lock);
    worker.quit = true;
    SDL_SignalCondition(worker.wake);
    SDL_UnlockMutex(worker.lock);
    SDL_WaitThread(worker.thread, NULL);
    worker.thread = NULL;
    free_result(worker.done);
    worker.done = NULL;
    free(worker.request.db); free(worker.request.table); free(worker.request.order);
    worker.request = (Request){0};
}

/* ---- what is shown ---- */
typedef struct { char *path, *name; bool missing; } Database;
static Database *dbs;
static int db_sel = -1;
static char config[1024];
static struct timespec config_time;
static off_t config_size = -1;

static char **tables;
static int table_count, table_sel = -1, tab_first;
static Result *page;            /* rows of the open table, with its columns */
static int *widths, *kinds, col_count;
static long long total = -1, top, asked_offset = -1;
static int left_col;
static int sort_kind = -1, sort_col[KINDS], sort_down[KINDS];
static char notice[1200];
static bool running = true, info, sidebar = true, loading;
static int side_cells = 28;
static float mouse_x = -1, mouse_y = -1;
static bool dragging_divider;
static esc2 escape_key;

static int top_height(void) { return lh + lh / 2 + lh / 4; }
static const char *tab_label(int i)   /* a table's name as shown: tabs and line breaks as spaces */
{
    static char b[512];
    snprintf(b, sizeof b, "%s", tables[i]);
    for (char *p = b; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    return b;
}
static int row_height(void) { return lh + lh / 4; }
/* A narrow window, under 66 cells (a phone held upright has 54 to 63; the smallest desktop window
   71): the sidebar folds into a panel over the rows, opened by the ≡ button at the left of the tab row and closed by a
   choice in it or a tap beside it; button bars wrap onto more rows, and a toolbar gives touch the keyboard's actions. */
static bool narrow(void) { return out_w < 66 * cw; }
static int panel_width(void) { return sidebar ? narrow() ? SDL_min(out_w - 4 * cw, 40 * cw) : SDL_min(side_cells * cw, out_w / 2) : 0; }
static int side_width(void) { return narrow() ? 0 : panel_width(); }
static int tabs_left(void) { return narrow() ? 4 * cw : cw / 2; }
static int bar_rows = 1;   /* rows the sort or tree buttons took when last drawn: more than one only when narrow */
static int footer_height(void) { return lh + lh / 2; }
static int toolbar_height(void) { return narrow() ? row_height() + lh / 4 : 0; }   /* touch buttons for keyboard-only actions */
static int sort_top(void) { return top_height() + lh / 4 + toolbar_height(); }
static int header_top(void) { return sort_top() + bar_rows * (row_height() + lh / 4) - lh / 4 + lh / 2; }
static int list_top(void) { return header_top() + row_height(); }
static int visible_rows(void) { return SDL_max(1, (out_h - footer_height() - list_top()) / row_height()); }
static bool inside(float x, float y, int l, int t, int w, int h) { return x >= l && x < l + w && y >= t && y < t + h; }
static int db_count;
static int trees_top(void) { return top_height() + lh + lh / 4 + db_count * (lh + lh / 2) + lh / 2; }

/* Cells: a rectangle from the anchor to the cursor (rows absolute, columns by index), and the go-to box. */
static bool selecting, dragging_cells, going;
static void selection_status(char *out, size_t size);
static long long anchor_row, cursor_row;
static int anchor_col, cursor_col;
static char goto_text[96];

static void clear_table(void)
{
    selecting = false;
    free_result(page); page = NULL;
    free(widths); widths = NULL; free(kinds); kinds = NULL;
    col_count = 0; total = -1; top = 0; left_col = 0; asked_offset = -1; sort_kind = -1;
    for (int k = 0; k < KINDS; k++) sort_col[k] = -1, sort_down[k] = 0;
}

static void clear_tables(void)
{
    free_strings(tables, (size_t)table_count);
    tables = NULL; table_count = 0; table_sel = -1; tab_first = 0;
    clear_table();
}

static char *order_clause(void)
{
    if (sort_kind < 0 || sort_col[sort_kind] < 0 || !page) return NULL;
    char *name = quoted(page->cols[sort_col[sort_kind]]), *order = NULL;
    const char *dir = sort_down[sort_kind] ? "DESC" : "ASC";
    if (name) {
        if (sort_kind == TEXT) { if (asprintf(&order, "%s COLLATE NOCASE %s NULLS LAST", name, dir) < 0) order = NULL; }
        else if (sort_kind == NUMBER) { if (asprintf(&order, "CAST(%s AS REAL) %s NULLS LAST", name, dir) < 0) order = NULL; }
        else if (asprintf(&order, "%s %s NULLS LAST", name, dir) < 0) order = NULL;
    }
    free(name);
    return order;
}

/* Rows from offset, keeping the columns already known (first: the table was just opened). */
static void ask_page(long long offset, bool first)
{
    if (db_sel < 0 || table_sel < 0) return;
    char *order = first ? NULL : order_clause();
    if (!ask(1, dbs[db_sel].path, tables[table_sel], order, offset, first))
        snprintf(notice, sizeof notice, "Could not start the query thread");
    free(order);
    asked_offset = offset;
    loading = true;
    dirty = 1;
}

static void open_table(int i)
{
    if (i < 0 || i >= table_count) return;
    clear_table();
    table_sel = i;
    ask_page(0, true);
}

static void close_tree(void);
static void open_database(int i)
{
    if (i < 0 || i >= db_count) return;
    close_tree();
    db_sel = i;
    clear_tables();
    notice[0] = 0;
    if (dbs[i].missing) { snprintf(notice, sizeof notice, "%s is missing", dbs[i].path); return; }
    if (!ask(0, dbs[i].path, NULL, NULL, 0, false)) snprintf(notice, sizeof notice, "Could not start the query thread");
    loading = true;
    dirty = 1;
}

/* A sort button: the first click sorts ascending, the next descending, then ascending again. */
static void press_sort(int kind)
{
    if (!page || kind < 0 || kind >= KINDS || sort_col[kind] < 0) return;
    if (sort_kind == kind) sort_down[kind] = !sort_down[kind];
    else { sort_kind = kind; sort_down[kind] = 0; }
    top = 0; selecting = false;
    ask_page(0, false);
}

static void next_column(int kind)   /* the column a sort button uses: the next one of its kind */
{
    if (!page || sort_col[kind] < 0) return;
    for (int step = 1; step <= col_count; step++) {
        int c = (sort_col[kind] + step) % col_count;
        if (kinds[c] == kind) { sort_col[kind] = c; break; }
    }
    if (sort_kind == kind) { top = 0; ask_page(0, false); }
    dirty = 1;
}

static void reset(void)   /* y: the table's own order, at the top, sidebar back */
{
    sidebar = true; side_cells = 28; info = false; selecting = false;
    if (page && sort_kind >= 0) { sort_kind = -1; for (int k = 0; k < KINDS; k++) sort_down[k] = 0; top = 0; left_col = 0; ask_page(0, false); }
    top = 0; left_col = 0;
    dirty = 1;
}

static void take_result(void)
{
    if (!worker.lock) return;
    SDL_LockMutex(worker.lock);
    Result *r = worker.done;
    worker.done = NULL;
    SDL_UnlockMutex(worker.lock);
    if (!r) return;
    if (r->generation != atomic_load(&asked)) { free_result(r); return; }   /* something newer was asked for */
    loading = false;
    if (r->error[0]) {
        snprintf(notice, sizeof notice, "%s", r->error);
        dirty = 1;
        if (r->what != 1 || !r->cols) { free_result(r); return; }   /* a page read part way is shown, with the error */
    }
    if (r->what == 0) {
        clear_tables();
        tables = r->tables; table_count = r->table_count;
        r->tables = NULL; r->table_count = 0;
        free_result(r);
        if (table_count) open_table(0);
    } else {
        if (r->kinds) {   /* the table's first page: its columns, kinds, size and column widths */
            free(kinds); free(widths);
            kinds = r->kinds; r->kinds = NULL;
            col_count = r->col_count;
            total = r->total;
            widths = calloc((size_t)(col_count ? col_count : 1), sizeof *widths);
            for (int c = 0; widths && c < col_count; c++) {
                int w = SDL_max((int)utf8_cells(r->cols[c]), r->lengths ? r->lengths[c] : 0);
                for (int i = 0; i < r->rows && i < 200; i++) {
                    const char *v = r->cells[(size_t)i * (size_t)col_count + (size_t)c];
                    w = SDL_max(w, v ? (int)utf8_cells(v) : 1);
                }
                widths[c] = SDL_clamp(w, 3, 32);
            }
            for (int k = 0; k < KINDS; k++) {
                sort_col[k] = -1;
                for (int c = 0; c < col_count && sort_col[k] < 0; c++) if (kinds[c] == k) sort_col[k] = c;
            }
        }
        free_result(page);
        page = r;
    }
    dirty = 1;
}

/* ---- the settings file: one database path a line; # starts a comment; a leading tilde is the home folder ---- */
static void load_config(void)
{
    struct stat st;
    bool exists = !stat(config, &st);
    if (exists && st.st_mtim.tv_sec == config_time.tv_sec && st.st_mtim.tv_nsec == config_time.tv_nsec && st.st_size == config_size) return;
    if (!exists && config_size == -2) return;
    config_time = exists ? st.st_mtim : (struct timespec){0};
    config_size = exists ? st.st_size : -2;
    char *selected = db_sel >= 0 ? strdup(dbs[db_sel].path) : NULL;
    for (int i = 0; i < db_count; i++) { free(dbs[i].path); free(dbs[i].name); }
    free(dbs); dbs = NULL; db_count = 0;
    FILE *f = exists ? fopen(config, "r") : NULL;
    char line[2048];
    const char *home = getenv("HOME");
    while (f && fgets(line, sizeof line, f)) {
        char *p = line, *hash = strchr(p, '#');
        if (hash) *hash = 0;
        while (*p == ' ' || *p == '\t') p++;
        size_t n = strlen(p);
        while (n && (p[n-1] == '\n' || p[n-1] == '\r' || p[n-1] == ' ' || p[n-1] == '\t')) p[--n] = 0;
        if (!n) continue;
        char *path = NULL;
        if (p[0] == '~' && p[1] == '/' && home) { if (asprintf(&path, "%s%s", home, p + 1) < 0) path = NULL; }
        else path = strdup(p);
        Database *more = path ? realloc(dbs, (size_t)(db_count + 1) * sizeof *more) : NULL;
        if (!more) { free(path); break; }
        dbs = more;
        const char *slash = strrchr(path, '/');
        dbs[db_count++] = (Database){path, strdup(slash ? slash + 1 : path), stat(path, &st) != 0};
    }
    if (f) fclose(f);
    int keep = -1;
    for (int i = 0; selected && i < db_count; i++) if (!strcmp(dbs[i].path, selected)) keep = i;
    free(selected);
    if (keep >= 0) db_sel = keep;
    else { db_sel = -1; clear_tables(); if (db_count) open_database(0); }
    if (!exists) snprintf(notice, sizeof notice, "No settings file: %s", config);
    dirty = 1;
}

/* ---- trees: .tree files listed in $XDG_CONFIG_HOME/dbview/trees (a file, or a folder of them, a line) ---- */
typedef struct { char *path, *name; } TreeFile;
static TreeFile *tree_files;
static int tree_file_count, tree_sel = -1, tree_cursor, tree_top;
static char trees_config[1024];
static Tree tree;
static bool *opened;                  /* a node's children shown */
static int *rows, row_count;          /* the nodes shown, in order */
static int tree_sort;                 /* siblings ordered: 0 as in the file, 1 name A-Z, 2 name Z-A, 3 most under first, 4 fewest */
static int depth_on;                  /* the depth button last pressed while its view stands, else 0 */
static int *under;                    /* how many nodes are under each */
static bool finding;                  /* find takes the keyboard while it is open */
static char find_text[128];
static struct timespec tree_time;
static int shown_trees = -1;

static int compare_nodes(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    int c = tree_sort <= 2 ? strcasecmp(tree.n[x].label, tree.n[y].label) : under[y] - under[x];
    if (tree_sort == 2 || tree_sort == 4) c = -c;
    return c ? c : (x > y) - (x < y);
}

static void collect(const int *nodes, int n, int depth)
{
    int *order = malloc(sizeof(int) * (size_t)(n ? n : 1));
    if (!order) return;
    memcpy(order, nodes, sizeof(int) * (size_t)n);
    if (tree_sort) qsort(order, (size_t)n, sizeof *order, compare_nodes);
    for (int i = 0; i < n; i++) {
        rows[row_count++] = order[i];
        if (opened[order[i]]) collect(tree.n[order[i]].kid, tree.n[order[i]].nkid, depth + 1);
    }
    free(order);
}

static void build_rows(void)
{
    row_count = 0;
    if (!tree.nn || !rows) return;
    int *top_nodes = malloc(sizeof(int) * (size_t)tree.nn), n = 0;
    if (!top_nodes) return;
    for (int i = 0; i < tree.nn; i++) if (tree.n[i].parent < 0) top_nodes[n++] = i;
    collect(top_nodes, n, 0);
    free(top_nodes);
}

static int row_of(int node) { for (int i = 0; i < row_count; i++) if (rows[i] == node) return i; return -1; }

static void show_node(int node)   /* open its ancestors, put the cursor on it and scroll it into view */
{
    if (node < 0 || node >= tree.nn) return;   /* an empty tree has no node to show */
    for (int p = tree.n[node].parent; p >= 0; p = tree.n[p].parent) if (!opened[p]) { opened[p] = true; depth_on = 0; }
    build_rows();
    tree_cursor = node;
    int r = row_of(node), n = visible_rows();
    if (r >= 0 && (r < tree_top || r >= tree_top + n)) tree_top = SDL_max(0, r - n / 3);
    dirty = 1;
}

static void jump(int node)   /* a borrowed ~ node to its full definition */
{
    for (int i = 0; i < tree.nn; i++)
        if (i != node && tree.n[i].prefix != '~' && !strcasecmp(tree.n[i].label, tree.n[node].label)) { show_node(i); return; }
    snprintf(notice, sizeof notice, "No full definition of \"%s\" in this tree", tree.n[node].label);
}

static bool matches(int i)
{
    if (!find_text[0]) return false;
    if (strcasestr(tree.n[i].label, find_text) || strcasestr(tree.n[i].note, find_text)) return true;
    for (int k = 0; k < tree.n[i].ntag; k++) if (strcasestr(tree.n[i].tag[k].k, find_text) || strcasestr(tree.n[i].tag[k].v, find_text)) return true;
    return false;
}

static void find_next(int from)   /* the next match after from, in the file's order, wrapping */
{
    for (int k = 1; k <= tree.nn; k++) {
        int i = (from + k) % tree.nn;
        if (matches(i)) { show_node(i); return; }
    }
}

static void open_all(bool open)
{
    for (int i = 0; i < tree.nn; i++) opened[i] = open && tree.n[i].nkid;
    depth_on = 0;
    build_rows();
    if (!open && tree.nn) { while (tree.n[tree_cursor].parent >= 0) tree_cursor = tree.n[tree_cursor].parent; tree_top = 0; }
    dirty = 1;
}

static void open_depth(int depth)   /* LN: the first N layers open, everything below closed */
{
    if (!tree.nn) return;
    for (int i = 0; i < tree.nn; i++) opened[i] = tree.n[i].nkid && tree.n[i].tdepth < depth - 1;
    while (tree.n[tree_cursor].tdepth >= depth) tree_cursor = tree.n[tree_cursor].parent;
    depth_on = depth;
    show_node(tree_cursor);
}

static void toggle(int node, bool open)   /* by hand: a depth button's view no longer stands */
{
    if (!tree.n[node].nkid || opened[node] == open) return;
    opened[node] = open;
    depth_on = 0;
    build_rows();
}

/* Name: A-Z, then Z-A, then A-Z again; Size: most under first, then fewest. Siblings only; what is open and
   selected stays. y returns the file's order. */
static void sort_by(int name_or_size)
{
    tree_sort = name_or_size == 0 ? (tree_sort == 1 ? 2 : 1) : (tree_sort == 3 ? 4 : 3);
    show_node(tree_cursor);
}

static bool read_tree(void)
{
    struct stat st;
    if (stat(tree_files[tree_sel].path, &st)) { snprintf(notice, sizeof notice, "%s is missing", tree_files[tree_sel].path); return false; }
    Tree fresh = {0};
    if (tree_load(&fresh, tree_files[tree_sel].path, NULL, NULL)) {
        tree_free(&fresh);
        snprintf(notice, sizeof notice, "%s could not be read whole (too deep, or out of memory)", tree_files[tree_sel].path);
        return false;
    }
    tree_free(&tree);
    tree = fresh;
    tree_time = st.st_mtim;
    free(opened); free(rows); free(under);
    opened = calloc((size_t)(tree.nn ? tree.nn : 1), sizeof *opened);
    rows = malloc(sizeof(int) * (size_t)(tree.nn ? tree.nn : 1));
    under = calloc((size_t)(tree.nn ? tree.nn : 1), sizeof *under);
    if (!opened || !rows || !under) { snprintf(notice, sizeof notice, "Out of memory"); return false; }
    for (int i = tree.nn - 1; i >= 0; i--) for (int k = 0; k < tree.n[i].nkid; k++) under[i] += 1 + under[tree.n[i].kid[k]];
    build_rows();
    tree_cursor = SDL_min(tree_cursor, SDL_max(0, tree.nn - 1));
    return true;
}

static void close_tree(void)
{
    tree_sel = -1; finding = false; find_text[0] = 0;
    tree_free(&tree); row_count = 0;
    SDL_StopTextInput(win);
}

static void open_tree(int i)
{
    if (i < 0 || i >= tree_file_count) return;
    db_sel = -1;
    clear_tables();
    tree_sel = i; tree_cursor = 0; tree_top = 0; finding = false; find_text[0] = 0;
    tree_sort = 0; depth_on = 0;
    notice[0] = 0;
    read_tree();
    dirty = 1;
}

static int compare_names(const void *a, const void *b) { return strcasecmp(((const TreeFile *)a)->name, ((const TreeFile *)b)->name); }

static void add_tree_file(const char *path)
{
    TreeFile *more = realloc(tree_files, (size_t)(tree_file_count + 1) * sizeof *more);
    if (!more) return;
    tree_files = more;
    const char *slash = strrchr(path, '/');
    tree_files[tree_file_count++] = (TreeFile){strdup(path), strdup(slash ? slash + 1 : path)};
}

/* The trees list, re-read each second: a line names a .tree file or a folder of them. */
static void load_trees(void)
{
    char *selected = tree_sel >= 0 ? strdup(tree_files[tree_sel].path) : NULL;
    for (int i = 0; i < tree_file_count; i++) { free(tree_files[i].path); free(tree_files[i].name); }
    free(tree_files); tree_files = NULL; tree_file_count = 0;
    FILE *f = fopen(trees_config, "r");
    char line[2048];
    const char *home = getenv("HOME");
    while (f && fgets(line, sizeof line, f)) {
        char *p = line, *hash = strchr(p, '#');
        if (hash) *hash = 0;
        while (*p == ' ' || *p == '\t') p++;
        size_t n = strlen(p);
        while (n && (p[n-1] == '\n' || p[n-1] == '\r' || p[n-1] == ' ' || p[n-1] == '\t')) p[--n] = 0;
        if (!n) continue;
        char path[2048];
        if (p[0] == '~' && p[1] == '/' && home) snprintf(path, sizeof path, "%s%s", home, p + 1);
        else snprintf(path, sizeof path, "%s", p);
        struct stat st;
        if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
            int first = tree_file_count, count;
            char **names = SDL_GlobDirectory(path, "*.tree", 0, &count);
            for (int k = 0; names && k < count; k++) {
                char full[4096];
                snprintf(full, sizeof full, "%s/%s", path, names[k]);
                bool seen = false;
                for (int j = 0; j < tree_file_count; j++) seen = seen || !strcmp(tree_files[j].path, full);
                if (!seen) add_tree_file(full);
            }
            SDL_free(names);
            if (tree_file_count > first) qsort(tree_files + first, (size_t)(tree_file_count - first), sizeof *tree_files, compare_names);
        } else if (!stat(path, &st)) {
            bool seen = false;
            for (int j = 0; j < tree_file_count; j++) seen = seen || !strcmp(tree_files[j].path, path);
            if (!seen) add_tree_file(path);
        }
    }
    if (f) fclose(f);
    int keep = -1;
    for (int i = 0; selected && i < tree_file_count; i++) if (!strcmp(tree_files[i].path, selected)) keep = i;
    free(selected);
    if (tree_sel >= 0 && keep < 0) close_tree();
    else if (keep >= 0) {
        tree_sel = keep;
        struct stat st;
        if (!stat(tree_files[keep].path, &st) && (st.st_mtim.tv_sec != tree_time.tv_sec || st.st_mtim.tv_nsec != tree_time.tv_nsec)) {
            /* the file changed: read it again, keeping what was open. One that cannot be read now leaves the tree shown
               as it was, with its open state (opened stays valid). */
            int count = tree.nn;
            bool *was = count && opened ? malloc((size_t)count * sizeof *was) : NULL;
            if (was) memcpy(was, opened, (size_t)count * sizeof *was);
            if (read_tree() && was && count == tree.nn) { memcpy(opened, was, (size_t)count * sizeof *opened); build_rows(); }
            free(was);
            dirty = 1;
        }
    }
    if (tree_file_count != shown_trees) { shown_trees = tree_file_count; dirty = 1; }
}

/* Tree buttons: per-level order, expand all, collapse all, find. */
typedef struct { int what, level, x, y, w; } TreeHit;   /* what: 0 depth, 1 expand, 2 collapse, 3 find, 4 name, 5 size */
static TreeHit tree_hits[16];
static int tree_hit_count;

static int bar_y;   /* the row a button bar is drawing on */
static int bar_wrap(int x, int w)   /* narrow: a button that would run off the right edge starts the next row */
{
    if (!narrow() || x + w <= out_w || x <= side_width() + cw) return x;
    bar_y += row_height() + lh / 4;
    bar_rows++;
    return side_width() + cw;
}

static int tree_button(int x, int y, const char *label, bool on, int what, int level)
{
    int w = ((int)utf8_cells(label) + 2) * cw, h = row_height();
    x = bar_wrap(x, w); y = bar_y;
    fill_round(on ? G_HOVER : inside(mouse_x, mouse_y, x, y, w, h) && !info ? G_HOVER : G_SURFACE, x, y, w, h, lh / 3);
    if (on) fill(G_FOCUS, (float)(x + cw / 2), (float)(y + h - 2), (float)(w - cw), 2);
    draw_str(label, on ? G_TEXT : G_SECONDARY, x + cw, y + (h - lh) / 2);
    if (tree_hit_count < 16) tree_hits[tree_hit_count++] = (TreeHit){what, level, x, y, w};
    return x + w + cw / 2;
}

static void draw_tree_bar(void)
{
    int y = sort_top(), x = side_width() + cw, depth = 0;
    tree_hit_count = 0; bar_y = y; bar_rows = 1;
    for (int i = 0; i < tree.nn; i++) depth = SDL_max(depth, tree.n[i].tdepth + 1);
    for (int l = 0; l < depth && l < 6; l++) {
        char label[8];
        snprintf(label, sizeof label, "L%d", l + 1);
        x = tree_button(x, y, label, depth_on == l + 1, 0, l + 1);
    }
    x = tree_button(x, y, "Expand all", false, 1, 0);
    x = tree_button(x, y, "Collapse all", false, 2, 0);
    x = tree_button(x + cw, y, tree_sort == 2 ? "Name Z-A" : "Name A-Z", tree_sort == 1 || tree_sort == 2, 4, 0);
    x = tree_button(x, y, tree_sort == 4 ? "Size fewest" : "Size most", tree_sort >= 3, 5, 0);
    char find[180];
    int found = 0;
    for (int i = 0; i < tree.nn; i++) found += matches(i);
    if (finding || find_text[0]) snprintf(find, sizeof find, "FIND %s%s  %d", find_text, finding ? "_" : "", found);
    else snprintf(find, sizeof find, "Find  /");
    tree_button(x + cw, y, find, finding, 3, 0);
}

static void draw_tree(void)
{
    int side = side_width(), rh = row_height(), y0 = header_top(), n = visible_rows() + 1;
    if (!tree.nn) { draw_str(tree_sel >= 0 ? "Empty tree" : "", G_SECONDARY, side + 2 * cw, y0); return; }
    tree_top = SDL_clamp(tree_top, 0, SDL_max(0, row_count - n + 1));
    for (int r = tree_top, i = 0; r < row_count && i < n; r++, i++) {
        const TreeNode *t = &tree.n[rows[r]];
        int y = y0 + i * rh, x = side + cw + t->tdepth * 2 * cw, ty = y + (rh - lh) / 2;
        if (rows[r] == tree_cursor) fill(G_HOVER, (float)side, (float)y, (float)(out_w - side), (float)rh);
        else if (matches(rows[r])) fill(G_SURFACE, (float)side, (float)y, (float)(out_w - side), (float)rh);
        for (int d = 0; d < t->tdepth; d++)   /* the outline drawn as it is built: a structure line under each parent (GUI 4 rule 12) */
            fill(G_STRUCTURE, (float)(side + cw + d * 2 * cw + cw / 2), (float)y, 1, (float)rh);
        if (t->nkid) draw_str(opened[rows[r]] ? "-" : "+", G_SECONDARY, x, ty);
        x += 2 * cw;
        if (t->prefix == '~') { draw_str("~", G_LINK, x, ty); x += 2 * cw; }
        int room = (out_w - x) / cw - 1;
        draw_fit(t->label, t->prefix == '~' ? G_LINK : G_TEXT, x, ty, room);
        x += ((int)SDL_min(utf8_cells(t->label), (size_t)SDL_max(room, 0)) + 2) * cw;
        if (t->desc[0] && x < out_w - 4 * cw) {
            room = (out_w - x) / cw - 1;
            draw_fit(t->desc, G_BOUNDARY, x, ty, room);
            x += ((int)SDL_min(utf8_cells(t->desc), (size_t)SDL_max(room, 0)) + 2) * cw;
        }
        for (int k = 0; k < t->ntag && x < out_w - 6 * cw; k++) {   /* @tags as chips */
            char chip[160];
            snprintf(chip, sizeof chip, "@%s%s%s", t->tag[k].k, t->tag[k].v[0] ? " " : "", t->tag[k].v);
            int w = (SDL_min((int)utf8_cells(chip), 24) + 2) * cw;
            fill_round(G_SURFACE, x, y + rh / 8, w, rh - rh / 4, lh / 3);
            draw_fit(chip, G_SECONDARY, x + cw, ty, 24);
            x += w + cw / 2;
        }
    }
}

static int tree_row_at(float y)
{
    if (y < header_top()) return -1;
    int r = tree_top + (int)((y - header_top()) / row_height());
    return r < row_count ? r : -1;
}

static void tree_click(float x, float y)
{
    for (int i = 0; i < tree_hit_count; i++)
        if (inside(x, y, tree_hits[i].x, tree_hits[i].y, tree_hits[i].w, row_height())) {
            int what = tree_hits[i].what;
            if (what == 0) open_depth(tree_hits[i].level);
            else if (what == 1 || what == 2) open_all(what == 1);
            else if (what >= 4) sort_by(what - 4);
            else { finding = !finding; if (finding) SDL_StartTextInput(win); else SDL_StopTextInput(win); }
            return;
        }
    int r = tree_row_at(y);
    if (r < 0) return;
    int node = rows[r];
    const TreeNode *t = &tree.n[node];
    int marker = side_width() + cw + t->tdepth * 2 * cw;
    tree_cursor = node;
    if (t->prefix == '~' && x >= marker + 2 * cw) jump(node);
    else toggle(node, !opened[node]);
    dirty = 1;
}

static void tree_move(int by)
{
    int r = row_of(tree_cursor);
    if (r < 0 || !row_count) return;
    r = SDL_clamp(r + by, 0, row_count - 1);
    tree_cursor = rows[r];
    int n = visible_rows();
    if (r < tree_top) tree_top = r; else if (r >= tree_top + n) tree_top = r - n + 1;
}

static bool tree_key(const SDL_KeyboardEvent *e)   /* true when the key was the tree's */
{
    if (tree_sel < 0 || !tree.nn) return false;
    if (finding) {
        if (e->key == SDLK_RETURN || e->key == SDLK_KP_ENTER) find_next(tree_cursor);
        else if (e->key == SDLK_BACKSPACE) { size_t n = strlen(find_text); while (n && (find_text[n-1] & 0xc0) == 0x80) n--; if (n) find_text[n-1] = 0; }
        else return e->key != SDLK_ESCAPE && e->key != SDLK_F1 && e->key != SDLK_F12;   /* typed text arrives as text input */
        return true;
    }
    const TreeNode *t = &tree.n[tree_cursor];
    switch (e->key) {
    case SDLK_UP: tree_move(-1); return true;
    case SDLK_DOWN: tree_move(1); return true;
    case SDLK_PAGEUP: tree_move(-visible_rows()); return true;
    case SDLK_PAGEDOWN: tree_move(visible_rows()); return true;
    case SDLK_HOME: tree_move(-row_count); return true;
    case SDLK_END: tree_move(row_count); return true;
    case SDLK_RIGHT: if (t->nkid && !opened[tree_cursor]) toggle(tree_cursor, true); else tree_move(1); return true;
    case SDLK_LEFT:
        if (t->nkid && opened[tree_cursor]) toggle(tree_cursor, false);
        else if (t->parent >= 0) show_node(t->parent);
        return true;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        if (t->prefix == '~') jump(tree_cursor); else toggle(tree_cursor, !opened[tree_cursor]);
        return true;
    case SDLK_E: if (!e->repeat) open_all(true); return true;
    case SDLK_C: if (!e->repeat) open_all(false); return true;
    case SDLK_SLASH: finding = true; SDL_StartTextInput(win); return true;
    case SDLK_N: if (!e->repeat) sort_by(0); return true;
    case SDLK_S: if (!e->repeat) sort_by(1); return true;
    case SDLK_Y: if (!e->repeat) { tree_sort = 0; find_text[0] = 0; build_rows(); notice[0] = 0; reset(); } return true;
    default:
        if (e->key >= SDLK_1 && e->key <= SDLK_6 && !e->repeat) { open_depth((int)(e->key - SDLK_1) + 1); return true; }
        return false;
    }
}


/* ---- drawing ---- */
/* The narrow layout's toolbar, for a phone without a keyboard: Reset (y), Go to (Ctrl+G), Copy (Ctrl+C), each
   pressing its key through key(); while the go-to box is open it shows the box, above the phone's soft keyboard. */
typedef struct { SDL_Keycode key; SDL_Keymod mod; int x, w; } ToolHit;
static ToolHit tool_hits[3];
static int tool_hit_count;
static int toolbar_top(void) { return top_height() + lh / 4; }

static void draw_toolbar(void)
{
    static const struct { const char *label; SDL_Keycode key; SDL_Keymod mod; bool table; } buttons[] = {
        {"Reset", SDLK_Y, SDL_KMOD_NONE, false}, {"Go to", SDLK_G, SDL_KMOD_CTRL, true}, {"Copy", SDLK_C, SDL_KMOD_CTRL, true}};
    int y = toolbar_top(), h = row_height(), x = cw;
    tool_hit_count = 0;
    if (!narrow()) return;
    if (going) {
        char box[160];
        snprintf(box, sizeof box, "Go to: %s_", goto_text);
        fill_round(G_SURFACE, x, y, out_w - 2 * cw, h, lh / 3);
        fill(G_FOCUS, (float)(x + cw / 2), (float)(y + h - 2), (float)(out_w - 3 * cw), 2);
        draw_fit(box, G_TEXT, x + cw, y + (h - lh) / 2, out_w / cw - 4);
        return;
    }
    for (int i = 0; i < 3; i++) {
        if (buttons[i].table && (tree_sel >= 0 || !page)) continue;
        int w = ((int)utf8_cells(buttons[i].label) + 2) * cw;
        fill_round(G_SURFACE, x, y, w, h, lh / 3);
        draw_str(buttons[i].label, G_SECONDARY, x + cw, y + (h - lh) / 2);
        tool_hits[tool_hit_count++] = (ToolHit){buttons[i].key, buttons[i].mod, x, w};
        x += w + cw;
    }
}

static void draw_tabs(void)
{
    int top_h = top_height(), x;
    fill(G_RECESSED, 0, 0, (float)out_w, (float)top_h);
    fill(G_SEP, 0, (float)(top_h - 1), (float)out_w, 1);
    int right = out_w - 10 * cw, text_y = (top_h - lh) / 2;
    x = tabs_left();
    if (narrow()) {   /* the folded sidebar's button */
        fill_round(sidebar ? G_HOVER : G_SURFACE, cw / 2, lh / 4, 3 * cw, top_h - lh / 2, lh / 3);
        draw_str("≡", sidebar ? G_TEXT : G_SECONDARY, cw / 2 + cw, text_y);
    }
    bool more = false;
    for (int i = tab_first; i < table_count; i++) {
        int w = (SDL_min((int)utf8_cells(tab_label(i)), 24) + 2) * cw;
        if (x + w > right - 4 * cw) { more = true; break; }
        if (i == table_sel) {
            fill_round(G_SURFACE, x, lh / 4, w, top_h - lh / 2, lh / 3);
            fill(G_FOCUS, (float)(x + cw / 2), (float)(top_h - lh / 4 - 2), (float)(w - cw), 2);
        } else if (inside(mouse_x, mouse_y, x, 0, w, top_h) && !info) fill_round(G_HOVER, x, lh / 4, w, top_h - lh / 2, lh / 3);
        draw_fit(tab_label(i), i == table_sel ? G_TEXT : G_SECONDARY, x + cw, text_y, 24);
        x += w + cw / 2;
    }
    if (tree_sel >= 0) {
        int w = (SDL_min((int)utf8_cells(tree_files[tree_sel].name), 40) + 2) * cw;
        fill_round(G_SURFACE, x, lh / 4, w, top_h - lh / 2, lh / 3);
        fill(G_FOCUS, (float)(x + cw / 2), (float)(top_h - lh / 4 - 2), (float)(w - cw), 2);
        draw_fit(tree_files[tree_sel].name, G_TEXT, x + cw, text_y, 40);
    }
    if (tab_first > 0 || more) draw_str(tab_first > 0 ? (more ? "< >" : "<") : "  >", G_BOUNDARY, right - 4 * cw, text_y);
    draw_str("F12 info", info ? G_TEXT : G_BOUNDARY, right + cw, text_y);
}

static int tab_at(float mx)
{
    int x = tabs_left(), right = out_w - 10 * cw;
    for (int i = tab_first; i < table_count; i++) {
        int w = (SDL_min((int)utf8_cells(tab_label(i)), 24) + 2) * cw;
        if (x + w > right - 4 * cw) break;
        if (mx >= x && mx < x + w) return i;
        x += w + cw / 2;
    }
    return -1;
}

/* Sort buttons: [kind: column] [order]; their boxes for clicks. */
typedef struct { int kind, x, y, w, part; } Hit;   /* part 0 column, 1 order */
static Hit hits[2 * KINDS];
static int hit_count;

static void draw_sorts(void)
{
    int side = side_width(), y = sort_top(), h = row_height(), x = side + cw;
    hit_count = 0; bar_y = y; bar_rows = 1;
    if (!page) return;
    for (int k = 0; k < KINDS; k++) {
        if (sort_col[k] < 0) continue;
        char label[96];
        snprintf(label, sizeof label, "%s: %s", kind_name[k], page->cols[sort_col[k]]);
        int w1 = (SDL_min((int)utf8_cells(label), 30) + 2) * cw;
        bool active = sort_kind == k;
        const char *order = kind_order[k][active ? sort_down[k] : 0];
        int w2 = ((int)utf8_cells(order) + 2) * cw;
        x = bar_wrap(x, w1 + cw / 4 + w2); y = bar_y;
        fill_round(inside(mouse_x, mouse_y, x, y, w1, h) && !info ? G_HOVER : G_SURFACE, x, y, w1, h, lh / 3);
        draw_fit(label, G_SECONDARY, x + cw, y + (h - lh) / 2, 30);
        hits[hit_count++] = (Hit){k, x, y, w1, 0};
        x += w1 + cw / 4;
        fill_round(active ? G_HOVER : inside(mouse_x, mouse_y, x, y, w2, h) && !info ? G_HOVER : G_SURFACE, x, y, w2, h, lh / 3);
        if (active) fill(G_FOCUS, (float)(x + cw / 2), (float)(y + h - 2), (float)(w2 - cw), 2);
        draw_str(order, active ? G_TEXT : G_SECONDARY, x + cw, y + (h - lh) / 2);
        hits[hit_count++] = (Hit){k, x, y, w2, 1};
        x += w2 + 2 * cw;
    }
}

/* a number column's values sit at its right edge (GUI 4 rule 13, the CLI table reference); the rest at its left */
static int right_pad(const char *s, int c)
{
    const int n = (int)utf8_cells(s);
    return kinds[c] == NUMBER && n < widths[c] ? (widths[c] - n) * cw : 0;
}

static void draw_rows(void)
{
    int side = side_width(), rh = row_height(), ht = header_top();
    if (!page || !col_count) {
        const char *empty = loading ? "Loading…" : db_sel < 0 ? "No database selected" : table_count ? "" : "No tables";
        draw_str(empty, G_SECONDARY, side + 2 * cw, ht);
        return;
    }
    /* GUI 4: the CLI table reference's form on the ground: the column names (labels), one thin rule under them, thin
       column rules, no bands; numbers right-aligned in their columns (rule 13) */
    fill(G_SEP, (float)side, (float)(ht + rh - 1), (float)(out_w - side), 1);
    int n = visible_rows();
    for (int c = left_col, x = side + cw; c < col_count && x < out_w; c++) {
        draw_fit(page->cols[c], G_SECONDARY, x + right_pad(page->cols[c], c), ht + (rh - lh) / 2, widths[c]);
        x += (widths[c] + 1) * cw;
        fill(G_SEP, (float)(x - cw / 2), (float)ht, 1, (float)(rh + n * rh));
    }
    for (int i = 0; i < n; i++) {
        long long row = top + i;
        if (total >= 0 && row >= total) break;
        int y = list_top() + i * rh;
        long long at = row - page->offset;
        bool have = at >= 0 && at < page->rows;
        for (int c = left_col, x = side + cw; c < col_count && x < out_w; c++) {
            if (selecting && row >= SDL_min(anchor_row, cursor_row) && row <= SDL_max(anchor_row, cursor_row) &&
                c >= SDL_min(anchor_col, cursor_col) && c <= SDL_max(anchor_col, cursor_col)) {
                float l = (float)(x - cw / 2), w = (float)((widths[c] + 1) * cw);
                fill(G_HOVER, l, (float)y, w, (float)rh);
                if (row == cursor_row && c == cursor_col) {   /* the cursor cell: a focus frame */
                    fill(G_FOCUS, l, (float)y, w, 2); fill(G_FOCUS, l, (float)(y + rh - 2), w, 2);
                    fill(G_FOCUS, l, (float)y, 2, (float)rh); fill(G_FOCUS, l + w - 2, (float)y, 2, (float)rh);
                }
            }
            const char *v = have ? page->cells[(size_t)at * (size_t)col_count + (size_t)c] : "…";
            if (!v) draw_str("—", G_BOUNDARY, x + right_pad("—", c), y + (rh - lh) / 2);   /* a missing value, not an empty one */
            else draw_fit(v, have ? G_TEXT : G_BOUNDARY, x + right_pad(v, c), y + (rh - lh) / 2, widths[c]);
            x += (widths[c] + 1) * cw;
        }
    }
    if (total > n) {   /* the scroll position */
        float span = (float)(out_h - footer_height() - list_top());
        float bar = SDL_max((float)lh, span * (float)n / (float)total);
        float y = list_top() + (span - bar) * (float)top / (float)SDL_max(1, total - n);
        fill(G_BOUNDARY, (float)(out_w - cw / 3), y, (float)(cw / 4), bar);
    }
}

static void draw_side(void)
{
    int side = panel_width(), top_h = top_height(), rh = lh + lh / 2;
    if (!side) return;
    fill(G_RECESSED, 0, (float)top_h, (float)side, (float)(out_h - top_h));
    fill(G_SEP, (float)(side - 1), (float)top_h, 1, (float)(out_h - top_h));
    draw_str("Databases", G_HEADING, cw, top_h + lh / 4);
    for (int i = 0; i < db_count; i++) {
        int y = top_h + lh + lh / 4 + i * rh;
        if (i == db_sel) fill_round(G_HOVER, cw / 2, y, side - cw, rh, lh / 3);
        else if (inside(mouse_x, mouse_y, 0, y, side - 2, rh) && !info) fill_round(G_SURFACE, cw / 2, y, side - cw, rh, lh / 3);
        draw_fit(dbs[i].name, dbs[i].missing ? G_BOUNDARY : i == db_sel ? G_TEXT : G_SECONDARY, cw + cw / 2, y + (rh - lh) / 2,
                 side / cw - (dbs[i].missing ? 13 : 3));
        if (dbs[i].missing) draw_str("▲ missing", G_WARNING, side - 11 * cw, y + (rh - lh) / 2);   /* GUI 4 rule 14's lamp */
    }
    draw_str("Trees", G_HEADING, cw, trees_top());
    for (int i = 0; i < tree_file_count; i++) {
        int y = trees_top() + lh + i * rh;
        if (i == tree_sel) fill_round(G_HOVER, cw / 2, y, side - cw, rh, lh / 3);
        else if (inside(mouse_x, mouse_y, 0, y, side - 2, rh) && !info) fill_round(G_SURFACE, cw / 2, y, side - cw, rh, lh / 3);
        draw_fit(tree_files[i].name, i == tree_sel ? G_TEXT : G_SECONDARY, cw + cw / 2, y + (rh - lh) / 2, side / cw - 3);
    }
}

static void draw_footer(void)
{
    int side = side_width(), foot = out_h - footer_height(), y = foot + (footer_height() - lh) / 2;
    fill(G_BG, (float)side, (float)foot, (float)(out_w - side), (float)footer_height());
    fill(G_SEP, (float)side, (float)foot, (float)(out_w - side), 1);
    char status[1300];
    if (going) snprintf(status, sizeof status, "Go to: %s_   a row number, a column name, or both; Enter goes, Esc closes", goto_text);
    else if (notice[0]) snprintf(status, sizeof status, "%s", notice);
    else if (selecting && page && tree_sel < 0) selection_status(status, sizeof status);
    else if (tree_sel >= 0) {
        static const char *const order[5] = {"file order", "name A-Z", "name Z-A", "most under first", "fewest under first"};
        snprintf(status, sizeof status, "%d nodes   %d shown   %s   read only   %s", tree.nn, row_count, order[tree_sort],
                 tree_files[tree_sel].path);
    } else if (page && total >= 0) {
        char order[128] = "own order";
        if (sort_kind >= 0) snprintf(order, sizeof order, "by %s, %s", page->cols[sort_col[sort_kind]], kind_order[sort_kind][sort_down[sort_kind]]);
        snprintf(status, sizeof status, "%lld rows   %lld-%lld shown   %s   read only", total, total ? top + 1 : 0,
                 SDL_min(total, top + visible_rows()), order);
    } else snprintf(status, sizeof status, "%s", loading ? "Loading…" : "");
    draw_fit(status, notice[0] ? G_WARNING : G_SECONDARY, side + cw, y, (out_w - side) / cw - 16);
    draw_str("dbview " DBVIEW_VERSION, G_BOUNDARY, out_w - 14 * cw, y);
}

static void draw_info(void)
{
    static const char *const lines[] = {"dbview   " DBVIEW_VERSION "   read only", "",
        "Click a database, then a table tab",
        "T / D / N    Sort by text, date or number;",
        "             again reverses, again restores",
        "Click a sort button's name to use its next column",
        "Up Down PgUp PgDn Home End    Scroll rows",
        "Left Right / Shift+Wheel      Scroll columns",
        "Ctrl+Tab, Ctrl+Shift+Tab      Next, previous table",
        "Ctrl+Up / Ctrl+Down           Previous, next database",
        "Ctrl+B       Toggle sidebar  ·  y reset",
        "Click, drag, Shift+click, Shift+arrows: select cells",
        "Ctrl+A loaded rows · Ctrl+C copy as TSV · Ctrl+G go to",
        "Trees: Right/Left open, close · Enter jumps from ~",
        "1-6 open that many layers · E / C expand, collapse all",
        "N name A-Z, Z-A · S size: most, fewest under",
        "/ or Ctrl+F  Find; Enter next match, Esc leaves",
        "y            File or table order, top, sidebar back",
        "F1 / F12     Show or hide this panel",
        "Esc Esc      Close", "",
        "Settings, one path a line (trees: a file or a folder):"};
    int rows = (int)SDL_arraysize(lines) + 1, pad = 2 * cw;
    int w = SDL_min(out_w - 2 * cw, 56 * cw + 2 * pad), h = (rows + 1) * lh + 2 * pad, left = (out_w - w) / 2, t = top_height() + lh;
    fill_round(G_SEP, left - 1, t - 1, w + 2, h + 2, lh / 3);
    fill_round(G_ELEVATED, left, t, w, h, lh / 3);
    for (int i = 0; i < rows - 1; i++) draw_fit(lines[i], i ? G_SECONDARY : G_HEADING, left + pad, t + pad + i * lh, (w - 2 * pad) / cw);
    draw_fit(config, G_TEXT, left + pad, t + pad + (rows - 1) * lh, (w - 2 * pad) / cw);
    draw_fit(trees_config, G_TEXT, left + pad, t + pad + rows * lh, (w - 2 * pad) / cw);
}

static void render(void)
{
#ifdef __ANDROID__
    SDL_SetRenderViewport(ren, NULL);
#endif
    SDL_GetCurrentRenderOutputSize(ren, &out_w, &out_h);
    fill(G_BG, 0, 0, (float)out_w, (float)out_h);
#ifdef __ANDROID__
    SDL_Rect safe;   /* clear of the status bar, the camera cutout and the navigation bar */
    if (SDL_GetRenderSafeArea(ren, &safe) && safe.w > 0 && safe.h > 0) { SDL_SetRenderViewport(ren, &safe); out_w = safe.w; out_h = safe.h; }
#endif
    if (!narrow()) draw_side();
    if (tree_sel >= 0) { draw_tree_bar(); draw_tree(); }
    else { draw_sorts(); draw_rows(); }
    draw_footer();
    draw_toolbar();
    if (narrow()) draw_side();   /* over the rows */
    draw_tabs();
    if (info) draw_info();
    SDL_RenderPresent(ren);
}

/* ---- input ---- */
static void scroll_to(long long row)
{
    long long last = total >= 0 ? SDL_max(0, total - visible_rows()) : row;
    top = SDL_clamp(row, 0, last);
    if (page && (top < page->offset || top + visible_rows() > page->offset + page->rows) &&
        (total < 0 || page->offset + page->rows < total || top < page->offset)) {
        long long want = SDL_max(0, top - PAGE_ROWS / 4);
        if (want != asked_offset || !loading) ask_page(want, false);
    }
    dirty = 1;
}

static bool tab_shown(int i)
{
    for (float x = 0; x < out_w; x += cw / 2.f) if (tab_at(x) == i) return true;
    return false;
}

static void step_table(int by)
{
    if (!table_count) return;
    int next = (table_sel + by + table_count) % table_count;
    if (next < tab_first) tab_first = next;
    while (tab_first < next && !tab_shown(next)) tab_first++;
    open_table(next);
}

/* ---- cells: select, copy, go to, summarise (read only) ---- */
static const char *cell_of(long long row, int col, bool *have)   /* *have: the row is loaded */
{
    long long at = row - page->offset;
    *have = at >= 0 && at < page->rows && col >= 0 && col < col_count;
    return *have ? page->cells[(size_t)at * (size_t)col_count + (size_t)col] : NULL;
}

static long long row_at(float y)
{
    if (y < list_top() || y >= out_h - footer_height()) return -1;
    long long row = top + (long long)((y - list_top()) / row_height());
    return total >= 0 && row >= total ? -1 : row;
}

static int col_at(float x)
{
    for (int c = left_col, cx = side_width() + cw; c < col_count && cx < out_w; c++) {
        int w = (widths[c] + 1) * cw;
        if (x >= cx - cw / 2 && x < cx - cw / 2 + w) return c;
        cx += w;
    }
    return -1;
}

static void select_to(long long row, int col, bool extend)
{
    if (!extend || !selecting) { anchor_row = row; anchor_col = col; }
    cursor_row = row; cursor_col = col; selecting = true; notice[0] = 0;
    dirty = 1;
}

static void show_cursor(void)   /* the cursor cell scrolled into view */
{
    int n = visible_rows();
    if (cursor_row < top) scroll_to(cursor_row);
    else if (cursor_row >= top + n) scroll_to(cursor_row - n + 1);
    if (cursor_col < left_col) left_col = cursor_col;
    while (cursor_col > left_col && col_at((float)(out_w - cw)) >= 0 && col_at((float)(out_w - cw)) < cursor_col) left_col++;
}

static void extend_by(long long dr, int dc)
{
    if (!selecting) select_to(top, left_col, false);
    long long last = total >= 0 ? total - 1 : cursor_row + dr;
    select_to(SDL_clamp(cursor_row + dr, 0, SDL_max(0, last)), SDL_clamp(cursor_col + dc, 0, col_count - 1), true);
    show_cursor();
}

static void select_loaded(void)   /* Ctrl+A: every loaded row, every column */
{
    if (!page->rows) return;
    anchor_row = page->offset; anchor_col = 0;
    cursor_row = page->offset + page->rows - 1; cursor_col = col_count - 1;
    selecting = true; notice[0] = 0;
}

static bool numeric(const char *v, double *x)
{
    if (!v) return false;
    while (*v == ' ') v++;
    char *end;
    *x = strtod(v, &end);
    while (*end == ' ') end++;
    return end != v && !*end && isfinite(*x);
}

static void selection_status(char *out, size_t size)   /* computed when shown, never stored */
{
    long long r0 = SDL_min(anchor_row, cursor_row), r1 = SDL_max(anchor_row, cursor_row), outside = 0;
    int c0 = SDL_min(anchor_col, cursor_col), c1 = SDL_max(anchor_col, cursor_col);
    mk_welford w;
    mk_welford_init(&w);
    for (long long r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            bool have;
            double x;
            if (numeric(cell_of(r, c, &have), &x)) mk_welford_add(&w, x);
            if (!have) outside++;
        }
    int at = snprintf(out, size, "%lld x %d cells", r1 - r0 + 1, c1 - c0 + 1);
    if (w.n) at += snprintf(out + at, size - (size_t)at, "   numbers %ld   sum %.10g   mean %.10g   min %.10g   max %.10g",
                            w.n, w.mean * (double)w.n, w.mean, w.min, w.max);
    else at += snprintf(out + at, size - (size_t)at, "   no numbers");
    if (outside) snprintf(out + at, size - (size_t)at, "   (%lld not loaded: not counted)", outside);
}

static bool put(char **buf, size_t *len, size_t *room, const char *s, size_t n)
{
    if (*len + n + 1 > *room) {
        size_t more = SDL_max(2 * *room, *len + n + 1024);
        char *grown = realloc(*buf, more);
        if (!grown) return false;
        *buf = grown; *room = more;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = 0;
    return true;
}

static void copy_cells(void)   /* Ctrl+C: the loaded part of the selection as TSV, a field with a tab, a line break or a quote quoted */
{
    if (!selecting) { snprintf(notice, sizeof notice, "Nothing selected: click or drag over cells first"); return; }
    long long r0 = SDL_min(anchor_row, cursor_row), r1 = SDL_max(anchor_row, cursor_row), rows = 0;
    int c0 = SDL_min(anchor_col, cursor_col), c1 = SDL_max(anchor_col, cursor_col);
    char *buf = NULL;
    size_t len = 0, room = 0;
    bool ok = true;
    for (long long r = r0; r <= r1 && ok; r++) {
        bool have;
        cell_of(r, c0, &have);
        if (!have) continue;
        for (int c = c0; c <= c1 && ok; c++) {
            const char *v = cell_of(r, c, &have);
            if (c > c0) ok = put(&buf, &len, &room, "\t", 1);
            if (!v) continue;   /* a missing value copies as an empty field */
            if (strpbrk(v, "\t\n\r\"")) {
                ok = ok && put(&buf, &len, &room, "\"", 1);
                for (const char *p = v; *p && ok; p++) ok = put(&buf, &len, &room, *p == '"' ? "\"\"" : p, *p == '"' ? 2 : 1);
                ok = ok && put(&buf, &len, &room, "\"", 1);
            } else ok = put(&buf, &len, &room, v, strlen(v));
        }
        ok = ok && put(&buf, &len, &room, "\n", 1);
        rows++;
    }
    if (ok && buf && SDL_SetClipboardText(buf))
        snprintf(notice, sizeof notice, "Copied %lld rows x %d columns as TSV%s", rows, c1 - c0 + 1, rows < r1 - r0 + 1 ? " (the loaded rows only)" : "");
    else snprintf(notice, sizeof notice, "Could not copy: %s", ok ? SDL_GetError() : "out of memory");
    free(buf);
}

static void go_to(void)   /* the go-to box: "120", "price", "120 price" or "price 120" */
{
    long long row = -1;
    int col = -1;
    char text[96], *save = NULL;
    snprintf(text, sizeof text, "%s", goto_text);
    for (char *t = strtok_r(text, " ,\t", &save); t; t = strtok_r(NULL, " ,\t", &save)) {
        char *end;
        long long r = strtoll(t, &end, 10);
        if (!*end && r >= 1) { row = r - 1; continue; }
        for (int c = 0; c < col_count && col < 0; c++) if (!strcasecmp(page->cols[c], t)) col = c;
        for (int c = 0; c < col_count && col < 0; c++) if (!strncasecmp(page->cols[c], t, strlen(t))) col = c;
        if (col < 0) { snprintf(notice, sizeof notice, "No column \"%s\"", t); going = false; SDL_StopTextInput(win); return; }
    }
    going = false;
    SDL_StopTextInput(win);
    if (row < 0 && col < 0) return;
    if (total >= 0 && row >= total) row = total - 1;
    select_to(row >= 0 ? row : selecting ? cursor_row : top, col >= 0 ? col : selecting ? cursor_col : left_col, false);
    show_cursor();
    if (col >= 0) left_col = col;
}

static void key(const SDL_KeyboardEvent *e)
{
#ifdef __ANDROID__
    SDL_KeyboardEvent back;
    if (e->key == SDLK_AC_BACK) { back = *e; back.key = SDLK_ESCAPE; e = &back; }   /* the back button is Escape */
#endif
    if (e->key == SDLK_ESCAPE) {
        if (esc2_press(&escape_key, SDL_GetTicks(), e->repeat)) running = false;
        if (finding) { finding = false; SDL_StopTextInput(win); }
        if (going) { going = false; SDL_StopTextInput(win); }
        info = false;
        dirty = 1;
        return;
    }
    esc2_other(&escape_key);
    int n = visible_rows();
    bool ctrl = e->mod & SDL_KMOD_CTRL, shift = e->mod & SDL_KMOD_SHIFT;
    if (going) {   /* the go-to box has the keyboard; text arrives as text input */
        if (e->key == SDLK_RETURN || e->key == SDLK_KP_ENTER) go_to();
        else if (e->key == SDLK_BACKSPACE) { size_t k = strlen(goto_text); while (k && (goto_text[k-1] & 0xc0) == 0x80) k--; if (k) goto_text[k-1] = 0; }
        dirty = 1;
        return;
    }
    if (tree_sel < 0 && page && ctrl && !e->repeat && (e->key == SDLK_A || e->key == SDLK_C || e->key == SDLK_G)) {
        if (e->key == SDLK_A) select_loaded();
        else if (e->key == SDLK_C) copy_cells();
        else { going = true; goto_text[0] = 0; notice[0] = 0; SDL_StartTextInput(win); }
        dirty = 1;
        return;
    }
    if (tree_sel < 0 && page && shift && !ctrl) {
        long long dr = e->key == SDLK_UP ? -1 : e->key == SDLK_DOWN ? 1 : e->key == SDLK_PAGEUP ? -n : e->key == SDLK_PAGEDOWN ? n : 0;
        int dc = e->key == SDLK_LEFT ? -1 : e->key == SDLK_RIGHT ? 1 : 0;
        if (dr || dc) { extend_by(dr, dc); dirty = 1; return; }
    }
    if (e->key == SDLK_F1 || e->key == SDLK_F12) { if (!e->repeat) info = !info; }
    else if (ctrl && e->key == SDLK_TAB) step_table(e->mod & SDL_KMOD_SHIFT ? -1 : 1);
    else if (ctrl && e->key == SDLK_UP) { if (db_sel > 0) open_database(db_sel - 1); }
    else if (ctrl && e->key == SDLK_DOWN) { if (db_sel + 1 < db_count) open_database(db_sel + 1); }
    else if (ctrl && e->key == SDLK_B) { if (!e->repeat) sidebar = !sidebar; }
    else if (ctrl && e->key == SDLK_F && tree_sel >= 0) { finding = true; SDL_StartTextInput(win); }
    else if (!ctrl && tree_key(e)) {}
    else if (!ctrl) switch (e->key) {
        case SDLK_UP: scroll_to(top - 1); break;
        case SDLK_DOWN: scroll_to(top + 1); break;
        case SDLK_PAGEUP: scroll_to(top - n); break;
        case SDLK_PAGEDOWN: scroll_to(top + n); break;
        case SDLK_HOME: scroll_to(0); break;
        case SDLK_END: scroll_to(total >= 0 ? total : top); break;
        case SDLK_LEFT: if (left_col > 0) left_col--; break;
        case SDLK_RIGHT: if (left_col + 1 < col_count) left_col++; break;
        case SDLK_Y: if (!e->repeat) reset(); break;
        default:
            for (int k = 0; k < KINDS; k++) if (e->key == kind_key[k] && !e->repeat) press_sort(k);
        }
    dirty = 1;
}

static void click(float x, float y)
{
    int side = panel_width(), top_h = top_height(), rh = lh + lh / 2;
    if (y < top_h) {
        if (narrow() && x < tabs_left()) sidebar = !sidebar;
        else if (x >= out_w - 10 * cw) info = !info;
        else if (!info) { int t = tab_at(x); if (t >= 0) open_table(t); }
        return;
    }
    if (info) { info = false; return; }
    if (side && !narrow() && fabsf(x - side) < cw / 2.f) { dragging_divider = true; return; }
    if (x < side) {
        int i = (int)((y - top_h - lh - lh / 4) / rh);
        if (y >= top_h + lh + lh / 4 && i >= 0 && i < db_count) open_database(i);
        int t = (int)floorf((y - trees_top() - lh) / rh);
        if (y >= trees_top() + lh && t >= 0 && t < tree_file_count) open_tree(t);
        if (narrow() && ((y >= top_h + lh + lh / 4 && i >= 0 && i < db_count) || (y >= trees_top() + lh && t >= 0 && t < tree_file_count)))
            sidebar = false;   /* a choice closes the folded sidebar */
        return;
    }
    if (narrow() && sidebar) { sidebar = false; return; }   /* a tap beside the folded sidebar closes it */
    for (int i = 0; i < tool_hit_count; i++)
        if (inside(x, y, tool_hits[i].x, toolbar_top(), tool_hits[i].w, row_height())) {
            SDL_KeyboardEvent press = {.type = SDL_EVENT_KEY_DOWN, .key = tool_hits[i].key, .mod = tool_hits[i].mod};
            key(&press);
            return;
        }
    if (tree_sel >= 0) { tree_click(x, y); return; }
    for (int i = 0; i < hit_count; i++)
        if (inside(x, y, hits[i].x, hits[i].y, hits[i].w, row_height())) {
            if (hits[i].part) press_sort(hits[i].kind); else next_column(hits[i].kind);
            return;
        }
    long long row = row_at(y);
    int col = col_at(x);
    if (page && row >= 0 && col >= 0) {
        select_to(row, col, (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
        dragging_cells = true;
    }
}

#ifdef __ANDROID__
/* Touch: a tap clicks; one finger dragged over the rows selects cells, elsewhere it scrolls (the tab row sideways); a
   press held still for half a second extends the selection to it (Shift+click); two fingers scroll rows and columns. */
static struct { int fingers; bool moved, selecting; float x0, y0, carry_x, carry_y; Uint64 t0; } touch;

static bool over_rows(float x, float y) { return tree_sel < 0 && page && x >= side_width() && y >= list_top() && y < out_h - footer_height(); }

static void touch_scroll(float dx, float dy)   /* the content follows the finger */
{
    touch.carry_x += dx; touch.carry_y += dy;
    int rows = (int)(touch.carry_y / row_height()), cols = (int)(touch.carry_x / (4 * cw));
    touch.carry_y -= (float)(rows * row_height()); touch.carry_x -= (float)(cols * 4 * cw);
    if (touch.y0 < top_height()) tab_first = SDL_clamp(tab_first - cols, 0, SDL_max(0, table_count - 1));
    else if (narrow() && sidebar && touch.x0 < panel_width()) {}
    else if (tree_sel >= 0) tree_top = SDL_max(0, tree_top - rows);
    else {
        if (rows) scroll_to(top - rows);
        left_col = SDL_clamp(left_col - cols, 0, SDL_max(0, col_count - 1));
    }
    dirty = 1;
}

static void finger(const SDL_TouchFingerEvent *f)
{
    if (f->type == SDL_EVENT_FINGER_DOWN) {
        if (++touch.fingers == 1) {
            touch.x0 = f->x; touch.y0 = f->y; touch.t0 = SDL_GetTicks();
            touch.moved = touch.selecting = false; touch.carry_x = touch.carry_y = 0;
        } else touch.moved = true;   /* a second finger: not a tap */
        return;
    }
    if (f->type == SDL_EVENT_FINGER_MOTION) {
        if (touch.fingers >= 2) { touch_scroll(f->dx / (float)touch.fingers, f->dy / (float)touch.fingers); return; }
        if (!touch.moved && SDL_fabsf(f->x - touch.x0) + SDL_fabsf(f->y - touch.y0) < (float)cw) return;
        if (!touch.moved) {
            touch.moved = true;
            long long row = row_at(touch.y0);
            int col = col_at(touch.x0);
            if (over_rows(touch.x0, touch.y0) && row >= 0 && col >= 0) { touch.selecting = true; select_to(row, col, false); }
        }
        if (touch.selecting) {
            long long row = row_at(f->y);
            int col = col_at(f->x);
            if (row >= 0 && col >= 0) select_to(row, col, true);
        } else touch_scroll(f->dx, f->dy);
        return;
    }
    touch.fingers = SDL_max(0, touch.fingers - 1);   /* up or cancelled */
    if (touch.fingers || touch.moved || f->type != SDL_EVENT_FINGER_UP) return;
    long long row = row_at(touch.y0);
    int col = col_at(touch.x0);
    if (SDL_GetTicks() - touch.t0 >= 500 && over_rows(touch.x0, touch.y0) && row >= 0 && col >= 0) select_to(row, col, true);
    else click(touch.x0, touch.y0);
    dirty = 1;
}

static void android_setup(void)
{
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");      /* fingers are handled above, not as a mouse */
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");   /* the back button reaches key(), as Escape */
}
#endif

static void event(SDL_Event *e)
{
    if (result_event && e->type == result_event) { take_result(); return; }
    SDL_ConvertEventToRenderCoordinates(ren, e);
    switch (e->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: running = false; break;
    case SDL_EVENT_KEY_DOWN: key(&e->key); break;
#ifdef __ANDROID__
    case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED:
        finger(&e->tfinger); break;
#endif
    case SDL_EVENT_TEXT_INPUT:
        if (going) {
            size_t n = strlen(goto_text);
            snprintf(goto_text + n, sizeof goto_text - n, "%s", e->text.text);
            dirty = 1;
        } else if (finding && tree.nn) {
            size_t n = strlen(find_text);
            snprintf(find_text + n, sizeof find_text - n, "%s", e->text.text);
            if (!matches(tree_cursor)) find_next(tree_cursor);
            dirty = 1;
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: view_set_font(); dirty = 1; break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_FOCUS_GAINED:
        load_config(); load_trees(); dirty = 1; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: esc2_other(&escape_key); dragging_divider = false; break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: mouse_x = mouse_y = -1; dirty = 1; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e->button.button == SDL_BUTTON_LEFT) click(e->button.x, e->button.y); dirty = 1; break;
    case SDL_EVENT_MOUSE_BUTTON_UP: dragging_divider = false; dragging_cells = false; break;
    case SDL_EVENT_MOUSE_MOTION:
        if (dragging_divider) side_cells = SDL_clamp((int)roundf(e->motion.x / cw), 12, SDL_max(12, out_w / (2 * cw)));
        if (dragging_cells && page) {
            long long row = row_at(e->motion.y);
            int col = col_at(e->motion.x);
            if (row >= 0 && col >= 0) select_to(row, col, true);
        }
        mouse_x = e->motion.x; mouse_y = e->motion.y;
        dirty = 1;
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        float ticks = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y;
        if (e->wheel.mouse_y < top_height()) { tab_first = SDL_clamp(tab_first - (int)ticks, 0, SDL_max(0, table_count - 1)); dirty = 1; }
        else if (SDL_GetModState() & SDL_KMOD_SHIFT) { left_col = SDL_clamp(left_col - (int)ticks, 0, SDL_max(0, col_count - 1)); dirty = 1; }
        else if (tree_sel >= 0 && e->wheel.mouse_x >= side_width()) { tree_top = SDL_max(0, tree_top - 3 * (int)ticks); dirty = 1; }
        else if (e->wheel.mouse_x >= side_width()) scroll_to(top - 3 * (long long)ticks);
        break;
    }
    }
}

static void find_config(void)
{
#ifdef __ANDROID__   /* the app's own files folder, filled by its Java side */
    const char *files = SDL_GetAndroidInternalStoragePath();
    snprintf(config, sizeof config, "%s/dbview/databases", files ? files : ".");
    snprintf(trees_config, sizeof trees_config, "%s/dbview/trees", files ? files : ".");
#else
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (xdg && *xdg) snprintf(config, sizeof config, "%s/dbview/databases", xdg);
    else snprintf(config, sizeof config, "%s/.config/dbview/databases", home ? home : ".");
    snprintf(trees_config, sizeof trees_config, "%.*s/trees", (int)(strrchr(config, '/') - config), config);
#endif
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) { fprintf(stderr, "usage: dbview   (databases: $XDG_CONFIG_HOME/dbview/databases)\n"); return 2; }
    SDL_SetHint(SDL_HINT_APP_ID, "dbview");
#ifdef __ANDROID__
    android_setup();
#endif
    if (view_init("Databases", "dbview", DBVIEW_VERSION) < 0) return 1;
    SDL_SetWindowMinimumSize(win, 640, 360);
    find_config();
    load_config();
    load_trees();
    while (running) {
        if (dirty) { dirty = 0; render(); }
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 1000)) { load_config(); load_trees(); continue; }
        do { event(&e); } while (running && SDL_PollEvent(&e));
    }
    stop_worker();
    SDL_Quit();
    return 0;
}
