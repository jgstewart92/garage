#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

int schedule_serve(const char *file, const char *assets, int port, bool show, bool init_only);
void schedule_request_stop(void);
int schedule_install(bool quiet);

enum { TRAY_MESSAGE = WM_APP + 1, SERVER_EXIT, OPEN_GARAGE = 101, QUIT_GARAGE };
static struct {
    char *db, *web;
    int port, result;
    HWND window;
    HANDLE server;
    NOTIFYICONDATAW tray;
} app;

static char *utf8(const wchar_t *text)
{
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (!n) return NULL;
    char *s = malloc((size_t)n);
    if (!s || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, s, n, NULL, NULL)) {
        free(s); return NULL;
    }
    return s;
}

static wchar_t *join_path(const wchar_t *dir, const wchar_t *leaf)
{
    size_t a = wcslen(dir), b = wcslen(leaf);
    wchar_t *path = malloc((a + b + 2) * sizeof(*path));
    if (path) {
        memcpy(path, dir, a * sizeof(*path));
        path[a] = L'\\';
        memcpy(path + a + 1, leaf, (b + 1) * sizeof(*path));
    }
    return path;
}

static char *default_db(void)
{
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", NULL, 0);
    if (!n) return NULL;
    wchar_t *base = malloc(n * sizeof(*base));
    if (!base || !GetEnvironmentVariableW(L"LOCALAPPDATA", base, n)) { free(base); return NULL; }
    wchar_t *folder = join_path(base, L"Schedule");
    free(base);
    if (!folder) return NULL;
    if (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { free(folder); return NULL; }
    wchar_t *db = join_path(folder, L"garage.sqlite3");
    free(folder);
    char *path = db ? utf8(db) : NULL;
    free(db);
    return path;
}

static char *default_assets(void)
{
    wchar_t exe[32768];
    DWORD n = GetModuleFileNameW(NULL, exe, sizeof(exe) / sizeof(*exe));
    if (!n || n >= sizeof(exe) / sizeof(*exe)) return NULL;
    wchar_t *last = wcsrchr(exe, L'\\');
    if (!last) return NULL;
    *last = 0;
    wchar_t *dir = join_path(exe, L"web");
    char *path = dir ? utf8(dir) : NULL;
    free(dir);
    return path;
}

static void open_garage(void)
{
    wchar_t url[100];
    swprintf(url, 100, L"http://127.0.0.1:%d/", app.port);
    ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

static DWORD WINAPI server_worker(void *unused)
{
    (void)unused;
    app.result = schedule_serve(app.db, app.web, app.port, true, false);
    PostMessageW(app.window, SERVER_EXIT, 0, 0);
    return 0;
}

static LRESULT CALLBACK tray_window(HWND window, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case TRAY_MESSAGE:
        if (lparam == WM_LBUTTONUP || lparam == WM_LBUTTONDBLCLK) open_garage();
        if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
            POINT at; GetCursorPos(&at);
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING, OPEN_GARAGE, L"Open Schedule");
                AppendMenuW(menu, MF_STRING, QUIT_GARAGE, L"Exit Schedule");
                SetForegroundWindow(window);
                int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_RIGHTBUTTON,
                                         at.x, at.y, 0, window, NULL);
                DestroyMenu(menu);
                if (cmd) PostMessageW(window, WM_COMMAND, cmd, 0);
            }
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wparam) == OPEN_GARAGE) open_garage();
        if (LOWORD(wparam) == QUIT_GARAGE) schedule_request_stop();
        return 0;
    case WM_QUERYENDSESSION: schedule_request_stop(); return TRUE;
    case WM_CLOSE: schedule_request_stop(); return 0;
    case SERVER_EXIT:
        Shell_NotifyIconW(NIM_DELETE, &app.tray);
        DestroyWindow(window);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(window, msg, wparam, lparam);
    }
}

