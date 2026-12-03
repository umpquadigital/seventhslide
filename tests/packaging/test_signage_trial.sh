#!/bin/sh
# packaging/linux/signage/signage-trial, run as this user with stand-in
# installers: an update that does not keep running gives way to the version
# it replaced at its fourth start, and one that does is kept.
#
#     sh tests/packaging/test_signage_trial.sh packaging/linux/signage/signage-trial

set -eu
script=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

sed -e "s#^APT_GET=.*#APT_GET=$tmp/apt-get#" \
    -e "s#^DPKG=.*#DPKG=$tmp/dpkg#" \
    -e "s#^DNF=.*#DNF=$tmp/dnf#" \
    -e "s#^DPKG_QUERY=.*#DPKG_QUERY=$tmp/dpkg-query#" \
    -e "s#^RPM=.*#RPM=$tmp/rpm#" \
    -e "s#^SYSTEMCTL=.*#SYSTEMCTL=$tmp/systemctl#" \
    -e "s#^KEPT=.*#KEPT=$tmp/kept#" "$script" >"$tmp/script"
for name in APT_GET=$tmp/apt-get DPKG=$tmp/dpkg DNF=$tmp/dnf DPKG_QUERY=$tmp/dpkg-query RPM=$tmp/rpm \
    SYSTEMCTL=$tmp/systemctl KEPT=$tmp/kept; do
    grep -qx "$name" "$tmp/script" || fail "the script names no ${name%%=*} to replace"
done
for installer in apt-get dpkg dnf; do
    cat >"$tmp/$installer" <<STUB
#!/bin/sh
printf '%s %s\n' "$installer" "\$*" >>"$tmp/ran"
[ "$installer" = dpkg ] || exit \${FAKE_STATUS:-0}
STUB
    chmod +x "$tmp/$installer"
done

# What the package manager says is installed, and systemd of the install.
for query in dpkg-query rpm; do
    printf '#!/bin/sh\ncat "%s/package"\n' "$tmp" >"$tmp/$query"
    chmod +x "$tmp/$query"
done
printf '#!/bin/sh\ncat "%s/update-state"\n' "$tmp" >"$tmp/systemctl"
chmod +x "$tmp/systemctl"
echo 1.5.0-1 >"$tmp/package"
echo inactive >"$tmp/update-state"

run() {
    sh "$tmp/script" "$@" 2>"$tmp/stderr" || fail "'$*' failed"
}

# As an install keeps it (unattended_install.cpp).
keep() {
    rm -rf "$tmp/kept" "$tmp/ran"
    mkdir -p "$tmp/kept/trial"
    echo 1.5.0 >"$tmp/kept/trial/version"
    echo 1.4.0 >"$tmp/kept/trial/replaced"
    echo 0 >"$tmp/kept/trial/starts"
    echo 1.4.0-1 >"$tmp/kept/trial/before"
    echo 1.5.0-1 >"$tmp/kept/trial/installed"
    echo package >"$tmp/kept/trial/replaced.$1"
}

# With nothing on trial there is nothing to do.
mkdir "$tmp/kept"
run started
run passed
[ ! -e "$tmp/ran" ] || fail "something was installed with nothing on trial"

# Three starts are let by; the fourth goes back.
keep deb
run started
run started
run started
[ ! -e "$tmp/ran" ] || fail "it went back before its fourth start"
[ "$(cat "$tmp/kept/trial/starts")" = 3 ] || fail "three starts were not counted"
run started
grep -qx "dpkg --configure -a" "$tmp/ran" || fail "an install cut short was not finished first"
grep -q "^apt-get install --yes --allow-downgrades .*$tmp/kept/trial/replaced\.deb\$" "$tmp/ran" ||
    fail "the replaced deb was not put back: $(cat "$tmp/ran")"
[ "$(cat "$tmp/kept/went-back")" = 1.5.0 ] || fail "the version gone back from was not noted"
[ ! -e "$tmp/kept/trial" ] || fail "the trial was not over"
rm "$tmp/ran"
run started
[ ! -e "$tmp/ran" ] || fail "it went back twice"

keep rpm
for _ in 1 2 3 4; do
    run started
done
[ "$(cat "$tmp/ran")" = "dnf downgrade --assumeyes $tmp/kept/trial/replaced.rpm" ] ||
    fail "the replaced rpm was not put back"

# One that has run long enough is kept, however often it starts again.
keep deb
run started
run started
run started
run passed
[ ! -e "$tmp/kept/trial" ] || fail "an update that passed was still on trial"
run started
[ ! -e "$tmp/ran" ] || fail "an update that passed was gone back from"

# The version before that cannot be put back is tried again, and the machine
# is started meanwhile.
keep deb
for _ in 1 2 3; do
    run started
done
FAKE_STATUS=100 run started
[ ! -e "$tmp/kept/went-back" ] || fail "it was said to have gone back"
[ "$(cat "$tmp/kept/trial/starts")" = 0 ] || fail "the starts were not counted anew"
for _ in 1 2 3 4; do
    run started
done
[ "$(cat "$tmp/kept/went-back")" = 1.5.0 ] || fail "it did not go back when it could"

# A count that is none is none so far.
keep deb
printf 'many' >"$tmp/kept/trial/starts"
run started
[ "$(cat "$tmp/kept/trial/starts")" = 1 ] || fail "a count that is none was not begun anew"

# While it is being installed, no start counts.
keep deb
echo activating >"$tmp/update-state"
for _ in 1 2 3 4; do
    run started
done
[ ! -e "$tmp/ran" ] || fail "it went back as the update was installed"
[ "$(cat "$tmp/kept/trial/starts")" = 0 ] || fail "a start counted as the update was installed"
echo inactive >"$tmp/update-state"

# Another put in its place by hand: the trial is over.
keep deb
echo 1.5.1-1 >"$tmp/package"
run started
[ ! -e "$tmp/kept/trial" ] || fail "a version put in by hand was on trial"
[ ! -e "$tmp/ran" ] || fail "a version put in by hand was gone back from"

# Never installed, the power gone first: the same.
keep rpm
rm "$tmp/kept/trial/installed"
echo 1.4.0-1 >"$tmp/package"
run started
[ ! -e "$tmp/kept/trial" ] || fail "a version never installed was on trial"

# Where the package manager does not say, it goes back all the same.
keep deb
: >"$tmp/package"
for _ in 1 2 3 4; do
    run started
done
[ -e "$tmp/ran" ] || fail "it did not go back where the package manager says nothing"

echo "signage-trial: all passed"
