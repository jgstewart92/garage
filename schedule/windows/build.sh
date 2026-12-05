#!/bin/sh
# Windows 11 x64 from the installed NDK LLVM, Wine Windows headers/import libraries and system SQLite C header.
set -eu
cd "$(dirname "$0")/.."
ndk=${ANDROID_NDK_HOME:-"${ANDROID_HOME:?set ANDROID_HOME or ANDROID_NDK_HOME}/ndk/30.0.16248370"}
tools=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
cc=$tools/clang
wineinclude=${WINE_HEADERS:-/usr/include/wine}
winlibs=${WINE_WIN64_LIBS:-/usr/lib/wine/x86_64-windows}
out=${SCHEDULE_WINDOWS_OUT:-build/windows}
obj=$out/obj
pkg=$out/Schedule
mkdir -p "$obj" "$pkg/web"
python3 embed.py schema.sql "$obj/schema.inc" garage_schema
python3 - "$obj/package.inc" <<'PY'
from pathlib import Path
import hashlib,struct,sys
assets=Path('windows/assets.txt').read_text().splitlines()
files=['schema.sql','server.c','store.c','backup.c','store.h','can/capture.c','can/capture.h','can/capture_os.h','can/frame.c','can/frame.h',
       'windows/launcher.c','windows/install.c','windows/Schedule.manifest','windows/README.txt','windows/build.sh']
sig=hashlib.sha256()
for f in files+['web/'+a for a in assets]:sig.update(f.encode()+b'\0'+Path(f).read_bytes()+b'\0')
Path(sys.argv[1]).write_text('static const wchar_t schedule_package[]=L"0.3.1-'+sig.hexdigest()[:12]+'";\n'
    +'static const wchar_t *const schedule_assets[]={'+','.join('L"'+a+'"' for a in assets)+'};\n')
obj=Path(sys.argv[1]).parent
png=Path('web/icon-192.png').read_bytes()
(obj/'Schedule.ico').write_bytes(struct.pack('<HHHBBBBHHII',0,1,1,192,192,0,0,1,24,len(png),22)+png)
(obj/'icon.rc').write_text('101 ICON "Schedule.ico"\n')
PY
(cd "$obj" && "$tools/llvm-rc" /no-preprocess /fo icon.res icon.rc)
for src in windows/launcher.c windows/install.c server.c store.c backup.c can/capture.c can/frame.c; do
    name=${src##*/}; name=${name%.c}
    "$cc" --target=x86_64-w64-windows-gnu -std=c2x -ffp-contract=off -Os -fms-extensions \
        -D_UCRT -D__USE_MINGW_ANSI_STDIO=0 -isystem "$wineinclude/msvcrt" -isystem "$wineinclude/windows" \
        -idirafter /usr/include -I"$obj" -I. -Wall -Wextra -c "$src" -o "$obj/$name.obj"
done
# GNU x64 stack-probe ABI uses the same RAX argument/preservation as Windows __chkstk.
"$tools/lld-link" /nologo /machine:x64 /subsystem:windows,10.0 /entry:schedule_entry /nodefaultlib \
    /dynamicbase /nxcompat /highentropyva /opt:ref /timestamp:0 /stack:2097152,65536 \
    /manifest:embed /manifestinput:windows/Schedule.manifest /alternatename:___chkstk_ms=__chkstk \
    "/out:$pkg/Schedule.exe.new" "$obj/launcher.obj" "$obj/install.obj" "$obj/server.obj" "$obj/store.obj" "$obj/backup.obj" "$obj/capture.obj" "$obj/frame.obj" "$obj/icon.res" \
    "/libpath:$winlibs" libkernel32.a libshell32.a libuser32.a libole32.a libuuid.a libucrtbase.a libws2_32.a libwinsqlite3.a
mv -f "$pkg/Schedule.exe.new" "$pkg/Schedule.exe"
cp windows/README.txt "$pkg/README.txt"
cp windows/Install.cmd "$pkg/Install.cmd"
python3 - "$pkg" "$out/Schedule-Windows11-x64.zip" <<'PY'
from pathlib import Path
import hashlib,shutil,sys,zipfile
pkg,dest=map(Path,sys.argv[1:])
names=Path('windows/assets.txt').read_text().splitlines()
for name in names: shutil.copyfile(Path('web')/name,pkg/'web'/name)
paths=[Path('Schedule.exe'),Path('README.txt'),Path('Install.cmd')]+[Path('web')/n for n in names]
with zipfile.ZipFile(str(dest)+'.tmp','w',zipfile.ZIP_DEFLATED) as z:
    for p in paths:
        info=zipfile.ZipInfo('Schedule/'+p.as_posix(),(2026,1,1,0,0,0))
        info.external_attr=0o100644<<16
        z.writestr(info,(pkg/p).read_bytes(),compress_type=zipfile.ZIP_DEFLATED)
Path(str(dest)+'.tmp').replace(dest)
print(dest,hashlib.sha256(dest.read_bytes()).hexdigest())
PY
