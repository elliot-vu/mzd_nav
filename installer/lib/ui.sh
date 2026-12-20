#!/bin/sh
# Full-screen UI (secondary Opera + loopback helper), surface guard, fallback popup, menu.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
# ==============================================================================
# Full-screen UI: secondary Opera (own RAM profile) over the car GUI + loopback bridge installer_ui.
# Pattern only; nothing from MZD Tweaks is touched. Every failure -> UI_MODE stays 0 -> jci-dialog flow.
# ==============================================================================
native_surface() { # 9 = normal GUI, 10 = secondary (our page)
    [ -z "$UI_DIR" ] || [ ! -d "$UI_DIR" ] || date +%s > "$UI_DIR/own" 2>/dev/null
    /usr/bin/dbus-send --address=unix:path=/tmp/dbus_hmi_socket --type=method_call --print-reply \
        --reply-timeout=2000 --dest=com.jci.nativeguictrl /com/jci/nativeguictrl \
        com.jci.nativeguictrl.SetRequiredSurfaces "string:$1" int16:0
}
ui_guard_stop() { # FIRST thing in ui_stop: kill guard subshell + its dbus-monitor (no orphans)
    [ -z "$UI_GUARD" ] || kill "$UI_GUARD" 2>/dev/null || :
    if [ -n "$UI_DIR" ] && [ -f "$UI_DIR/mon.pid" ]; then
        read -r _gm < "$UI_DIR/mon.pid" 2>/dev/null
        case "$_gm" in ''|*[!0-9]*) ;; *) kill "$_gm" 2>/dev/null || : ;; esac
    fi
    UI_GUARD=""
    ui_popup_kill
}
ui_popup_kill() { # close the fallback popup (dialog process + native dialog), idempotent
    [ -n "$UI_DIR" ] && [ -f "$UI_DIR/popup.pid" ] || return 0
    read -r _pk < "$UI_DIR/popup.pid" 2>/dev/null
    case "$_pk" in ''|*[!0-9]*) ;; *) kill "$_pk" 2>/dev/null || : ;; esac
    killall -q jci-dialog 2>/dev/null || :
    rm -f "$UI_DIR/popup.pid" "$UI_DIR/popup.res" "$UI_DIR/nograb" 2>/dev/null || :   # popup closed: the helper grabs the commander again
}
ui_popup_text() { # current state from the UI status file -> kind|text (kind: menu, run, done)
    _ps=""; _pp=""; _pst=""; _pa=""
    [ -f "$UI_STATUS" ] || return 1
    _ps=$(sed -n 's/^state=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pp=$(sed -n 's/^pct=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pst=$(sed -n 's/^step=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pa=$(sed -n 's/^action=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    case "$_pa" in uninstall) _pv=Uninstall ;; logs) _pv="Save Logs" ;; update) _pv=Update ;; *) _pv=Install ;; esac
    case "$_ps" in
        menu|home) echo "menu|Installer is waiting for your choice." ;;
        running) case "$_pp" in ''|*[!0-9]*) _pp=0 ;; esac
                 echo "run|$_pv: ${_pp}% $_pst" ;;
        done) case "$_pa" in logs) echo "done|Logs saved." ;; *) echo "done|$_pv complete. Reboot to apply." ;; esac ;;
        *) return 1 ;;
    esac
}
# Fallback popup: native jci-dialog (drawn by the Mazda GUI, stays above CarPlay). Result via $UI_DIR/popup.res.
ui_popup_show() { # $1 = kind|text; runs the dialog in a background subshell, never blocks the install
    [ -x /jci/tools/jci-dialog ] || { log "UI: popup skipped (no jci-dialog)"; return 1; }
    _pk=${1%%|*}; _pt=${1#*|}; rm -f "$UI_DIR/popup.res" 2>/dev/null
    : > "$UI_DIR/nograb" 2>/dev/null || :   # the native dialog needs the commander: the helper drops its exclusive grab (<= ~0.5 s)
    (
        case "$_pk" in
            menu) /jci/tools/jci-dialog --question --title="$MOD_NAME" --text="$_pt" --ok-label="Show installer" --cancel-label="Exit installer" & ;;
            run) /jci/tools/jci-dialog --question --title="$MOD_NAME" --text="$_pt" --ok-label="Show installer" --cancel-label="Dismiss" & ;;
            *) /jci/tools/jci-dialog --info --title="$MOD_NAME" --text="$_pt" --no-cancel & ;;
        esac
        _pdp=$!
        echo "$_pdp" > "$UI_DIR/popup.pid"
        wait "$_pdp"; _prc=$?
        echo "$_pk $_prc" > "$UI_DIR/popup.res.tmp" && mv -f "$UI_DIR/popup.res.tmp" "$UI_DIR/popup.res"
    ) >/dev/null 2>&1 &
    log "UI: fallback popup shown: $_pt"
    return 0
}
# Surface guard: if something else (e.g. CarPlay connecting) takes the screen, put surface 10 back.
# Event-driven via dbus-monitor when present + a 5 s safety re-assert. Rate-limited / backs off on ping-pong.
ui_guard_loop() { # runs in a background subshell
    _gmon="$UI_DIR/mon.out"; _gn=0; _gw0=0; _gwc=0; _gbk=0; _gown=0; _gmp=""
    _glast=$(date +%s); _greass=0; _gpend=0; _gpt=0; _gpop=0; _gtrig=0
    : > "$_gmon"
    if [ -x /usr/bin/dbus-monitor ]; then
        /usr/bin/dbus-monitor --address unix:path=/tmp/dbus_hmi_socket \
            "type='method_call',interface='com.jci.nativeguictrl',member='SetRequiredSurfaces'" > "$_gmon" 2>/dev/null &
        _gmp=$!
        echo "$_gmp" > "$UI_DIR/mon.pid"
        trap 'kill "$_gmp" 2>/dev/null; exit 0' 15
    fi
    while [ -d "$UI_DIR" ]; do
        sleep 1 2>/dev/null || :
        _gnow=$(date +%s); _gforeign=0
        if [ -s "$_gmon" ]; then
            _gargs=$(tail -n +$((_gn + 1)) "$_gmon" 2>/dev/null | sed -n 's/^ *string "\(.*\)"$/\1/p')
            _gn=$(wc -l < "$_gmon" 2>/dev/null | tr -d ' ')
            [ ! -f "$UI_DIR/own" ] || read -r _gown < "$UI_DIR/own" 2>/dev/null
            for _ga in $_gargs; do
                [ "$_ga" != 10 ] || continue
                [ $((_gnow - _gown)) -gt 2 ] || continue   # echo of our own call
                log "UI: surface guard: other request \"$_ga\""
                _gforeign=1; _gpend=1
                # lost the fight: a foreign request within 5 s after our own re-assert
                [ "$_greass" -le 0 ] || [ $((_gnow - _greass)) -gt 5 ] || _gtrig=1
                if [ $((_gnow - _gw0)) -gt 60 ]; then _gw0=$_gnow; _gwc=0; fi
                _gwc=$((_gwc + 1))
                if [ "$_gwc" -gt 10 ] && [ "$_gbk" = 0 ]; then _gbk=1; log "UI: surface guard: >10 foreign requests/60 s, backing off to 15 s"; _gtrig=1; fi
            done
        fi
        _gint=3; _gtmo=5
        if [ "$_gbk" = 1 ]; then _gint=15; _gtmo=15; fi
        if [ "$_gforeign" = 1 ] || [ $((_gnow - _glast)) -ge "$_gtmo" ]; then
            [ $((_gnow - _glast)) -ge "$_gint" ] || continue
            native_surface 10 >/dev/null 2>&1 || :
            _glast=$(date +%s)
            [ "$_gpend" != 1 ] || { _greass=$_glast; _gpend=0; }
        fi
        # popup result (Show installer / Exit installer)
        if [ "$_gpop" = 1 ] && [ -f "$UI_DIR/popup.res" ]; then
            read -r _gpk _gprc < "$UI_DIR/popup.res" 2>/dev/null
            rm -f "$UI_DIR/popup.res" "$UI_DIR/popup.pid" "$UI_DIR/nograb" 2>/dev/null; _gpop=0
            if [ "$_gpk" != done ] && [ "$_gprc" = 0 ]; then
                log "UI: popup: show installer"
                _gw0=$_gnow; _gwc=0; _gbk=0; _greass=0; _gtrig=0
                native_surface 10 >/dev/null 2>&1 || :
                _glast=$(date +%s)
            elif [ "$_gpk" = menu ] && [ "$_gprc" = 1 ]; then
                log "UI: popup: exit installer"
                [ -z "$UI_REQ" ] || echo exit > "$UI_REQ" 2>/dev/null || :
            fi
        fi
        if [ "$_gtrig" = 1 ]; then
            _gtrig=0
            if [ "$_gpop" = 0 ] && [ $((_gnow - _gpt)) -ge 30 ]; then
                _gpx=$(ui_popup_text) && ui_popup_show "$_gpx" && { _gpop=1; _gpt=$_gnow; }
            fi
        fi
    done
}
ui_guard_start() {
    ui_guard_loop &
    UI_GUARD=$!
}
ui_stop() {
    ui_guard_stop
    if [ -n "$UI_OPERA" ]; then
        native_surface 9 >/dev/null 2>&1 || :
        kill "$UI_OPERA" 2>/dev/null || :
    fi
    [ -z "$UI_HELPER" ] || kill "$UI_HELPER" 2>/dev/null || :
    if [ -n "$UI_OPERA" ]; then
        sleep 1
        kill -0 "$UI_OPERA" 2>/dev/null && kill -9 "$UI_OPERA" 2>/dev/null || :
        native_surface 9 >/dev/null 2>&1 || :
    fi
    [ -z "$UI_DIR" ] || rm -rf "$UI_DIR" 2>/dev/null || :
    UI_DIR=""; UI_OPERA=""; UI_HELPER=""; UI_LOG=""; UI_REQ=""; UI_MODE=0; UI_STATUS="$UI_KEEP"
}
ui_req_take() { # consume the request file written by the helper; REQ = its word
    [ -n "$UI_REQ" ] && [ -f "$UI_REQ" ] || return 1
    REQ=$(cat "$UI_REQ" 2>/dev/null); rm -f "$UI_REQ"
    case "$REQ" in
        install|update|uninstall|logs|logs-all|reboot|later|exit|yes|no|back) return 0 ;;
        open-*) _ri=${REQ#open-}
                case "$_ri" in ''|*[!a-z0-9]*) return 1 ;; esac
                [ "${#_ri}" -le 12 ] && return 0 ;;
    esac
    log "UI: invalid request '$REQ' dropped"
    return 1
}
ui_wait_req() { # ui_wait_req <word> <max seconds>: wait for that page request (or the helper dying)
    _uw=$(date +%s)
    while :; do
        if ui_req_take; then [ "$REQ" = "$1" ] && return 0; log "UI: request '$REQ' dropped (waiting for '$1')"; fi
        kill -0 "$UI_HELPER" 2>/dev/null || return 1
        [ $(( $(date +%s) - _uw )) -lt "$2" ] || return 1
        ui_wait
    done
}
# ui_start = ui_launch (stage files, start helper + secondary Opera, status state=loading; does NOT wait for the page) +
# ui_finish (wait for the page, take surface 10). run.sh runs pkg_scan between the two, so the scan overlaps Opera's boot.
UI_LAUNCHED=0
ui_launch() {
    _uk=$UI_STATUS
    [ "${HUD_NO_UI:-0}" != 1 ] || return 1
    # Hand-over from the previous action ("Reboot later"): the same page/helper/opera keep running, this fresh process
    # (clean globals) just adopts them (the old process already wrote home before handing over). Anything dead -> normal start below.
    if [ "${HUD_UI_RESUME:-}" = 1 ] && [ -n "${HUD_UI_DIR:-}" ] && [ -d "$HUD_UI_DIR" ] && kill -0 "${HUD_UI_HELPER:-0}" 2>/dev/null && kill -0 "${HUD_UI_OPERA:-0}" 2>/dev/null; then
        UI_DIR=$HUD_UI_DIR; UI_STATUS="$UI_DIR/status"; UI_REQ="$UI_DIR/req"; UI_LOG="$UI_DIR/tail.log"
        UI_HELPER=$HUD_UI_HELPER; UI_OPERA=$HUD_UI_OPERA; UI_GUARD=${HUD_UI_GUARD:-}; UI_MODE=1
        HUD_UI_RESUME=""; unset HUD_UI_RESUME HUD_UI_DIR HUD_UI_HELPER HUD_UI_OPERA HUD_UI_GUARD
        # NOT deleting $UI_REQ: the previous process already showed home, so a request pressed meanwhile (open-<id>, Reboot now ...)
        # is picked up by ui_home. Nothing between here and ui_home writes a state or takes a request.
        ST_RESUME=1; UI_LAUNCHED=1
        return 0
    fi
    [ -x /jci/opera/opera ] && [ -d /jci/opera/opera_home ] && [ -x /usr/bin/dbus-send ] || return 1
    [ -S "/tmp/${WAYLAND_DISPLAY:-wayland-0}" ] || return 1
    for _uf in installer_ui ui_index.html ui.css ui.js; do
        [ -f "$UIPAY/$_uf" ] && [ -s "$UIPAY/$_uf" ] || { log "UI: payload $_uf missing/corrupt -> classic menu"; return 1; }
    done
    ( APP="$UIPAY"; SUMS="$UIPAY/checksums.txt"; SV_STRICT=1; sums_verify installer_ui ui_index.html ui.css ui.js ) >/dev/null || { log "UI: payload checksum mismatch -> classic menu"; return 1; }
    UI_DIR=$(mktemp -d /tmp/hudui.XXXXXX 2>/dev/null) || return 1
    UI_STATUS="$UI_DIR/status"; UI_REQ="$UI_DIR/req"; UI_LOG="$UI_DIR/tail.log"
    mkdir "$UI_DIR/www" && cp "$UIPAY/installer_ui" "$UI_DIR/installer_ui" && chmod 755 "$UI_DIR/installer_ui" &&
        cp "$UIPAY/ui_index.html" "$UI_DIR/www/index.html" && cp "$UIPAY/ui.css" "$UIPAY/ui.js" "$UI_DIR/www/" &&
        cp -R /jci/opera/opera_home "$UI_DIR/opera-home" || { log "UI: cannot stage files"; ui_stop; UI_STATUS=$_uk; return 1; }
    : > "$UI_LOG"
    UI_STATE=loading; FEATURE=""; UI_FEATS=""; UI_MSG="Checking packages"; ui_write; UI_MSG=""
    "$UI_DIR/installer_ui" --www "$UI_DIR/www" --status "$UI_STATUS" --req "$UI_REQ" --log "$UI_LOG" \
        --port-file "$UI_DIR/port" --nograb "$UI_DIR/nograb" --probe "$MYDIR/logs/input-probe.log" --idle 900 > "$UI_DIR/helper.log" 2>&1 &
    UI_HELPER=$!
    _un=0
    while [ ! -s "$UI_DIR/port" ] && [ "$_un" -lt 75 ]; do ui_wait "$UI_DIR/port" 200; _un=$((_un + 1)); kill -0 "$UI_HELPER" 2>/dev/null || break; done
    read -r _uport _utok < "$UI_DIR/port" 2>/dev/null
    case "$_uport" in ''|*[!0-9]*) log "UI: helper did not start"; ui_stop; UI_STATUS=$_uk; return 1 ;; esac
    case "$_utok" in ''|*[!0-9a-f]*) log "UI: bad helper token"; ui_stop; UI_STATUS=$_uk; return 1 ;; esac
    (
        export XDG_RUNTIME_DIR=/tmp WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}" WAYLAND_IVI_SURFACE_ID=2
        export OPERA_DIR=/jci/opera/opera_dir OPERA_FONTS=/jci/fonts/CHN FREETYPE_FONT_SET=YES
        export JCI_HMI_BUS=unix:path=/tmp/dbus_hmi_socket JCI_SERVICE_BUS=unix:path=/tmp/dbus_service_socket
        export DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/dbus_hmi_socket DBUS_STARTER_ADDRESS=unix:path=/tmp/dbus_hmi_socket
        export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/tmp/dbus_service_socket
        export LD_LIBRARY_PATH="/jci/lib:/jci/opera/3rdpartylibs/freetype:/usr/lib/imx-mm/audio-codec:/usr/lib/imx-mm/parser:/data_persist/dev/lib:${LD_LIBRARY_PATH:-}"
        export OPERA_HOME="$UI_DIR/opera-home/"
        cd /jci/opera || exit 1
        exec /jci/opera/opera --secondary --noWatchdogs -u "http://127.0.0.1:$_uport/index.html?t=$_utok"
    ) > "$UI_DIR/opera.log" 2>&1 &
    UI_OPERA=$!
    UI_LAUNCHED=1
    ucs 2>/dev/null; ST_LAUNCH=$ST_CS
    return 0
}
ui_finish() { # after ui_launch: wait for the page, put surface 10 up, start the guard. rc 1 = UI failed (stopped; classic flow)
    [ "$UI_LAUNCHED" = 1 ] || return 1
    if [ "$ST_RESUME" = 1 ]; then log "UI: resumed after previous action"; return 0; fi
    _un=0
    while [ ! -f "$UI_REQ.ready" ]; do
        kill -0 "$UI_OPERA" 2>/dev/null && kill -0 "$UI_HELPER" 2>/dev/null || { log "UI: opera/helper exited early"; ui_stop; UI_LAUNCHED=0; return 1; }
        [ "$_un" -lt 75 ] || { log "UI: page not ready in 15 s"; ui_stop; UI_LAUNCHED=0; return 1; }
        ui_wait "$UI_REQ.ready" 200; _un=$((_un + 1))
    done
    ucs 2>/dev/null; ST_PAGE=$ST_CS
    log "UI: page ready"
    native_surface 10 >/dev/null 2>&1 || { log "UI: cannot show surface"; ui_stop; UI_LAUNCHED=0; return 1; }
    UI_MODE=1
    ui_guard_start
    ucs 2>/dev/null; ST_SHOWN=$ST_CS
    log "UI: started (surface 10)"
    return 0
}
ui_start() { ui_launch && ui_finish; }
ui_menu() { # wait for the page's choice -> MODE (or exit); helper/opera death -> classic menu
    UI_STATE=menu; UI_ACTION=""; ui_write
    _um=$(date +%s)
    while :; do
        if ui_req_take; then
            case "$REQ" in
                install|update) pkg_action_ok install && MODE=$ACT_MODE ;;
                uninstall) pkg_action_ok uninstall && MODE=uninstall ;;
                logs) pkg_action_ok logs && MODE=logs ;;
                back) log "UI: back to home"; FEATURE=""; return 0 ;;
                exit) exit 0 ;;
                *) log "UI: request '$REQ' dropped (menu)" ;;
            esac
            [ -n "$MODE" ] || case "$REQ" in install|update|uninstall|logs) log "UI: request '$REQ' refused (not offered by this package)" ;; esac
            if [ -n "$MODE" ]; then
                # Answer the page IMMEDIATELY (before remount/log/lock work) so it never falls back to the menu.
                log "UI: request taken: $REQ -> $MODE"
                UI_ACTION=$MODE; UI_STATE=running; UI_PCT=0; UI_STEP="Starting"; UI_MSG=""; UI_STEPS=""; UI_STEPI=0; ui_write
                return 0
            fi
        fi
        if ! kill -0 "$UI_HELPER" 2>/dev/null || ! kill -0 "$UI_OPERA" 2>/dev/null; then
            log "UI: helper/opera died -> classic menu"; ui_stop; return 0
        fi
        [ $(( $(date +%s) - _um )) -lt 900 ] || exit 0
        ui_wait
    done
}
