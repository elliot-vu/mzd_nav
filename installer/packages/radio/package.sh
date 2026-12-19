#!/bin/sh
# Loaded by the package framework. Only the Radio Autoplay package changes this library.
radio_paths() {
    RADIO_LIBRARY=/jci/mmui/uia/libjciuiasystem.so
    RADIO_BACKUP="$RADIO_LIBRARY.radio-original"
    RADIO_STOCK_SHA=32431c6b74c8ba531fcc10c50748075416e0f7dc1a3f903f182d816a0f3f5fc2
    RADIO_PATCHED_SHA=74dc12ec750ab103d133898d8bb7dcfd334bff43f40410f91b8d20fe87d2131b
}

radio_sha() {
    local result
    if command -v sha256sum >/dev/null 2>&1; then
        result=$(sha256sum "$1") || return 1
        printf '%s\n' "${result%% *}"
    else
        # The stock CMU has OpenSSL but no sha256sum applet.
        result=$(/usr/bin/openssl dgst -sha256 "$1") || return 1
        printf '%s\n' "${result##* }"
    fi
}

radio_build_candidate() {
    local offset fragment extra
    TMP=$(mktemp /tmp/radio-autoplay.XXXXXX) || fail "Cannot stage radio patch"
    cp -p "$RADIO_LIBRARY" "$TMP" || fail "Cannot copy stock MMUI library"
    while IFS=' ' read -r offset fragment extra; do
        case "$offset" in ''|*[!0-9]*) fail "Invalid radio patch offset" ;; esac
        case "$fragment" in
            ./payload/*.bin) ;;
            *) fail "Invalid radio patch path" ;;
        esac
        case "${fragment#./payload/}" in
            *[!a-zA-Z0-9._-]*) fail "Invalid radio patch filename" ;;
        esac
        [ -z "$extra" ] && [ -s "$PKG_DIR/$fragment" ] ||
            fail "Missing or invalid radio patch fragment"
        dd if="$PKG_DIR/$fragment" of="$TMP" bs=1 seek="$offset" conv=notrunc 2>/dev/null ||
            fail "Cannot apply radio patch fragment"
    done < "$PKG_DIR/payload/patch.txt"
    [ "$(radio_sha "$TMP")" = "$RADIO_PATCHED_SHA" ] || fail "Radio patch verification failed"
}

radio_prepare_write() {
    if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    progress 50 "Writing MMUI System library"
}

pkg_radio_preflight() {
    radio_paths
    [ -f "$RADIO_LIBRARY" ] && [ ! -L "$RADIO_LIBRARY" ] || fail "Invalid MMUI System library"
    RADIO_LIVE_SHA=$(radio_sha "$RADIO_LIBRARY") || fail "Cannot verify installed MMUI System library"
    case "$RADIO_LIVE_SHA" in
        "$RADIO_STOCK_SHA"|"$RADIO_PATCHED_SHA") ;;
        *) fail "Unsupported MMUI System library (requires stock CMU 74.00.324A ADR)" ;;
    esac

    if [ -e "$RADIO_BACKUP" ] || [ -L "$RADIO_BACKUP" ]; then
        [ -f "$RADIO_BACKUP" ] && [ ! -L "$RADIO_BACKUP" ] &&
            [ "$(radio_sha "$RADIO_BACKUP")" = "$RADIO_STOCK_SHA" ] ||
            fail "Cannot verify radio rollback library"
    elif [ "$RADIO_LIVE_SHA" = "$RADIO_PATCHED_SHA" ]; then
        fail "Missing radio rollback library"
    fi

    if [ "$MODE" != uninstall ] && [ "$RADIO_LIVE_SHA" = "$RADIO_STOCK_SHA" ]; then
        [ -s "$PKG_DIR/payload/patch.txt" ] || fail "Missing radio patch manifest"
        radio_build_candidate
    fi
    radio_prepare_write
}

pkg_radio_install() {
    local candidate stage
    if [ "$RADIO_LIVE_SHA" = "$RADIO_PATCHED_SHA" ]; then
        log "Radio patch already installed"
        progress 100 "Radio patch already installed"
        return 0
    fi

    candidate=$TMP
    stage=$(mktemp "${RADIO_LIBRARY%/*}/.radio-autoplay.XXXXXX") ||
        fail "Cannot stage MMUI System library"
    if ! cp -p "$candidate" "$stage" ||
        [ "$(radio_sha "$stage")" != "$RADIO_PATCHED_SHA" ]; then
        rm -f "$stage"
        fail "Cannot verify staged MMUI System library"
    fi
    rm -f "$candidate"
    TMP=$stage

    if [ ! -e "$RADIO_BACKUP" ]; then
        # Same filesystem. The original inode stays intact while the library is replaced.
        ln "$RADIO_LIBRARY" "$RADIO_BACKUP" || fail "Cannot save radio rollback library"
    fi
    sync
    mv -f "$TMP" "$RADIO_LIBRARY" || fail "Cannot replace the MMUI System library"
    TMP=
    log "Installed Radio Autoplay patch"
    progress 100 "Radio Autoplay patch installed"
}

pkg_radio_uninstall() {
    if [ "$RADIO_LIVE_SHA" = "$RADIO_PATCHED_SHA" ]; then
        mv -f "$RADIO_BACKUP" "$RADIO_LIBRARY" || fail "Cannot restore the original MMUI System library"
    elif [ -e "$RADIO_BACKUP" ]; then
        rm -f "$RADIO_BACKUP" || fail "Cannot remove unused radio backup"
    fi
    log "Original MMUI System library verified"
    progress 100 "Original Mazda radio behavior restored"
}
