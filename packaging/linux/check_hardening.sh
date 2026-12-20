#!/bin/sh
# Checks with readelf that a Linux program, stripped or not, is hardened as
# cmake/SeventhSlideHardening.cmake says. Stack clash protection leaves no
# mark to check. The linker marks a program for CET only when every object in
# it is.
#
#     packaging/linux/check_hardening.sh build/bin/seventhslide
set -eu
program=$1
headers=$(readelf --wide --program-headers --dynamic "$program")
symbols=$(readelf --wide --dyn-syms "$program")
notes=$(readelf --wide --notes "$program")
missing=0

need() {  # what it is, where it shows, the pattern it shows as
    if ! printf '%s\n' "$2" | grep -Eq "$3"; then
        echo "$program: no $1"
        missing=1
    fi
}

need "position independence (PIE)" "$headers" 'FLAGS_1.*\<PIE\>'
need "read-only relocations (RELRO)" "$headers" 'GNU_RELRO'
need "binding at start (BIND_NOW)" "$headers" 'FLAGS_1.*\<NOW\>'
need "stack protector" "$symbols" '__stack_chk_fail'
need "_FORTIFY_SOURCE" "$symbols" '__[a-z]+_chk@'
need "control-flow protection (CET)" "$notes" 'x86 feature: IBT, SHSTK'
exit $missing