static int desktop(void)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = tray_window; wc.hInstance = instance; wc.lpszClassName = L"ScheduleGarageHost";
    if (!RegisterClassW(&wc)) return 1;
    app.window = CreateWindowExW(0, wc.lpszClassName, L"Schedule", 0,
                                  0, 0, 0, 0, NULL, NULL, instance, NULL);
    if (!app.window) return 1;
    app.tray.cbSize = sizeof(app.tray); app.tray.hWnd = app.window; app.tray.uID = 1;
    app.tray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE; app.tray.uCallbackMessage = TRAY_MESSAGE;
    app.tray.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wcscpy(app.tray.szTip, L"Schedule");
    if (!Shell_NotifyIconW(NIM_ADD, &app.tray)) {
        DestroyWindow(app.window);
        return 1;
    }
    app.server = CreateThread(NULL, 0, server_worker, NULL, 0, NULL);
    if (!app.server) { Shell_NotifyIconW(NIM_DELETE, &app.tray); DestroyWindow(app.window); return 1; }
    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    schedule_request_stop();
    WaitForSingleObject(app.server, INFINITE);
    CloseHandle(app.server);
    return app.result;
}

static BOOL WINAPI on_control(DWORD event)
{
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT || event == CTRL_CLOSE_EVENT) {
        schedule_request_stop();
        return TRUE;
    }
    return FALSE;
}

static int launch(void)
{
    int count;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 2;
    const wchar_t *dbarg = NULL, *webarg = NULL;
    bool init = false, headless = false, install = false;
    app.port = 48739;
    for (int i = 1; i < count; i++) {
        if (!wcscmp(args[i], L"--database") && i + 1 < count) dbarg = args[++i];
        else if (!wcscmp(args[i], L"--assets") && i + 1 < count) webarg = args[++i];
        else if (!wcscmp(args[i], L"--port") && i + 1 < count) {
            wchar_t *end; long p = wcstol(args[++i], &end, 10);
            if (end == args[i] || *end || p < 0 || p >= 65535) { LocalFree(args); return 2; }
            app.port = (int)p;
        } else if (!wcscmp(args[i], L"--init")) init = true;
        else if (!wcscmp(args[i], L"--install")) install = true;
        else if (!wcscmp(args[i], L"--no-open")) headless = true;
        else {
            bool help = !wcscmp(args[i], L"--help");
            fputs("Schedule.exe [--database FILE] [--assets DIR] [--port PORT] [--init] [--no-open]\nSchedule.exe --install [--no-open]\n", help ? stdout : stderr);
            LocalFree(args); return help ? 0 : 2;
        }
    }
    if (install) {
        bool compatible = !init && !webarg && !dbarg && app.port == 48739;
        LocalFree(args); return compatible ? schedule_install(headless) : 2;
    }
    if (!headless && !init && !app.port) { LocalFree(args); return 2; }
    app.db = dbarg ? utf8(dbarg) : default_db();
    app.web = webarg ? utf8(webarg) : default_assets();
    bool single = !dbarg && !init && !headless && app.port == 48739;
    LocalFree(args);
    if (!app.db || !app.web) return 1;
    HANDLE mutex = NULL;
    if (single) {
        mutex = CreateMutexW(NULL, FALSE, L"Local\\ScheduleGarageDesktopDefault");
        if (!mutex) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) { open_garage(); CloseHandle(mutex); return 0; }
    }
    SetConsoleCtrlHandler(on_control, TRUE);
    int rc = init || headless ? schedule_serve(app.db, app.web, app.port, false, init) : desktop();
    if (!init && !headless && rc) MessageBoxW(NULL,
        L"Schedule could not open its database, local port, or desktop menu. See the Windows instructions for command-line options.",
        L"Schedule", MB_OK | MB_ICONERROR);
    if (mutex) CloseHandle(mutex);
    free(app.db); free(app.web);
    return rc;
}

void schedule_entry(void) { ExitProcess((UINT)launch()); }
