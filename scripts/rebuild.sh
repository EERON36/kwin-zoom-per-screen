#!/usr/bin/env bash
# Rebuild Zoom per Screen against the KWin installed now, test it, install it.
#
# KWin plugins only load into the exact KWin version they were built for, so
# after a Plasma update the old build is skipped and zoom does nothing until
# it is rebuilt. This does that in one go:
#
#   scripts/rebuild.sh                     build, test, install (asks for sudo)
#
# On Arch and derivatives, pacman can do it for you after every KWin update:
#
#   sudo scripts/rebuild.sh --install-hook   rebuild automatically from now on
#   sudo scripts/rebuild.sh --remove-hook    stop doing that
#
# The hook runs as root, so it does not run this file from the repository
# (anything running as you could change it). --install-hook copies it to a
# root-owned place instead; run --install-hook again after updating this
# script. The build itself always runs as the repository's owner, not root.
#
# Either way, log out and back in (or reboot) afterwards: KWin keeps the old
# plugin loaded until it restarts.

set -uo pipefail

PLUGIN=zoomperscreen.so
# ZPS_TEST_DEST: install somewhere else, for testing this script.
# Fedora keeps 64-bit plugins in /usr/lib64; on Arch that is a link to /usr/lib.
LIBDIR=/usr/lib
if [ -d /usr/lib64 ] && [ ! -L /usr/lib64 ]; then LIBDIR=/usr/lib64; fi
DEST=${ZPS_TEST_DEST:-$LIBDIR/qt6/plugins/kwin/effects/plugins}
HOOK_DIR=/usr/local/lib/kwin-zoom-per-screen
HOOK_FILE=/etc/pacman.d/hooks/90-kwin-zoom-per-screen.hook

say() { printf 'Zoom per Screen: %s\n' "$*"; }
die() { say "$*" >&2; exit 1; }

# Run a command as $OWNER with a clean environment when we are root;
# as ourselves otherwise.
as_owner() {
    if [ "$(id -u)" -eq 0 ] && [ "$OWNER" != root ]; then
        local home
        home=$(getent passwd "$OWNER" | cut -d: -f6)
        runuser -u "$OWNER" -- env -i PATH=/usr/bin:/bin HOME="$home" LANG=C.UTF-8 "$@"
    else
        "$@"
    fi
}

# Configure, build from clean and test. Output goes to $LOG; on failure the
# end of it is shown.
build() {
    local build="$REPO/build"
    LOG=$(mktemp -t kwin-zoom-per-screen.XXXXXX.log)
    say "building in $REPO ..."
    if ! {
        as_owner cmake -S "$REPO" -B "$build" -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release &&
        as_owner cmake --build "$build" --clean-first --parallel &&
        as_owner ctest --test-dir "$build" --output-on-failure
    } >"$LOG" 2>&1; then
        tail -n 25 "$LOG" >&2
        return 1
    fi
    BUILT="$build/bin/kwin/effects/plugins/$PLUGIN"
    [ -f "$BUILT" ] || { echo "no $BUILT after the build" >>"$LOG"; return 1; }
}

# Put the new plugin in place without ever rewriting the loaded file: KWin
# has it mapped, and changing it in place can crash KWin. Write a new file
# beside it, then rename it over the old one.
install_plugin() {
    if [ -f "$DEST/$PLUGIN" ] && cmp -s "$BUILT" "$DEST/$PLUGIN"; then
        say "already installed and up to date; nothing to do."
        UNCHANGED=1
        return 0
    fi
    if [ "$(id -u)" -eq 0 ]; then
        local tmp
        mkdir -p "$DEST" || return 1
        tmp=$(mktemp "$DEST/.zoomperscreen.XXXXXX") || return 1
        # Read the build as its owner, so root never follows a link to a
        # file the owner couldn't read.
        if ! as_owner cat "$BUILT" >"$tmp"; then
            rm -f "$tmp"
            return 1
        fi
        chmod 755 "$tmp" && mv -f "$tmp" "$DEST/$PLUGIN"
    else
        sudo mkdir -p "$DEST" &&
        sudo install -m755 "$BUILT" "$DEST/.zoomperscreen.new" &&
        sudo mv -f "$DEST/.zoomperscreen.new" "$DEST/$PLUGIN"
    fi
}

kwin_version() {
    if command -v pacman >/dev/null; then
        pacman -Q kwin 2>/dev/null | cut -d' ' -f2
    else
        rpm -q --qf '%{VERSION}-%{RELEASE}' kwin 2>/dev/null
    fi || true
}

rebuild() {
    build || die "build failed; the old plugin is unchanged. Full log: $LOG"
    UNCHANGED=0
    install_plugin || die "could not install $DEST/$PLUGIN"
    [ "$UNCHANGED" = 1 ] && return 0
    local v
    v=$(kwin_version)
    say "installed${v:+ for KWin $v}. Log out and back in (or reboot) to load it."
}

install_hook() {
    [ "$(id -u)" -eq 0 ] || die "run this with sudo: sudo $0 --install-hook"
    command -v pacman >/dev/null || die "the automatic rebuild needs pacman (Arch and derivatives)."

    install -d -m755 "$HOOK_DIR"
    install -m755 "$(readlink -f "$0")" "$HOOK_DIR/rebuild.sh"
    printf 'REPO=%q\nOWNER=%q\n' "$REPO" "$OWNER" >"$HOOK_DIR/config"
    chmod 644 "$HOOK_DIR/config"

    install -d -m755 "$(dirname "$HOOK_FILE")"
    cat >"$HOOK_FILE" <<EOF
# Rebuilds Zoom per Screen ($REPO) whenever KWin changes.
# Installed by scripts/rebuild.sh --install-hook; remove with --remove-hook.
[Trigger]
Operation = Install
Operation = Upgrade
Type = Package
Target = kwin

[Action]
Description = Rebuilding Zoom per Screen for the new KWin...
When = PostTransaction
Depends = cmake
Depends = extra-cmake-modules
Exec = $HOOK_DIR/rebuild.sh --hook
EOF
    say "pacman will now rebuild the plugin after every KWin update."
    say "it builds $REPO as $OWNER. Run --install-hook again if you move the repository or update this script."
}

remove_hook() {
    [ "$(id -u)" -eq 0 ] || die "run this with sudo: sudo $0 --remove-hook"
    rm -f "$HOOK_FILE"
    rm -rf "$HOOK_DIR"
    say "automatic rebuild removed. The installed plugin is left as it is."
}

case "${1:-}" in
--hook)
    # Called by pacman, as root, from the root-owned copy.
    # shellcheck source=/dev/null
    . "$HOOK_DIR/config" || exit 0
    [ -d "$REPO" ] || { say "repository $REPO is gone; skipping. Remove the hook with --remove-hook."; exit 0; }
    # Never fail the pacman transaction: report and carry on.
    ( rebuild ) || true
    exit 0
    ;;
"" | --install-hook | --remove-hook)
    REPO=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
    OWNER=$(stat -c %U "$REPO")
    case "${1:-}" in
    --install-hook) install_hook ;;
    --remove-hook) remove_hook ;;
    *) rebuild ;;
    esac
    ;;
*)
    sed -n '2,21p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
