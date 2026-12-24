#!/bin/sh
# After macdeployqt, before signing: what it leaves pointing outside the app,
# and what it left out (src/app/CMakeLists.txt, target macos_app).
#
# - Qt WebEngine's helper (QtWebEngineProcess.app, inside QtWebEngineCore)
#   still names Homebrew's Qt frameworks by their full paths. It is pointed at
#   the copies in the app's Frameworks.
# - Those copies name one another by where the running program is, which is
#   right for the app and wrong for the helper, a program in another folder.
#   They are made to name one another by where they are themselves.
# - Qt's plugins for modules the app does not use (the virtual keyboard, Qt 3D,
#   the state machine, the timeline) come without their frameworks, which
#   macdeployqt could not find; they could never load. They are removed, with
#   their QML modules.
# - The QML modules a web page is drawn with must be there: macdeployqt says
#   nothing of a module it did not find, and the app opens without them.
#
# Usage: finish_bundle.sh path/to/SeventhSlide.app
set -eu

app=$1
frameworks="$app/Contents/Frameworks"

is_macho() {
    file -b "$1" | grep -q 'Mach-O'
}

deps() {
    otool -L "$1" | tail -n +2 | awk '{print $1}'
}

# The helper: /opt/homebrew/.../lib/QtX.framework/... -> the app's copy, seven
# folders up from its MacOS folder.
helper="$frameworks/QtWebEngineCore.framework/Versions/A/Helpers/QtWebEngineProcess.app/Contents/MacOS/QtWebEngineProcess"
if [ -f "$helper" ]; then
    for dep in $(deps "$helper"); do
        case "$dep" in
        /opt/homebrew/* | /usr/local/*)
            framework=${dep#*/lib/}
            if [ -e "$frameworks/$framework" ]; then
                install_name_tool -change "$dep" "@executable_path/../../../../../../../$framework" "$helper"
            else
                echo "finish_bundle: the WebEngine helper needs $dep, which is not in the app" >&2
                exit 1
            fi
            ;;
        esac
    done
fi

# The libraries: @executable_path/../Frameworks/X -> @loader_path/../Frameworks/X,
# up as many folders as the library is deep in Contents. Not the plugins', which
# the helper does not load.
find "$frameworks" -type f | while read -r library; do
    is_macho "$library" || continue
    up=$(dirname "${library#"$app/Contents/"}" | sed 's|[^/][^/]*|..|g')
    set --
    for dep in $(deps "$library" | grep '^@executable_path/\.\./Frameworks/' || true); do
        set -- "$@" -change "$dep" "@loader_path/$up/${dep#@executable_path/../}"
    done
    if [ $# -gt 0 ]; then
        install_name_tool "$@" "$library"
    fi
done

# Plugins whose frameworks are not in the app.
find "$app/Contents/PlugIns" -type f -name '*.dylib' | while read -r plugin; do
    is_macho "$plugin" || continue
    for dep in $(deps "$plugin"); do
        case "$dep" in
        @rpath/*.framework/*)
            if [ ! -e "$frameworks/${dep#@rpath/}" ]; then
                rm -f "$plugin"
                break
            fi
            ;;
        esac
    done
done

# Their QML modules (Contents/Resources/qml) link to them; a link to nothing
# fails the signature check. The module goes with its plugin.
broken=$(find "$app/Contents/Resources/qml" -type l ! -exec test -e {} ';' -print)
printf '%s\n' "$broken" | while IFS= read -r link; do
    if [ -n "$link" ]; then
        rm -rf "$(dirname "$link")"
    fi
done

if [ -e "$frameworks/QtWebEngineQuick.framework" ]; then
    for module in QtWebChannel QtWebEngine; do
        if [ ! -e "$app/Contents/Resources/qml/$module/qmldir" ]; then
            echo "finish_bundle: web pages need the QML module $module, which is not in the app" >&2
            exit 1
        fi
    done
fi

# Nothing else may still point at Homebrew.
left=$(find "$app/Contents" -type f \( -perm -u+x -o -name '*.dylib' \) | while read -r f; do
    is_macho "$f" || continue
    deps "$f" | grep -E '^(/opt/homebrew|/usr/local)/' | sed "s|^|$f -> |" || true
done)
if [ -n "$left" ]; then
    echo "finish_bundle: these still point outside the app:" >&2
    echo "$left" >&2
    exit 1
fi
