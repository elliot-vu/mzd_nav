#!/bin/sh
# Package "nav": per-service wrappers (usercfg, navigation_hud_svc, drive_assist_svc, btle_svc, health_svc) over the
# framework svc_* helpers (lib/svc.sh), plus the usercfg config seed.
# Sourced by package.sh (pkg_nav_load) after the checksum check (definitions only). Do not run directly.
uc_count() { svc_count "$UC_MARK" "$1"; }
uc_edit() { svc_edit "$UC_MARK" "$UCBIN" usercfg "$1" "$2"; }
uc_apply_edit() { svc_apply_edit "$UC_MARK" "$UCBIN" usercfg "$1" "$2"; }
uc_backup_conf() { svc_backup_conf "$UCBAK" "$1"; }
nh_count() { svc_count "$NH_MARK" "$1"; }
nh_edit() { svc_edit "$NH_MARK" "$NHBIN" navigation_hud_svc "$1" "$2"; }
nh_apply_edit() { svc_apply_edit "$NH_MARK" "$NHBIN" navigation_hud_svc "$1" "$2"; }
nh_backup_conf() { svc_backup_conf "$NHBAK" "$1"; }
da_count() { svc_count "$DA_MARK" "$1"; }
da_edit() { svc_edit "$DA_MARK" "$DABIN" drive_assist_svc "$1" "$2"; }
da_apply_edit() { svc_apply_edit "$DA_MARK" "$DABIN" drive_assist_svc "$1" "$2"; }
da_backup_conf() { svc_backup_conf "$DABAK" "$1"; }
bs_count() { svc_count "$BS_MARK" "$1"; }
bs_edit() { svc_edit "$BS_MARK" "$BSBIN" btle_svc "$1" "$2"; }
bs_apply_edit() { svc_apply_edit "$BS_MARK" "$BSBIN" btle_svc "$1" "$2"; }
bs_backup_conf() { svc_backup_conf "$BSBAK" "$1"; }
hs_count() { svc_count "$HS_MARK" "$1"; }
hs_edit() { svc_edit "$HS_MARK" "$HSBIN" health_svc "$1" "$2"; }
hs_apply_edit() { svc_apply_edit "$HS_MARK" "$HSBIN" health_svc "$1" "$2"; }
hs_backup_conf() { svc_backup_conf "$HSBAK" "$1"; }
# Config: keep the new file; else migrate the legacy one (copy, legacy untouched); else defaults. Atomic.
uc_config_install() {
    [ -s "$UCDIR/config" ] && return 0
    _t=$(mktemp "$UCDIR/.config.XXXXXX") || fail "Cannot stage $UCDIR/config"
    TMP="$_t"
    if [ -s "$MOD_DIR/config" ] && [ ! -L "$MOD_DIR/config" ]; then
        cp -f "$MOD_DIR/config" "$_t" || fail "Cannot migrate config"
        log "Migrated $MOD_DIR/config -> $UCDIR/config"
    else
        printf 'enabled=1\nsource=waze\nlanes=1\nautostreet=0\n' > "$_t" || fail "Cannot write default config"
    fi
    sync
    mv -f "$_t" "$UCDIR/config" || fail "Cannot place $UCDIR/config"
    TMP=""
}
