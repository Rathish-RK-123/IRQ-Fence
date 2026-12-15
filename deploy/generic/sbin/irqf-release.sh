#!/bin/sh
# irqf-release.sh - install, upgrade and roll back IRQ-Fence packages
# (out/pkg/irqf-fw-<version>, built by build/make_package.sh). Run as root.
#
#   irqf-release.sh install  <package-dir>   first installation (or add a release)
#   irqf-release.sh upgrade  <package-dir>   install, switch, restart; automatic
#                                            rollback if the new service does not start
#   irqf-release.sh rollback                 switch back to the previous release, restart
#   irqf-release.sh status
#
# Layout under IRQF_PREFIX (default /opt/irqf):
#   releases/<version>/   one directory per installed package; NEVER overwritten
#   current  -> releases/<version>     what irqf-start.sh runs
#   previous -> releases/<version>     what 'rollback' returns to
#   etc/irqf-svcd.conf    shared by all releases (created from the example once)
#   var/run/              pid file and service log (irqf-start.sh)
# The fault-record state directory (state_dir in the configuration) is outside
# the releases: an upgrade or a rollback never touches the recorded faults.
# On first installation the state index is initialised ('irqf-svcd -I') so
# that strict_state = 1 can be used from the start.
# Touches nothing outside IRQF_PREFIX and the configured state directory.
PREFIX=${IRQF_PREFIX:-/opt/irqf}
CONF=$PREFIX/etc/irqf-svcd.conf
REL=$PREFIX/releases
export IRQF_PREFIX=$PREFIX
die() { echo "irqf-release: $*" >&2; exit 1; }
running() { [ -s "$PREFIX/var/run/irqf-svcd.pid" ] && kill -0 "$(cat "$PREFIX/var/run/irqf-svcd.pid")" 2>/dev/null; }
link_of() { [ -L "$PREFIX/$1" ] && readlink "$PREFIX/$1"; }
start_cur() { sh "$PREFIX/current/sbin/irqf-start.sh"; }
stop_cur() {
    if running; then
        sh "$PREFIX/current/sbin/irqf-stop.sh" || return 1
    fi
    return 0
}
# Links are made from inside PREFIX with relative names: on QNX, creating a
# symbolic link THROUGH a path-prefix link (e.g. /tmp -> /data/var/tmp) fails
# with ENOSYS, and relative links keep the tree relocatable.
setlink() { (cd "$PREFIX" && ln -sfn "$1" "$2"); }   # setlink TARGET NAME
statedir() { sed -n 's/^[[:space:]]*state_dir[[:space:]]*=[[:space:]]*\([^[:space:]#]*\).*/\1/p' "$CONF" | head -1; }

verify_pkg() {  # verify_pkg DIR
    [ -d "$1" ] || die "package $1 not found"
    for f in bin/irqf-svcd sbin/irqf-start.sh sbin/irqf-stop.sh etc/irqf-svcd.conf.example; do
        [ -f "$1/$f" ] || die "package $1 incomplete: $f missing"
    done
    if [ -f "$1/SHA256SUMS" ] && command -v sha256sum >/dev/null 2>&1; then
        (cd "$1" && sha256sum -c SHA256SUMS >/dev/null 2>&1) || die "package $1: SHA256SUMS verification FAILED"
        echo "irqf-release: $1: SHA256SUMS verified ($(wc -l < "$1/SHA256SUMS" | tr -d ' ') files)"
    else
        echo "irqf-release: $1: no SHA256SUMS or no sha256sum: integrity NOT verified"
    fi
}

add_release() {  # add_release DIR -> sets NEWV
    NEWV=$(basename "$1")
    [ -e "$REL/$NEWV" ] && die "release $NEWV is already installed ($REL/$NEWV is never overwritten)"
    mkdir -p "$REL" || die "cannot create $REL"
    cp -R "$1" "$REL/$NEWV.tmp" && mv "$REL/$NEWV.tmp" "$REL/$NEWV" || { rm -rf "$REL/$NEWV.tmp"; die "copy failed"; }
    echo "irqf-release: installed $REL/$NEWV"
}

case "$1" in
install)
    verify_pkg "$2"
    add_release "$2"
    mkdir -p "$PREFIX/etc" "$PREFIX/var/run" || die "cannot create $PREFIX/etc"
    if [ ! -f "$CONF" ]; then
        cp "$REL/$NEWV/etc/irqf-svcd.conf.example" "$CONF" && chmod 644 "$CONF"
        echo "irqf-release: created $CONF from the example: REVIEW state_dir and service_name"
    fi
    if [ -z "$(link_of current)" ]; then
        setlink "releases/$NEWV" current || die "cannot link current"
        echo "irqf-release: current -> releases/$NEWV"
        SD=$(statedir)
        if [ -n "$SD" ] && [ ! -e "$SD/irqf.index" ]; then
            mkdir -p "$(dirname "$SD")"
            "$PREFIX/current/bin/irqf-svcd" -s "$SD" -I || die "cannot initialise the state index in $SD"
        fi
    else
        echo "irqf-release: current stays $(link_of current); use 'upgrade' to switch"
    fi
    ;;
upgrade)
    [ -n "$(link_of current)" ] || die "nothing installed yet: use 'install'"
    verify_pkg "$2"
    add_release "$2"
    OLD=$(link_of current)
    OLDPREV=$(link_of previous)
    WAS=0; running && WAS=1
    stop_cur || die "cannot stop the running service; nothing switched"
    setlink "$OLD" previous && setlink "releases/$NEWV" current || die "cannot switch links"
    echo "irqf-release: current -> releases/$NEWV (previous -> $OLD)"
    if start_cur; then
        echo "irqf-release: upgrade to $NEWV complete"
    else
        echo "irqf-release: the new release did not start: ROLLING BACK to $OLD" >&2
        setlink "$OLD" current
        # previous is restored too: a later 'rollback' must never select the failed release
        if [ -n "$OLDPREV" ]; then setlink "$OLDPREV" previous; else rm -f "$PREFIX/previous"; fi
        echo "irqf-release: releases/$NEWV stays installed but is not selected" >&2
        if [ $WAS = 1 ]; then start_cur || echo "irqf-release: the previous release did not start either" >&2; fi
        exit 1
    fi
    ;;
rollback)
    OLD=$(link_of previous)
    CUR=$(link_of current)
    [ -n "$OLD" ] && [ -d "$PREFIX/$OLD" ] || die "no previous release to roll back to"
    stop_cur || die "cannot stop the running service; nothing switched"
    setlink "$OLD" current && setlink "$CUR" previous || die "cannot switch links"
    echo "irqf-release: rolled back: current -> $OLD (previous -> $CUR)"
    start_cur || exit 1
    ;;
status)
    echo "prefix   $PREFIX"
    echo "current  $(link_of current)"
    echo "previous $(link_of previous)"
    echo "releases $(ls "$REL" 2>/dev/null | tr '\n' ' ')"
    if running; then echo "service  running (pid $(cat "$PREFIX/var/run/irqf-svcd.pid"))"; else echo "service  not running"; fi
    ;;
*)
    echo "usage: irqf-release.sh install|upgrade <package-dir> | rollback | status" >&2
    exit 2
    ;;
esac
