#!/usr/bin/env bash
# The Windows program as the installer carries it (packaging/windows/
# seventhslide.iss): a folder with seventhslide.exe, the server's console
# program, Qt (its plugins and QML modules, from windeployqt, and the
# qt.conf that says where they are) and every DLL from MSYS2 that any of
# them loads (mpv, FFmpeg, OpenSSL, the compiler's runtime and what those
# load in turn), so it runs on a Windows without MSYS2.
#
# Run from the MSYS2 UCRT64 shell after building with the windows-exe preset
# (windows.yml gathers its windows-ci build the same way).
#
# Usage: packaging/windows/deploy.sh <build dir> <out dir>
set -euo pipefail

build=$1
out=$2
source_dir=$(cd "$(dirname "$0")/../.." && pwd)

rm -rf "$out"
mkdir -p "$out"
cp "$build/bin/seventhslide.exe" "$build/bin/seventhslide-server.exe" "$out/"
# The licence and NOTICE.md, with names Windows opens.
cp "$source_dir/LICENSE" "$out/LICENSE.txt"
cp "$source_dir/NOTICE.md" "$out/NOTICE.txt"
# Where Qt finds the QML modules and plugins windeployqt puts here.
cp "$source_dir/packaging/windows/qt.conf" "$out/"

# MSYS2 names Qt 6's windeployqt for its version.
windeployqt=$(command -v windeployqt6 || command -v windeployqt-qt6 || command -v windeployqt || true)
if [ -z "$windeployqt" ]; then
    echo "deploy.sh: no windeployqt (install mingw-w64-ucrt-x86_64-qt6-tools)" >&2
    exit 1
fi
# Qt's OpenSSL TLS backend, which sync takes (src/link/tls.cpp), whatever
# OpenSSL windeployqt finds or not: it is copied below. The QML debugger's
# plugins are left out, as the Linux deb leaves them: a release never loads
# them.
# Qt WebEngine is copied below: windeployqt stops without its icudtl.dat, which
# MSYS2's build, using ICU's DLLs, does not have. Of the position plugins, NMEA's
# needs Qt Serial Port, which is not installed.
"$windeployqt" --release --no-compiler-runtime --force-openssl \
    --skip-plugin-types qmltooling,position --no-webenginecore \
    --qmldir "$source_dir/src/ui" --qmldir "$source_dir/src/app/web_page" \
    "$out/seventhslide.exe"
# The library is SQLite: windeployqt brings every SQL driver MSYS2 has
# (Firebird, MariaDB, PostgreSQL, ODBC), whose client libraries it has not.
find "$out/sqldrivers" -type f -iname '*.dll' ! -iname 'qsqlite.dll' -delete

prefix=${MINGW_PREFIX:-/ucrt64}

# What Qt WebEngine runs and reads. Its helper is beside the DLLs: Chromium's
# sandbox starts it without PATH.
qt=$prefix/share/qt6
cp "$qt/bin/QtWebEngineProcess.exe" "$out/"
cp -r "$qt/resources" "$out/"
mkdir -p "$out/translations"
cp -r "$qt/translations/qtwebengine_locales" "$out/translations/"

# The OpenSSL backend loads OpenSSL when it starts, by the names it was built
# for (libssl-4-x64, libcrypto-4-x64), which no ldd sees: those names, read
# out of the plugin, from MSYS2's folder. Without them here, Windows would
# look for them in System32 and on PATH, another program's OpenSSL or none.
backend="$out/tls/qopensslbackend.dll"
if [ ! -f "$backend" ]; then
    echo "deploy.sh: windeployqt deployed no $backend" >&2
    exit 1
fi
for lib in ssl crypto; do
    name=$( { grep -aoE "lib$lib-[0-9_]+(-x64)?" "$backend" || true; } | sort -u)
    if [ "$(printf '%s\n' "$name" | grep -c .)" -ne 1 ] || [ ! -f "$prefix/bin/$name.dll" ]; then
        echo "deploy.sh: the OpenSSL backend loads lib$lib as '${name//$'\n'/ }', not one DLL in $prefix/bin" >&2
        exit 1
    fi
    cp "$prefix/bin/$name.dll" "$out/"
done

# What ldd finds in MSYS2's folder, beside the program, until a pass finds
# nothing new: a plugin's DLLs are looked for there too.
while :; do
    added=0
    while IFS= read -r binary; do
        while IFS= read -r dll; do
            name=$(basename "$dll")
            if [ ! -e "$out/$name" ]; then
                cp "$dll" "$out/"
                added=1
            fi
        done < <(ldd "$binary" | awk -v p="$prefix/" 'index($3, p) == 1 { print $3 }')
    done < <(find "$out" -type f \( -iname '*.exe' -o -iname '*.dll' \))
    [ "$added" -eq 0 ] && break
done

# Anything still named but missing would stop the program at start. The
# Universal C Runtime's API sets (api-ms-win-*, ext-ms-win-*) are Windows'
# own, there since Windows 10, and resolved by its loader, not ldd.
missing=$(find "$out" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0 \
    | xargs -0 -n 1 ldd 2>/dev/null | grep -i 'not found' \
    | grep -viE '^[[:space:]]*(api|ext)-ms-win-' | sort -u || true)
if [ -n "$missing" ]; then
    echo "deploy.sh: these are still missing:" >&2
    echo "$missing" >&2
    exit 1
fi

echo "deploy.sh: $(find "$out" -type f | wc -l) files in $out"
