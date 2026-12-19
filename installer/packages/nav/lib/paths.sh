#!/bin/sh
# Package "nav": paths, constants and the REQUIRED/OPTIONAL payload lists.
# Sourced by package.sh (pkg_nav_load) after the checksum check (definitions only). Do not run directly.
# --- Paths on Mazda CMU ---
CPHUD_DIR=/data_persist/cp-hud-mod
CPHUD_HOOK="$CPHUD_DIR/libpatch-blmjcicarplay.so"
CPHUD_SRC="$APP/bin/libpatch-blmjcicarplay.so"
MASTER=/etc/devmgr_config_master.xml

BDIR=/data_persist/btle_shim
HLDIR=/data_persist/hudlogs   # persistent logs of every component (kept until the user confirms deletion)
BLIB="$BDIR/libbtle_shim.so"
BBAK="$BDIR/backup"
BTLE_LEGACY=/data_persist/cp-hud-mod/libbtle_shim.so
BTLE_MARK='<!--btle_shim-->'
CONFS="/jci/sm/sm.conf /jci/sm/sm_WCP.conf"

UCDIR=/data_persist/usercfg
UCBIN="$UCDIR/usercfg"
UCBAK="$UCDIR/backup"
UC_MARK='<!--usercfg-->'
NHDIR=/data_persist/navigation_hud_svc
NHBIN="$NHDIR/navigation_hud_svc"
NHBAK="$NHDIR/backup"
NH_MARK='<!--navigation_hud_svc-->'
DADIR=/data_persist/drive_assist_svc
DABIN="$DADIR/drive_assist_svc"
DABAK="$DADIR/backup"
DA_MARK='<!--drive_assist_svc-->'
BSDIR=/data_persist/btle_svc
BSBIN="$BSDIR/btle_svc"
BSBAK="$BSDIR/backup"
BS_MARK='<!--btle_svc-->'
HSDIR=/data_persist/health_svc
HSBIN="$HSDIR/health_svc"
HSBAK="$HSDIR/backup"
HS_MARK='<!--health_svc-->'
GUIDIR=/jci/gui/apps/syshealth
SYSAPP=/jci/gui/apps/system/js/systemApp.js
MOD_DIR=/data_persist/splimd
SETROW="$MOD_DIR/settings-row.sh"
APPSMENU="$MOD_DIR/apps-menu.sh"
ALERT_BACKUP=/data_persist/mazda-hud-speed-alert.backup
AUTORUN_DIR=/data_persist/dev/bin
AUTORUN="$AUTORUN_DIR/autorun"
VEHJS=/jci/gui/apps/vehsettings/js/vehsettingsApp.js
OUTFILE=/data_persist/splim
CPHUD_BAK=/data_persist/libpatch-blmjcicarplay.so.bak_presplimd

REQUIRED="data/vn_speed_waze.idx scripts/settings-row.sh bin/libpatch-blmjcicarplay.so bin/libbtle_shim.so bin/usercfg bin/navigation_hud_svc bin/drive_assist_svc bin/btle_svc bin/health_svc scripts/apps-menu.sh"
OPTIONAL="syshealth/syshealth.tar data/vn_lanes_waze.idx data/vn_speed_hkt.idx data/vn_lanes_hkt.idx"

MOD_NAME="Mazda HUD (CarPlay + Speed Limit)"
