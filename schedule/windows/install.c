#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "package.inc"

static wchar_t *append(const wchar_t *base, const wchar_t *name)
{
    size_t a = wcslen(base), b = wcslen(name);
    wchar_t *p = malloc((a+b+2)*sizeof(*p));
    if (p) {
        memcpy(p,base,a*sizeof(*p)); p[a]=L'\\';
        memcpy(p+a+1,name,(b+1)*sizeof(*p));
    }
    return p;
}

static bool directory(const wchar_t *d)
{
    if (!d) return false;
    if (CreateDirectoryW(d,NULL)) return true;
    if (GetLastError()!=ERROR_ALREADY_EXISTS) return false;
    DWORD a = GetFileAttributesW(d);
    return a!=INVALID_FILE_ATTRIBUTES && (a&FILE_ATTRIBUTE_DIRECTORY);
}

static bool same_file(const wchar_t *a, const wchar_t *b)
{
    HANDLE f = CreateFileW(a, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE g = CreateFileW(b, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    bool same = f!=INVALID_HANDLE_VALUE && g!=INVALID_HANDLE_VALUE;
    unsigned char x[4096], y[4096];
    while (same) {
        DWORD nx=0, ny=0;
        same = ReadFile(f,x,sizeof(x),&nx,NULL) && ReadFile(g,y,sizeof(y),&ny,NULL) &&
               nx==ny && !memcmp(x,y,nx);
        if (!nx) break;
    }
    if (f!=INVALID_HANDLE_VALUE) CloseHandle(f);
    if (g!=INVALID_HANDLE_VALUE) CloseHandle(g);
    return same;
}

static bool copy_one(const wchar_t *from, const wchar_t *dest, const wchar_t *name)
{
    wchar_t *a=append(from,name), *b=append(dest,name);
    bool ok = a && b && (same_file(a,b) || CopyFileW(a,b,FALSE));
    free(a);free(b);return ok;
}

static bool shortcut(const wchar_t *folder)
{
    wchar_t menu[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS|CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT,menu))) return false;
    wchar_t *ours=append(menu,L"Schedule");
    if (!directory(ours)) { free(ours);return false; }
    wchar_t stage_name[64];
    swprintf(stage_name,64,L"Schedule-%lu.lnk",GetCurrentProcessId());
    wchar_t *link=append(ours,L"Schedule.lnk"),*stage=append(ours,stage_name),*exe=append(folder,L"Schedule.exe");
    free(ours);
    bool ok = false;
    HRESULT init=CoInitializeEx(NULL,COINIT_APARTMENTTHREADED);
    if (link && stage && exe && SUCCEEDED(init)) {
        IShellLinkW *sl=NULL; IPersistFile *pf=NULL;
        HRESULT h=CoCreateInstance(&CLSID_ShellLink,NULL,CLSCTX_INPROC_SERVER,&IID_IShellLinkW,(void**)&sl);
        if (SUCCEEDED(h)) h=IShellLinkW_SetPath(sl,exe);
        if (SUCCEEDED(h)) h=IShellLinkW_SetWorkingDirectory(sl,folder);
        if (SUCCEEDED(h)) h=IShellLinkW_SetDescription(sl,L"Vehicle maintenance and CAN logging");
        if (SUCCEEDED(h)) h=IShellLinkW_QueryInterface(sl,&IID_IPersistFile,(void**)&pf);
        if (SUCCEEDED(h)) h=IPersistFile_Save(pf,stage,TRUE);
        if (pf) IPersistFile_Release(pf);
        if (sl) IShellLinkW_Release(sl);
        ok=SUCCEEDED(h) && MoveFileExW(stage,link,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(stage);
    }
    if (SUCCEEDED(init)) CoUninitialize();
    free(link);free(stage);free(exe);
    return ok;
}

int schedule_install(bool quiet)
{
    wchar_t local[MAX_PATH], module[32768];
    if (FAILED(SHGetFolderPathW(NULL,CSIDL_LOCAL_APPDATA|CSIDL_FLAG_CREATE,NULL,SHGFP_TYPE_CURRENT,local))) return 1;
    DWORD n=GetModuleFileNameW(NULL,module,sizeof(module)/sizeof(*module));
    if (!n || n>=sizeof(module)/sizeof(*module)) return 1;
    wchar_t *last=wcsrchr(module,L'\\');
    if (!last) return 1;
    *last=0;
    wchar_t *programs=append(local,L"Programs");
    wchar_t *schedule=programs?append(programs,L"Schedule"):NULL;
    wchar_t *dest=schedule?append(schedule,schedule_package):NULL;
    wchar_t *web=dest?append(dest,L"web"):NULL;
    wchar_t *source_web=append(module,L"web");
    bool ok=directory(programs) && directory(schedule) && directory(dest) && directory(web) && source_web;
    if (ok) ok=copy_one(module,dest,L"Schedule.exe") && copy_one(module,dest,L"README.txt");
    for (size_t i=0;ok && i<sizeof(schedule_assets)/sizeof(*schedule_assets);i++)
        ok=copy_one(source_web,web,schedule_assets[i]);
    if (ok) ok=shortcut(dest);
    if (ok) {
        puts("Installed Schedule in the current user's Programs folder and Start menu.");
        if (!quiet) MessageBoxW(NULL,L"Schedule is available in your Start menu.",L"Schedule",MB_OK|MB_ICONINFORMATION);
    } else {
        fputs("Cannot install Schedule files or its Start menu shortcut. Check that the package was fully extracted.\n",stderr);
        if (!quiet) MessageBoxW(NULL,L"Check that the full Schedule package was extracted and that its folder is writable.",
                               L"Schedule installation failed",MB_OK|MB_ICONERROR);
    }
    free(source_web);free(web);free(dest);free(schedule);free(programs);
    return ok?0:1;
}
