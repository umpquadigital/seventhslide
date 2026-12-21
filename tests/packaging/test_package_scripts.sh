#!/bin/sh
# The deb's and the rpm's own scripts (packaging/linux/debian and
# packaging/linux/rpm), run as this user with a stand-in systemctl: every
# install restarts the server when it runs, once systemd has read the units
# again, and never the signage machine's service; a failed restart fails no
# install; a removal stops both, an upgrade neither. And the server's unit
# runs the program the package installs, in the slice it installs.
#
#     sh tests/packaging/test_package_scripts.sh packaging

set -eu
packaging=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

# Where systemd runs is a folder here, and AppArmor runs nowhere: the same on
# any computer.
mkdir "$tmp/bin" "$tmp/systemd"
for script in debian/postinst debian/prerm rpm/posttrans rpm/preun; do
    grep -q /run/systemd/system "$packaging/linux/$script" ||
        fail "$script names no /run/systemd/system to replace"
    sed -e "s#/run/systemd/system#$tmp/systemd#g" \
        -e "s#/sys/kernel/security/apparmor#$tmp/no-apparmor#g" \
        "$packaging/linux/$script" >"$tmp/${script##*/}"
done
grep -q /sys/kernel/security/apparmor "$packaging/linux/debian/postinst" ||
    fail "postinst names no /sys/kernel/security/apparmor to replace"

# The stand-in systemctl fails a command with the status in $tmp/fail-<command>.
cat >"$tmp/bin/systemctl" <<STUB
#!/bin/sh
printf '%s\n' "\$*" >>"$tmp/ran"
if [ -f "$tmp/fail-\$1" ]; then
    exit "\$(cat "$tmp/fail-\$1")"
fi
STUB
printf '#!/bin/sh\necho "apparmor_parser $*" >>"%s/ran"\n' "$tmp" >"$tmp/bin/apparmor_parser"
chmod +x "$tmp/bin/systemctl" "$tmp/bin/apparmor_parser"
PATH=$tmp/bin:$PATH
export PATH

# Run one script with its arguments; what it ran is in $tmp/ran.
run() {
    rm -f "$tmp/ran"
    script=$1
    shift
    sh "$tmp/$script" "$@" || fail "$script $* failed"
}

what_ran() {
    cat "$tmp/ran" 2>/dev/null || true
}

restarted='daemon-reload
try-restart seventhslide-server.service'
stopped='disable --now seventhslide-signage.service
disable --now seventhslide-server.service'

# Installed, upgraded or put back: the units read again, then the server
# restarted, and nothing else.
for call in "postinst configure" "postinst configure 1.4.0" posttrans; do
    # shellcheck disable=SC2086 # the script, then its arguments
    run $call
    [ "$(what_ran)" = "$restarted" ] || fail "$call did not restart the server alone: $(what_ran)"
done

# A reload or a restart that fails fails no install, and the restart is
# still tried.
echo 1 >"$tmp/fail-daemon-reload"
echo 5 >"$tmp/fail-try-restart"
for call in "postinst configure 1.4.0" posttrans; do
    # shellcheck disable=SC2086
    run $call
    [ "$(what_ran)" = "$restarted" ] || fail "$call gave up on a failed reload: $(what_ran)"
done
rm "$tmp/fail-daemon-reload" "$tmp/fail-try-restart"

# An upgrade gone wrong restarts nothing.
run postinst abort-upgrade 1.5.0
[ -z "$(what_ran)" ] || fail "postinst abort-upgrade ran: $(what_ran)"

# Removed: both stopped. Upgraded: neither.
run prerm remove
[ "$(what_ran)" = "$stopped" ] || fail "prerm remove did not stop both: $(what_ran)"
run preun 0
[ "$(what_ran)" = "$stopped" ] || fail "preun 0 did not stop both: $(what_ran)"
run prerm upgrade 1.5.0
[ -z "$(what_ran)" ] || fail "prerm upgrade ran: $(what_ran)"
run preun 1
[ -z "$(what_ran)" ] || fail "preun 1 ran: $(what_ran)"

# Where systemd does not run (a container), none of them asks it anything.
rmdir "$tmp/systemd"
for call in "postinst configure 1.4.0" posttrans "prerm remove" "preun 0"; do
    # shellcheck disable=SC2086
    run $call
    [ -z "$(what_ran)" ] || fail "$call asked systemd with none running: $(what_ran)"
done

# The server runs the program the signage machine's update installs, in the
# slice beside it.
unit=$packaging/server/seventhslide-server.service
program() {
    sed -n 's/^ExecStart=\([^ ]*\).*/\1/p' "$1"
}
[ "$(program "$unit")" = "$(program "$packaging/linux/signage/seventhslide-signage-update.service")" ] ||
    fail "the server's unit runs $(program "$unit"), not the package's program"
slice=$(sed -n 's/^Slice=//p' "$unit")
if [ -z "$slice" ] || [ ! -f "$packaging/server/$slice" ]; then
    fail "the server's slice, '$slice', is not in packaging/server"
fi

echo "package scripts: all passed"
