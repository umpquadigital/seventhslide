#!/bin/sh
# packaging/linux/seventhslide-install-update, run as this user with a
# stand-in apt-get and dnf: the package it installs is always the one the
# app checked, whatever is put in its place meanwhile.
#
#     sh tests/packaging/test_install_update.sh packaging/linux/seventhslide-install-update

set -eu
helper=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

# A copy of the helper whose installers and work folder are this test's.
sed -e "s#^APT_GET=.*#APT_GET=$tmp/apt-get#" \
    -e "s#^DNF=.*#DNF=$tmp/dnf#" \
    -e "s#^WORK_ROOT=.*#WORK_ROOT=$tmp/work#" "$helper" >"$tmp/helper"
grep -q "^APT_GET=$tmp/apt-get\$" "$tmp/helper" || fail "the helper names no APT_GET to replace"
grep -q "^DNF=$tmp/dnf\$" "$tmp/helper" || fail "the helper names no DNF to replace"
grep -q "^WORK_ROOT=$tmp/work\$" "$tmp/helper" || fail "the helper names no WORK_ROOT to replace"
mkdir "$tmp/work" "$tmp/user"

# Each installer first puts another package where the user's was, as
# something running as the user could while the password was asked for,
# then keeps what it was given to install.
for installer in apt-get dnf; do
    cat >"$tmp/$installer" <<STUB
#!/bin/sh
for arg; do last=\$arg; done
printf 'swapped' >"$tmp/user/update"
cat "\$last" >"$tmp/installed"
printf '%s\n' "\$@" >"$tmp/args"
exit \${FAKE_STATUS:-0}
STUB
    chmod +x "$tmp/$installer"
done

run() {
    rm -f "$tmp/installed" "$tmp/args"
    set +e
    sh "$tmp/helper" "$@" 2>"$tmp/stderr"
    status=$?
    set -e
}

printf 'the checked package' >"$tmp/user/update"
good=$(printf 'the checked package' | sha256sum | cut -d' ' -f1)

# The checked package is installed, even though another took its place.
run "$tmp/user/update" "$good" deb
[ "$status" -eq 0 ] || fail "a good deb was refused ($status): $(cat "$tmp/stderr")"
[ "$(cat "$tmp/installed")" = 'the checked package' ] || fail "apt-get installed another package"
grep -qx 'install' "$tmp/args" || fail "apt-get was not asked to install"
grep -qx 'DPkg::Lock::Timeout=120' "$tmp/args" || fail "apt-get does not wait for its lock"
grep -q "^$tmp/work/seventhslide-update\.[^/]*/seventhslide\.deb\$" "$tmp/args" ||
    fail "apt-get was not given the copy"
[ -z "$(ls -A "$tmp/work")" ] || fail "the copy was left behind"

printf 'the checked package' >"$tmp/user/update"
run "$tmp/user/update" "$good" rpm
[ "$status" -eq 0 ] || fail "a good rpm was refused ($status)"
[ "$(cat "$tmp/installed")" = 'the checked package' ] || fail "dnf installed another package"
grep -qx -- '--assumeyes' "$tmp/args" || fail "dnf was not told yes"

# A package already swapped when the helper starts is never installed.
printf 'swapped' >"$tmp/user/update"
run "$tmp/user/update" "$good" deb
[ "$status" -eq 2 ] || fail "a swapped package was not refused ($status)"
[ ! -e "$tmp/installed" ] || fail "a swapped package reached apt-get"
grep -q 'not the one SeventhSlide checked' "$tmp/stderr" || fail "the refusal does not say why"
[ -z "$(ls -A "$tmp/work")" ] || fail "a refused copy was left behind"

# Arguments that are not a whole path, a digest and a kind are refused, and
# so is what is not a file: a pipe would never end, a device neither.
printf 'the checked package' >"$tmp/user/update"
mkfifo "$tmp/user/pipe"
ln -s /dev/zero "$tmp/user/zeros"
upper=$(printf '%s' "$good" | tr 'a-f' 'A-F')
for args in "user/update $good deb" "$tmp/user/update $upper deb" \
    "$tmp/user/update ${good}0 deb" "$tmp/user/update $good exe" \
    "$tmp/user/update $good" "$tmp/user $good deb" "$tmp/user/pipe $good deb" \
    "$tmp/user/zeros $good deb"; do
    # shellcheck disable=SC2086 # each case is its own words
    run $args
    [ "$status" -eq 2 ] || fail "'$args' was not refused ($status)"
    [ ! -e "$tmp/installed" ] || fail "'$args' reached the installer"
done

# The installer's failure is the helper's, but never pkexec's own codes.
printf 'the checked package' >"$tmp/user/update"
FAKE_STATUS=100 run "$tmp/user/update" "$good" deb
[ "$status" -eq 100 ] || fail "apt-get's failure was not passed on ($status)"
printf 'the checked package' >"$tmp/user/update"
FAKE_STATUS=126 run "$tmp/user/update" "$good" deb
[ "$status" -eq 1 ] || fail "126 was passed on, which reads as a cancelled password ($status)"

echo "install-update: all passed"
