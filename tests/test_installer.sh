#!/bin/sh
# Sandbox test cho installer/run.sh (khong can xe). Xem CLAUDE.md muc "Test".
# Menu dieu khien qua fallback terminal (1=Install/Update 2=Uninstall 3=Save Logs).
# KHONG bao phu: jci-dialog GUI, busybox that, ro-remount that, reboot that, bds/jciCARPLAY thuc,
# vat ly xe; vehsettingsApp.js that (khoa md5) - chi kiem "khong va khi firmware lech".
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
RUN="$ROOT/installer/run.sh"
SETROW="$ROOT/scripts/settings-row.sh"
SB=$(mktemp -d "${TMPDIR:-/tmp}/instest.XXXXXX") || exit 1
SB=$(cd "$SB" && pwd -P)
HUD_REBOOT_WAIT=2; export HUD_REBOOT_WAIT   # reboot_now waits this long (default 30 s) for the shutdown to kill it
trap 'rm -rf "$SB"' EXIT INT TERM
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); }
bad() { FAIL=$((FAIL+1)); echo "FAIL: $1"; }
eq()  { [ "$2" = "$3" ] && ok || bad "$1: got '$2' want '$3'"; }
has() { grep -qF -- "$2" "$3" 2>/dev/null && ok || bad "$1: thieu '$2' trong $3"; }
hasnt() { grep -qF -- "$2" "$3" 2>/dev/null && bad "$1: con '$2' trong $3" || ok; }
cnt() { grep -cF -- "$1" "$2" 2>/dev/null; }

LIBSRC="$ROOT/installer/lib"; PKGSRC="$ROOT/installer/packages"; OPTSRC="$PKGSRC/optimizer"; NAVLIBSRC="$PKGSRC/nav/lib"
sh -n "$RUN" && ok || bad "sh -n run.sh"
if command -v dash >/dev/null 2>&1; then dash -n "$RUN" && ok || bad "dash -n run.sh"; fi
for m in "$LIBSRC"/*.sh "$NAVLIBSRC"/*.sh; do
    sh -n "$m" && ok || bad "sh -n $m"
    if command -v dash >/dev/null 2>&1; then dash -n "$m" && ok || bad "dash -n $m"; fi
done

DP="$SB/data_persist"; JCI="$SB/jci"; ETC="$SB/etc"; USB="$SB/usb"
HOOK="$DP/cp-hud-mod/libpatch-blmjcicarplay.so"
NAPP="$USB/packages/nav/app"
mkdir -p "$SB/tmp" "$DP" "$JCI/sm" "$JCI/gui/apps/vehsettings/js" "$ETC" "$NAPP"

# ---------- run.sh da sandbox hoa
{
cat <<'SHIM'
mount() { return 0; }
hwclock() { return 0; }
sync() { return 0; }
sleep() { return 0; }
setsid() { return 0; }
pkill() { return 0; }
killall() { return 0; }
reboot() { echo reboot >> "$REBOOT_LOG"; return 0; }
readlink() { [ "$1" = -f ] && shift; (cd "$(dirname "$1")" 2>/dev/null && printf '%s/%s\n' "$(pwd -P)" "$(basename "$1")"); }
SHIM
sed -e "s#/data_persist#$DP#g" -e "s#/jci/sm#$JCI/sm#g" -e "s#/jci/gui#$JCI/gui#g" \
    -e "s#/jci/tools#$JCI/tools#g" -e "s#/etc/devmgr#$ETC/devmgr#g" -e "s#/tmp/#$SB/tmp/#g" "$RUN"
} > "$USB/run.sh"
# lib/*.sh: cung bo sed duong dan (module nam tren USB canh run.sh); checksums.txt cua lib tinh lai sau moi lan sua
SEDP() { sed -e "s#/data_persist#$DP#g" -e "s#/jci/sm#$JCI/sm#g" -e "s#/jci/gui#$JCI/gui#g" \
    -e "s#/jci/tools#$JCI/tools#g" -e "s#/etc/devmgr#$ETC/devmgr#g" -e "s#/jci/version.ini#$JCI/version.ini#g" \
    -e "s#/proc/self/mountinfo#$SB/mountinfo#g" -e "s#/tmp/#$SB/tmp/#g" "$1"; }
dsums() { # dsums <dir> <names...>: checksums.txt (md5 size name) of the listed files
    d=$1; shift; : > "$d/checksums.txt"
    for f in "$@"; do printf '%s %s %s\n' "$(md5sum "$d/$f" | awk '{print $1}')" "$(wc -c < "$d/$f" | tr -d ' ')" "$f" >> "$d/checksums.txt"; done; }
libsums() { dsums "$USB/lib" $(cd "$USB/lib" && ls *.sh); }
mklib() { # framework lib + ui dir + packages (nav lib/optimizer included; nav/app is preserved)
    rm -rf "$USB/lib"; mkdir -p "$USB/lib"
    for m in "$LIBSRC"/*.sh; do SEDP "$m" > "$USB/lib/$(basename "$m")"; done
    libsums
    mkdir -p "$USB/ui"
    mkpkg
}
pkgsums() { # checksums.txt of 1 package (package.conf + package.sh only, like make checksums)
    d="$USB/packages/$1"; : > "$d/checksums.txt"
    for f in $(cd "$d" && find . -maxdepth 1 -type f ! -name checksums.txt | sed 's#^\./##' | sort); do
        printf '%s %s %s\n' "$(md5sum "$d/$f" | awk '{print $1}')" "$(wc -c < "$d/$f" | tr -d ' ')" "$f" >> "$d/checksums.txt"; done
}
navlibsums() { dsums "$USB/packages/nav/lib" $(cd "$USB/packages/nav/lib" && ls *.sh); }
mkpkg() { # installer/packages/$PKGS (default: nav; set PKGS="nav optimizer radio" to select) -> $USB/packages (same path seds), checksums recomputed; nav/app kept
    [ ! -d "$NAPP" ] || { rm -rf "$SB/app.keep"; mv "$NAPP" "$SB/app.keep"; }
    rm -rf "$USB/packages"; mkdir -p "$USB/packages"
    for pd in "$PKGSRC"/*/; do
        n=$(basename "$pd"); case " ${PKGS:-nav} " in *" $n "*) ;; *) continue;; esac; mkdir -p "$USB/packages/$n"
        for m in "$pd"*; do
            [ -f "$m" ] || continue
            [ "$(basename "$m")" = checksums.txt ] && continue
            SEDP "$m" > "$USB/packages/$n/$(basename "$m")"
        done
        pkgsums "$n"
    done
    mkdir -p "$USB/packages/nav/lib"
    for m in "$NAVLIBSRC"/*.sh; do SEDP "$m" > "$USB/packages/nav/lib/$(basename "$m")"; done
    navlibsums
    [ ! -d "$SB/app.keep" ] || mv "$SB/app.keep" "$NAPP"
}
mklib
REBOOT_LOG="$SB/reboots"; export REBOOT_LOG
grep -q "$DP" "$USB/packages/nav/lib/paths.sh" && ok || bad "sed sandbox"

# ---------- fixture he thong
mkconf() {
cat > "$1" <<'C'
<services>
    <service name="jciCARPLAY" path="/jci/bin/jciCARPLAY" reset_board="yes">
            <environ_var env_name="FOO" env_value="1"/>
    </service>
    <service name="other" path="/jci/bin/other">
            <environ_var env_name="LD_PRELOAD" env_value="/x/keep.so"/>
    </service>
    <service name="bds" path="/usr/bin/bds">
            <environ_var env_name="BAR" env_value="2"/>
    </service>
</services>
C
}
mkmaster() { printf '<cfg>\n<name>NaviSupported</name><value>FALSE</value>\n</cfg>\n' > "$ETC/devmgr_config_master.xml"; }
mksys() {
    rm -rf "$DP" "$JCI/sm" "$ETC"; mkdir -p "$DP" "$JCI/sm" "$ETC" "$JCI/gui/apps/vehsettings/js" "$JCI/gui/apps/system/js"
    echo "// not the real systemApp.js" > "$JCI/gui/apps/system/js/systemApp.js"
    mkconf "$JCI/sm/sm.conf"; mkconf "$JCI/sm/sm_WCP.conf"; mkmaster
    echo "// not the real vehsettingsApp.js" > "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js"
    rm -rf "$USB/logs" "$SB/reboots" "$SB/tmp/mazda-hud-installer.lock"
}
mkpayload() {
    rm -rf "$NAPP"; mkdir -p "$NAPP/bin" "$NAPP/scripts" "$NAPP/syshealth" "$NAPP/data"
    echo "fake-hud-so-v1" > "$NAPP/bin/libpatch-blmjcicarplay.so"
    echo "fake-btle-so-v1" > "$NAPP/bin/libbtle_shim.so"
    printf '#!/bin/sh\necho fake-usercfg-v1\n' > "$NAPP/bin/usercfg"
    printf '#!/bin/sh\necho fake-navhud-v1\n' > "$NAPP/bin/navigation_hud_svc"
    printf '#!/bin/sh\necho fake-da-v1\n' > "$NAPP/bin/drive_assist_svc"
    printf '#!/bin/sh\necho fake-bs-v1\n' > "$NAPP/bin/btle_svc"
    printf '#!/bin/sh\necho fake-hs-v1\n' > "$NAPP/bin/health_svc"
    cp "$SETROW" "$NAPP/scripts/settings-row.sh"
    cp "$(dirname "$SETROW")/apps-menu.sh" "$NAPP/scripts/apps-menu.sh"
    _gsrc="$SB/gsrc"; rm -rf "$_gsrc"; mkdir -p "$_gsrc/img"
    for g in js css html; do echo "fake-syshealth-$g" > "$_gsrc/syshealth.$g"; done
    echo fake-png > "$_gsrc/img/sign_44.png"; echo fake-png2 > "$_gsrc/img/sign_none_44.png"
    (cd "$_gsrc" && COPYFILE_DISABLE=1 tar -cf "$NAPP/syshealth/syshealth.tar" syshealth.js syshealth.css syshealth.html img/sign_44.png img/sign_none_44.png)
    head -c 4096 /dev/zero > "$NAPP/data/vn_speed_waze.idx"
    head -c 4096 /dev/zero > "$NAPP/data/vn_speed_hkt.idx"
    echo lanes > "$NAPP/data/vn_lanes_waze.idx"
    : > "$NAPP/checksums.txt"
    for f in bin/libpatch-blmjcicarplay.so bin/libbtle_shim.so bin/usercfg bin/navigation_hud_svc bin/drive_assist_svc bin/btle_svc bin/health_svc scripts/settings-row.sh scripts/apps-menu.sh syshealth/syshealth.tar data/vn_speed_waze.idx data/vn_speed_hkt.idx data/vn_lanes_waze.idx; do
        printf '%s %s %s\n' "$(md5sum "$NAPP/$f" | awk '{print $1}')" "$(wc -c < "$NAPP/$f" | tr -d ' ')" "$f" >> "$NAPP/checksums.txt"
    done
    # file phang cu tu ban USB cu (stale) phai bi bo qua: khong duoc doc/cai
    echo stale-flat > "$NAPP/usercfg"; echo stale-flat > "$NAPP/vn_speed_waze.idx"; echo stale > "$NAPP/sign_99.png"
}
runit() { # $1 = lua chon menu; tra ve rc; log: $USB/logs/<mode>.log
    printf '%s\n' "$1" | sh "$USB/run.sh" >"$SB/stdout.txt" 2>"$SB/stderr.txt" </dev/stdin; return $?
}
snap() { # snapshot trang thai he thong (noi dung + cay thu muc)
    { find "$DP" "$JCI" "$ETC" -type d ! -path "*/installer-state*" | sort   # installer-state = framework version record (cleared before the action runs)
      find "$DP" "$JCI" "$ETC" -type f ! -path "*/installer-state*" | sort | while read -r f; do cksum "$f"; done; } 2>/dev/null
}
orig_conf() { mkconf "$SB/orig.conf"; }
orig_conf

# =================== 1. Install tu may sach ===================
mksys; mkpayload
snap0=$(snap)
runit 1; eq "install rc" "$?" 0
for c in sm.conf sm_WCP.conf; do
    f="$JCI/sm/$c"
    eq "$c: hook jciCARPLAY x1" "$(cnt "$HOOK" "$f")" 1
    eq "$c: dong bds hook x1" "$(cnt '<!--btle_shim-->' "$f")" 1
    eq "$c: usercfg marker x2" "$(cnt '<!--usercfg-->' "$f")" 2
    eq "$c: usercfg service x1" "$(cnt 'name="usercfg"' "$f")" 1
    has "$c: usercfg process autorun" 'type="process" name="usercfg" path="'"$DP"'/usercfg/usercfg" autorun="yes"' "$f"
    has "$c: usercfg reset_board no" 'name="usercfg" path="'"$DP"'/usercfg/usercfg" autorun="yes" retry_count="5" reset_board="no"' "$f"
    eq "$c: so luong <service = </service>" "$(grep -c '<service[[:space:]]' "$f")" "$(grep -c '</service[[:space:]]*>' "$f")"
    eq "$c: navhud marker x2" "$(cnt '<!--navigation_hud_svc-->' "$f")" 2
    eq "$c: navhud service x1" "$(cnt 'name="navigation_hud_svc"' "$f")" 1
    has "$c: navhud process autorun" 'name="navigation_hud_svc" path="'"$DP"'/navigation_hud_svc/navigation_hud_svc" autorun="yes" retry_count="5" reset_board="no"' "$f"
    [ -s "$DP/navigation_hud_svc/backup/$c.orig" ] && ok || bad "$c: thieu navhud backup"
    hasnt "$c: navhud backup sach" 'name="navigation_hud_svc"' "$DP/navigation_hud_svc/backup/$c.orig"
    eq "$c: da marker x2" "$(cnt '<!--drive_assist_svc-->' "$f")" 2
    eq "$c: da service x1" "$(cnt 'name="drive_assist_svc"' "$f")" 1
    has "$c: da process autorun" 'name="drive_assist_svc" path="'"$DP"'/drive_assist_svc/drive_assist_svc" autorun="yes" retry_count="5" reset_board="no"' "$f"
    [ -s "$DP/drive_assist_svc/backup/$c.orig" ] && ok || bad "$c: thieu da backup"
    hasnt "$c: da backup sach" 'name="drive_assist_svc"' "$DP/drive_assist_svc/backup/$c.orig"
    eq "$c: bs marker x2" "$(cnt '<!--btle_svc-->' "$f")" 2
    eq "$c: bs service x1" "$(cnt 'name="btle_svc"' "$f")" 1
    has "$c: bs process autorun" 'name="btle_svc" path="'"$DP"'/btle_svc/btle_svc" autorun="yes" retry_count="5" reset_board="no"' "$f"
    [ -s "$DP/btle_svc/backup/$c.orig" ] && ok || bad "$c: thieu bs backup"
    hasnt "$c: bs backup sach" 'name="btle_svc"' "$DP/btle_svc/backup/$c.orig"
    eq "$c: hs marker x2" "$(cnt '<!--health_svc-->' "$f")" 2
    eq "$c: hs service x1" "$(cnt 'name="health_svc"' "$f")" 1
    has "$c: hs process autorun" 'name="health_svc" path="'"$DP"'/health_svc/health_svc" autorun="yes" retry_count="5" reset_board="no"' "$f"
    [ -s "$DP/health_svc/backup/$c.orig" ] && ok || bad "$c: thieu hs backup"
    hasnt "$c: hs backup sach" 'name="health_svc"' "$DP/health_svc/backup/$c.orig"
    [ -s "$DP/usercfg/backup/$c.orig" ] && ok || bad "$c: thieu usercfg backup"
    hasnt "$c: usercfg backup sach" 'name="usercfg"' "$DP/usercfg/backup/$c.orig"
    has "$c: reset_board no" 'reset_board="no"' "$f"
    has "$c: LD_LIBRARY_PATH them" 'LD_LIBRARY_PATH' "$f"
    has "$c: service khac giu nguyen" '/x/keep.so' "$f"
    cmp -s "$SB/orig.conf" "$DP/$c.bak_precphud" && ok || bad "$c: backup_precphud khac goc"
    # .orig chup SAU khi hook jciCARPLAY (truoc hook bds): khong duoc chua dau vet btle_shim
    hasnt "$c: btle backup .orig sach" libbtle_shim "$DP/btle_shim/backup/$c.orig"
    [ -s "$DP/btle_shim/backup/$c.written.md5" ] && ok || bad "$c: thieu written.md5"
done
has "NaviSupported TRUE" '<value>TRUE</value>' "$ETC/devmgr_config_master.xml"
[ -f "$DP/devmgr_config_master.xml.bak_precphud" ] && ok || bad "thieu backup master"
cmp -s "$NAPP/bin/libpatch-blmjcicarplay.so" "$HOOK" && ok || bad ".so khong duoc cai"
cmp -s "$NAPP/bin/libbtle_shim.so" "$DP/btle_shim/libbtle_shim.so" && ok || bad "btle shim khong duoc cai"
for f in data/vn_speed_waze.idx data/vn_speed_hkt.idx data/vn_lanes_waze.idx scripts/settings-row.sh; do
    cmp -s "$NAPP/$f" "$DP/splimd/${f##*/}" && ok || bad "payload $f khong duoc chep"
done
[ ! -e "$DP/splimd/vn_lanes_hkt.idx" ] && ok || bad "optional vang thi khong duoc tao"
cmp -s "$NAPP/bin/usercfg" "$DP/usercfg/usercfg" && ok || bad "usercfg binary khong duoc cai"
[ -x "$DP/usercfg/usercfg" ] && ok || bad "usercfg khong executable"
cmp -s "$NAPP/bin/navigation_hud_svc" "$DP/navigation_hud_svc/navigation_hud_svc" && ok || bad "navhud binary khong duoc cai"
[ -x "$DP/navigation_hud_svc/navigation_hud_svc" ] && ok || bad "navhud khong executable"
cmp -s "$NAPP/bin/drive_assist_svc" "$DP/drive_assist_svc/drive_assist_svc" && ok || bad "da binary khong duoc cai"
[ -x "$DP/drive_assist_svc/drive_assist_svc" ] && ok || bad "da khong executable"
cmp -s "$NAPP/bin/btle_svc" "$DP/btle_svc/btle_svc" && ok || bad "bs binary khong duoc cai"
[ -x "$DP/btle_svc/btle_svc" ] && ok || bad "bs khong executable"
cmp -s "$NAPP/bin/health_svc" "$DP/health_svc/health_svc" && ok || bad "hs binary khong duoc cai"
[ -x "$DP/health_svc/health_svc" ] && ok || bad "hs khong executable"
[ ! -e "$DP/splimd/health_svc" ] && [ ! -e "$DP/splimd/syshealth.js" ] && ok || bad "hs/gui khong duoc nam trong splimd"
[ -f "$DP/splimd/apps-menu.sh" ] && ok || bad "apps-menu.sh phai nam trong splimd"
# systemApp.js gia (khong phai ban goc) -> apps-menu fail-closed: khong sua file, khong cai GUI
eq "systemApp.js gia khong bi sua" "$(cat "$JCI/gui/apps/system/js/systemApp.js")" "// not the real systemApp.js"
[ ! -e "$JCI/gui/apps/syshealth" ] && ok || bad "GUI khong duoc cai khi systemApp.js khong khop"
[ ! -e "$DP/splimd/btle_svc" ] && ok || bad "bs khong duoc nam trong splimd"
[ ! -e "$DP/splimd/drive_assist_svc" ] && ok || bad "da khong duoc nam trong splimd"
[ ! -e "$DP/splimd/navigation_hud_svc" ] && ok || bad "navhud khong duoc nam trong splimd"
[ ! -e "$DP/splimd/usercfg" ] && ok || bad "usercfg khong duoc nam trong splimd"
[ ! -e "$DP/splimd/config" ] && ok || bad "khong con ghi config o splimd"
eq "config mac dinh" "$(cat "$DP/usercfg/config")" "source=hkt
fallback=1
autostreet=0"
[ -f "$SB/reboots" ] && ok || bad "khong goi reboot"
[ ! -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "lock con sot"
has "log install" "install finished" "$USB/logs/install.log"
has "log startup timing" "startup timing: start=up" "$USB/logs/install.log"
hasnt "settings khong va firmware lech" SplimdSource "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js"
snap_inst=$(snap)
sm_inst=$(cat "$JCI/sm/sm.conf")
# snoop: khong co enable_snoop -> khong co co; co file -> tao co; cai lai khong file -> go co
[ ! -e "$DP/btle_shim/btle_snoop" ] && ok || bad "snoop: khong enable_snoop thi khong duoc co btle_snoop"

# =================== 2. Cai lai (idempotent, giu config) ===================
printf 'source=waze\nfallback=0\nautostreet=1\n' > "$DP/usercfg/config"
rm -f "$SB/reboots"
runit 1; eq "reinstall rc" "$?" 0
has "menu Reinstall (cung version+build)" "Reinstall" "$SB/stdout.txt"
eq "reinstall: sm.conf giu nguyen" "$(cat "$JCI/sm/sm.conf")" "$sm_inst"
eq "reinstall: hook x1" "$(cnt "$HOOK" "$JCI/sm/sm.conf")" 1
eq "reinstall: bds x1" "$(cnt '<!--btle_shim-->' "$JCI/sm/sm_WCP.conf")" 1
eq "reinstall: usercfg marker x2" "$(cnt '<!--usercfg-->' "$JCI/sm/sm.conf")" 2
eq "reinstall: navhud marker x2" "$(cnt '<!--navigation_hud_svc-->' "$JCI/sm/sm.conf")" 2
eq "reinstall: da marker x2" "$(cnt '<!--drive_assist_svc-->' "$JCI/sm/sm.conf")" 2
eq "reinstall: bs marker x2" "$(cnt '<!--btle_svc-->' "$JCI/sm/sm.conf")" 2
eq "reinstall: usercfg service x1" "$(cnt 'name="usercfg"' "$JCI/sm/sm_WCP.conf")" 1
# crash counter cu (3 = PASSTHROUGH) phai bi xoa khi cai lai
echo 3 > "$DP/btle_shim/btle_crash"; echo 1 > "$DP/btle_shim/btle_crash.tmp"; runit 1; eq "crash counter reset rc" "$?" 0
[ ! -e "$DP/btle_shim/btle_crash" ] && [ ! -e "$DP/btle_shim/btle_crash.tmp" ] && ok || bad "reinstall: btle_crash phai bi xoa"
# snoop opt-in: co file -> tao co; bo file -> cai lai go co
: > "$NAPP/enable_snoop"; runit 1; eq "snoop on rc" "$?" 0
[ -f "$DP/btle_shim/btle_snoop" ] && ok || bad "snoop: enable_snoop phai tao co"
rm -f "$NAPP/enable_snoop"; runit 1; eq "snoop off rc" "$?" 0
[ ! -e "$DP/btle_shim/btle_snoop" ] && ok || bad "snoop: thieu enable_snoop phai go co"
eq "reinstall: config giu" "$(cat "$DP/usercfg/config")" "source=waze
fallback=0
autostreet=1"
cmp -s "$SB/orig.conf" "$DP/sm.conf.bak_precphud" && ok || bad "reinstall: backup bi ghi de"
[ -f "$SB/reboots" ] && ok || bad "reinstall khong reboot"
has "log update" "update finished" "$USB/logs/update.log"
# cap nhat payload moi -> .so moi duoc chep
echo "fake-hud-so-v2" > "$NAPP/bin/libpatch-blmjcicarplay.so"
sed '/bin\/libpatch-blmjcicarplay.so$/d' "$NAPP/checksums.txt" > "$SB/ck"
printf '%s %s %s\n' "$(md5sum "$NAPP/bin/libpatch-blmjcicarplay.so" | awk '{print $1}')" "$(wc -c < "$NAPP/bin/libpatch-blmjcicarplay.so" | tr -d ' ')" bin/libpatch-blmjcicarplay.so >> "$SB/ck"
cp "$SB/ck" "$NAPP/checksums.txt"
runit 1; eq "update payload moi rc" "$?" 0
cmp -s "$NAPP/bin/libpatch-blmjcicarplay.so" "$HOOK" && ok || bad ".so khong duoc cap nhat"
eq "update: hook van x1" "$(cnt "$HOOK" "$JCI/sm/sm.conf")" 1
printf '#!/bin/sh\necho fake-usercfg-v2\n' > "$NAPP/bin/usercfg"
sed '/ bin\/usercfg$/d' "$NAPP/checksums.txt" > "$SB/ck"
printf '%s %s %s\n' "$(md5sum "$NAPP/bin/usercfg" | awk '{print $1}')" "$(wc -c < "$NAPP/bin/usercfg" | tr -d ' ')" bin/usercfg >> "$SB/ck"
cp "$SB/ck" "$NAPP/checksums.txt"
runit 1; eq "update usercfg moi rc" "$?" 0
cmp -s "$NAPP/bin/usercfg" "$DP/usercfg/usercfg" && ok || bad "usercfg khong duoc cap nhat"
eq "update usercfg: marker van x2" "$(cnt '<!--usercfg-->' "$JCI/sm/sm.conf")" 2

# =================== 3. Cai de len legacy ===================
mksys; mkpayload
mkdir -p "$DP/splimd" "$DP/dev/bin" "$SB/tmp"
for f in splimd splimctl splimd_start.sh; do echo x > "$DP/splimd/$f"; done
echo old > "$DP/splim"; echo old > "$SB/tmp/lanetest"; echo old > "$DP/splimd/lanetest"
echo old > "$DP/splimd/vn_lanes.idx"
printf '#!/bin/sh\nsh /data_persist/splimd/splimd_start.sh &\necho keepme\n' > "$DP/dev/bin/autorun"
sed -i.bak "s#/data_persist#$DP#" "$DP/dev/bin/autorun" 2>/dev/null; rm -f "$DP/dev/bin/autorun.bak"
runit 1; eq "legacy install rc" "$?" 0
for f in splimd splimctl splimd_start.sh lanetest vn_lanes.idx; do
    [ ! -e "$DP/splimd/$f" ] && ok || bad "legacy $f con sot"
done
[ ! -e "$DP/splim" ] && ok || bad "legacy /data_persist/splim con sot"
[ ! -e "$SB/tmp/lanetest" ] && ok || bad "tmp/lanetest con sot"
hasnt "autorun het dong splimd" splimd_start "$DP/dev/bin/autorun"
has "autorun giu dong khac" keepme "$DP/dev/bin/autorun"
eq "legacy: hook x1" "$(cnt "$HOOK" "$JCI/sm/sm.conf")" 1
# autorun chi con dong splimd -> bi xoa
mksys; mkpayload; mkdir -p "$DP/dev/bin"
printf '#!/bin/sh\n# c\nsh %s/splimd/splimd_start.sh &\n' "$DP" > "$DP/dev/bin/autorun"
runit 1; eq "legacy autorun rc" "$?" 0
[ ! -e "$DP/dev/bin/autorun" ] && ok || bad "autorun rong phai bi xoa"

# ---- nang cap tu ban KHONG co usercfg: config cu o splimd duoc di cu (khong bi doi), entry them
mksys; mkpayload
mkdir -p "$DP/splimd"
printf 'enabled=0\nsource=hkt\nautostreet=2\n' > "$DP/splimd/config"
cp "$DP/splimd/config" "$SB/legacy.cfg"
runit 1; eq "migrate rc" "$?" 0
cmp -s "$SB/legacy.cfg" "$DP/usercfg/config" && ok || bad "config khong duoc di cu"
cmp -s "$SB/legacy.cfg" "$DP/splimd/config" && ok || bad "config cu bi doi"
eq "migrate: usercfg x1" "$(cnt 'name="usercfg"' "$JCI/sm/sm.conf")" 1

# =================== 4. Preflight fail-closed ===================
failcase() { # $1 ten ; $2 = ham chuan bi (chay sau mksys/mkpayload)
    mksys; mkpayload; "$2"
    before=$(snap); rm -f "$SB/reboots"
    runit 1; rc=$?
    [ "$rc" -ne 0 ] && ok || bad "$1: phai that bai"
    eq "$1: khong doi he thong" "$(snap)" "$before"
    [ ! -f "$SB/reboots" ] && ok || bad "$1: khong duoc reboot"
    [ ! -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "$1: lock con sot"
}
f_badsum() { echo corrupted-different-size > "$NAPP/bin/libpatch-blmjcicarplay.so"; }
f_badmd5() { printf 'fake-hud-so-v9' > "$NAPP/bin/libpatch-blmjcicarplay.so"
             sz=$(wc -c < "$NAPP/bin/libpatch-blmjcicarplay.so" | tr -d ' ')
             # cung kich thuoc, khac md5
             head -c "$(grep libpatch "$NAPP/checksums.txt" | awk '{print $2}')" /dev/zero > "$NAPP/bin/libpatch-blmjcicarplay.so"; }
f_miss_idx() { rm -f "$NAPP/data/vn_speed_waze.idx"; }
f_miss_uc()  { rm -f "$NAPP/bin/usercfg"; }
f_miss_nh()  { rm -f "$NAPP/bin/navigation_hud_svc"; }
f_miss_da()  { rm -f "$NAPP/bin/drive_assist_svc"; }
f_miss_bs()  { rm -f "$NAPP/bin/btle_svc"; }
f_miss_hs()  { rm -f "$NAPP/bin/health_svc"; }
f_foreign_hs() { sed 's#<service name="bds"#<service type="process" name="health_svc" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_foreign_bs() { sed 's#<service name="bds"#<service type="process" name="btle_svc" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_foreign_da() { sed 's#<service name="bds"#<service type="process" name="drive_assist_svc" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_foreign_nh() { sed 's#<service name="bds"#<service type="process" name="navigation_hud_svc" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_foreign_uc() { sed 's#<service name="bds"#<service type="process" name="usercfg" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_miss_so()  { rm -f "$NAPP/bin/libbtle_shim.so"; }
f_empty()    { : > "$NAPP/data/vn_speed_waze.idx"; }
f_foreign()  { sed 's#<environ_var env_name="BAR" env_value="2"/>#<environ_var env_name="LD_PRELOAD" env_value="/other/foreign.so"/>#' "$JCI/sm/sm_WCP.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm_WCP.conf"; }
f_nomaster() { rm -f "$ETC/devmgr_config_master.xml"; }
f_twobds()   { cat >> "$JCI/sm/sm.conf" <<'X'
    <service name="bds" path="/usr/bin/bds2">
    </service>
X
}
f_symlink()  { mv "$JCI/sm/sm_WCP.conf" "$SB/real_wcp"; ln -s "$SB/real_wcp" "$JCI/sm/sm_WCP.conf"; }
failcase "checksum size sai" f_badsum
failcase "checksum md5 sai" f_badmd5
failcase "thieu REQUIRED idx" f_miss_idx
failcase "thieu REQUIRED shim" f_miss_so
failcase "thieu REQUIRED usercfg" f_miss_uc
failcase "usercfg la trong sm.conf" f_foreign_uc
failcase "thieu REQUIRED navigation_hud_svc" f_miss_nh
failcase "navigation_hud_svc la trong sm.conf" f_foreign_nh
failcase "thieu REQUIRED drive_assist_svc" f_miss_da
failcase "drive_assist_svc la trong sm.conf" f_foreign_da
failcase "thieu REQUIRED btle_svc" f_miss_bs
failcase "btle_svc la trong sm.conf" f_foreign_bs
failcase "thieu REQUIRED health_svc" f_miss_hs
failcase "health_svc la trong sm.conf" f_foreign_hs
failcase "REQUIRED rong" f_empty
failcase "bds LD_PRELOAD la" f_foreign
failcase "thieu master xml" f_nomaster
failcase "2 service bds" f_twobds
failcase "conf la symlink" f_symlink
mksys; mkpayload; rm -f "$JCI/sm/sm.conf"; before=$(snap)
runit 1; [ $? -ne 0 ] && ok || bad "thieu sm.conf phai fail"
eq "thieu sm.conf: khong doi" "$(snap)" "$before"

# =================== 5. Uninstall sach ===================
mksys; mkpayload
runit 1
cp "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js" "$SB/veh.before"
rm -f "$SB/reboots"
runit 2; eq "uninstall rc" "$?" 0
for c in sm.conf sm_WCP.conf; do
    eq "$c: hook go" "$(cnt libpatch-blmjcicarplay "$JCI/sm/$c")" 0
    eq "$c: bds hook go" "$(cnt libbtle_shim "$JCI/sm/$c")" 0
    eq "$c: marker go" "$(cnt btle_shim "$JCI/sm/$c")" 0
    eq "$c: usercfg go" "$(cnt usercfg "$JCI/sm/$c")" 0
    eq "$c: da go" "$(cnt drive_assist_svc "$JCI/sm/$c")" 0
    eq "$c: bs go" "$(cnt btle_svc "$JCI/sm/$c")" 0
    eq "$c: hs go" "$(cnt health_svc "$JCI/sm/$c")" 0
    eq "$c: navhud go" "$(cnt navigation_hud_svc "$JCI/sm/$c")" 0
    has "$c: reset_board khoi phuc" 'reset_board="yes"' "$JCI/sm/$c"
    cmp -s "$SB/orig.conf" "$JCI/sm/$c" && ok || bad "$c: khong giong goc sau uninstall"
done
has "NaviSupported khoi phuc" '<value>FALSE</value>' "$ETC/devmgr_config_master.xml"
for d in "$DP/splimd" "$DP/cp-hud-mod" "$DP/btle_shim" "$DP/usercfg" "$DP/navigation_hud_svc" "$DP/drive_assist_svc" "$DP/btle_svc" "$DP/health_svc"; do
    [ ! -e "$d" ] && ok || bad "con sot $d"
done
[ ! -e "$HOOK" ] && ok || bad "con sot .so"
cmp -s "$SB/veh.before" "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js" && ok || bad "vehsettingsApp.js bi doi"
[ -f "$SB/reboots" ] && ok || bad "uninstall khong reboot"
has "log uninstall" "uninstall finished" "$USB/logs/uninstall.log"
# uninstall khi chua cai gi -> khong loi
mksys; runit 2; eq "uninstall may sach rc" "$?" 0
cmp -s "$SB/orig.conf" "$JCI/sm/sm.conf" && ok || bad "uninstall may sach doi sm.conf"
# uninstall bds co hook legacy
mksys; mkpayload; runit 1
# cai -> go -> cai lai -> cai (vong doi)
runit 2; eq "vong doi go rc" "$?" 0
runit 1; eq "vong doi cai lai rc" "$?" 0
eq "vong doi hook x1" "$(cnt '<!--btle_shim-->' "$JCI/sm/sm.conf")" 1
eq "vong doi navhud x2" "$(cnt '<!--navigation_hud_svc-->' "$JCI/sm/sm.conf")" 2
eq "vong doi da x2" "$(cnt '<!--drive_assist_svc-->' "$JCI/sm/sm.conf")" 2
eq "vong doi hs x2" "$(cnt '<!--health_svc-->' "$JCI/sm/sm.conf")" 2
eq "vong doi bs x2" "$(cnt '<!--btle_svc-->' "$JCI/sm/sm.conf")" 2
eq "vong doi usercfg x2" "$(cnt '<!--usercfg-->' "$JCI/sm/sm.conf")" 2

# =================== 6e. Packages: scan installer/packages/, fake package from _template (sandbox only) ===================
mkfake() { # $1 = id [$2 = order]: ban sao _template -> $USB/packages/<id> (doi id, ten ham, order), checksums tinh lai
    mkdir -p "$USB/packages/$1"
    for m in package.conf package.sh; do
        sed -e "s#^id=.*#id=$1#" -e "s#pkg__template_#pkg_$1_#g" -e "s#^title=.*#title=Fake $1#" \
            -e "s#^order=.*#order=${2:-100}#" -e "s#^probe=.*#probe=$SB/probe_$1#" \
            -e "s#log \"example install\";#log \"example install\"; echo ran > \"$SB/pk_$1.ran\";#" \
            -e "s#log \"example logs\";#log \"example logs\"; echo ran > \"$SB/pk_$1.logs\";#" \
            "$PKGSRC/_template/$m" > "$USB/packages/$1/$m"
    done
    pkgsums "$1"
}
mkpkgs() { mksys; mklib; mkpayload; }
# 1 package (nav): terminal chay thang vao nav
mkpkgs; runit 1; eq "6e: 1 package -> install rc" "$?" 0
[ -f "$HOOK" ] && ok || bad "6e: hud khong cai"
# 2 package: terminal 1 -> hud -> install; 2 -> fake -> install
mkpkgs; mkfake fakea; rm -f "$SB/pk_fakea.ran"
runit "1
1"; eq "6e: 2 pkg: hud install rc" "$?" 0
[ -f "$HOOK" ] && [ ! -f "$SB/pk_fakea.ran" ] && ok || bad "6e: hud khong cai / fake chay nham"
has "6e: danh sach co Mazda HUD" "Mazda HUD" "$SB/stdout.txt"
has "6e: danh sach co Fake fakea" "Fake fakea" "$SB/stdout.txt"
mkpkgs; mkfake fakea; rm -f "$SB/pk_fakea.ran"
runit "2
1"; eq "6e: fake install rc" "$?" 0
[ -f "$SB/pk_fakea.ran" ] && ok || bad "6e: fake install khong chay"
[ ! -f "$HOOK" ] && ok || bad "6e: fake lam cai hud"
[ -s "$USB/logs/fakea-install.log" ] && ok || bad "6e: thieu logs/fakea-install.log"
mkpkgs; mkfake fakea; rm -f "$SB/pk_fakea.logs"
runit "2
3"; eq "6e: fake logs rc" "$?" 0
[ -f "$SB/pk_fakea.logs" ] && ok || bad "6e: fake logs khong chay"
mkpkgs; mkfake fakea; runit 9; eq "6e: chon sai -> thoat rc" "$?" 0
[ ! -f "$HOOK" ] && ok || bad "6e: chon sai van cai"
# order: fake order=5 dung truoc hud(10)
mkpkgs; mkfake fakea 5; rm -f "$SB/pk_fakea.ran"
runit "1
1"; eq "6e: order rc" "$?" 0
[ -f "$SB/pk_fakea.ran" ] && [ ! -f "$HOOK" ] && ok || bad "6e: order=5 phai dung dau"
# order trung: sap theo id
mkpkgs; mkfake fakeb 10; rm -f "$SB/pk_fakeb.ran"
runit "1
1"; eq "6e: duplicate order rc" "$?" 0
[ -f "$SB/pk_fakeb.ran" ] && ok || bad "6e: order trung phai theo id (fakeb < hud)"
# checksum hong -> hang bi vo hieu (khong liet ke trong terminal), hud van cai
mkpkgs; mkfake fakea; echo "# tamper" >> "$USB/packages/fakea/package.sh"
runit 1; eq "6e: pkg hong, hud van cai rc" "$?" 0
[ -f "$HOOK" ] && ok || bad "6e: pkg hong chan hud"
has "6e: log ghi Checksum mismatch" "Checksum mismatch" "$SB/stdout.txt"
# id != folder
mkpkgs; mkfake fakea; sed -i.b 's#^id=.*#id=other#' "$USB/packages/fakea/package.conf"; rm -f "$USB/packages/fakea/package.conf.b"; pkgsums fakea
runit 1; eq "6e: id != folder, hud cai rc" "$?" 0
[ -f "$HOOK" ] && has "6e: log id != folder" "fakea" "$SB/stdout.txt" || bad "6e: id != folder"
# api=2
mkpkgs; mkfake fakea; sed -i.b 's#^api=.*#api=2#' "$USB/packages/fakea/package.conf"; rm -f "$USB/packages/fakea/package.conf.b"; pkgsums fakea
runit 1; eq "6e: api=2 rc" "$?" 0
has "6e: log Needs a newer installer" "Needs a newer installer" "$SB/stdout.txt"
# dong qua dai / ky tu dieu khien
mkpkgs; mkfake fakea; { printf 'x_long='; head -c 300 /dev/zero | tr '\0' a; echo; } >> "$USB/packages/fakea/package.conf"; pkgsums fakea
runit 1; eq "6e: conf dong dai rc" "$?" 0
has "6e: log dong dai" "fakea" "$SB/stdout.txt"
mkpkgs; mkfake fakea; printf 'x_bad=a\001b\n' >> "$USB/packages/fakea/package.conf"; pkgsums fakea
runit 1; eq "6e: conf ky tu la rc" "$?" 0
has "6e: log ky tu la" "fakea" "$SB/stdout.txt"
# thieu ham cho action khai bao -> mo that bai, khong doi gi
mkpkgs; mkfake fakea; grep -v '^pkg_fakea_logs' "$USB/packages/fakea/package.sh" > "$USB/packages/fakea/package.sh.n"; mv "$USB/packages/fakea/package.sh.n" "$USB/packages/fakea/package.sh"; pkgsums fakea
F1=$(snap); runit "2"; [ "$(snap)" = "$F1" ] && ok || bad "6e: thieu ham -> khong doi gi"
# > 16 package: chi 16 dau, hud van chay (order 10 dung dau)
mkpkgs; n=0; while [ $n -lt 17 ]; do n=$((n+1)); mkfake "zk$n" $((200+n)); done
runit "1
1"; eq "6e: >16 pkg rc" "$?" 0
[ -f "$HOOK" ] && ok || bad "6e: >16 pkg lam hud khong cai"
has "6e: log >16" "more than 16 packages" "$SB/stdout.txt"
# thu muc _x, .x bi bo qua
mkpkgs; mkfake fakea; mv "$USB/packages/fakea" "$USB/packages/_x"; mkfake fakeb; mv "$USB/packages/fakeb" "$USB/packages/.x"
runit 1; eq "6e: _x/.x bo qua -> 1 pkg -> hud rc" "$?" 0
[ -f "$HOOK" ] && ok || bad "6e: _x/.x lam hong"
# _template tu no (dang _template) khong duoc quet; khong con package nao -> fail khong doi gi
mkpkgs; rm -rf "$USB/packages/nav"; F1=$(snap); runit 1; [ "$?" -ne 0 ] && ok || bad "6e: khong co package phai fail"
[ "$(snap)" = "$F1" ] && ok || bad "6e: khong co package -> doi he thong"
mkpkgs; rm -rf "$USB/packages"; F1=$(snap); runit 1; [ "$?" -ne 0 ] && ok || bad "6e: thieu packages/ phai fail"
[ "$(snap)" = "$F1" ] && ok || bad "6e: thieu packages/ -> doi he thong"
# jci-dialog: [Open][Next][Exit] lap qua tung package
mkdir -p "$JCI/tools"
printf '#!/bin/sh\necho "$@" >> "%s/jcid.calls"\nrc=$(head -n 1 "%s/jcid.seq"); tail -n +2 "%s/jcid.seq" > "%s/jcid.seq.n"; mv "%s/jcid.seq.n" "%s/jcid.seq"\nexit ${rc:-2}\n' "$SB" "$SB" "$SB" "$SB" "$SB" "$SB" > "$JCI/tools/jci-dialog"; chmod 755 "$JCI/tools/jci-dialog"
mkpkgs; mkfake fakea; rm -f "$SB/pk_fakea.ran" "$SB/jcid.calls"; printf '1\n0\n0\n' > "$SB/jcid.seq"
runit ""; eq "6e: dialog Next -> Open fake rc" "$?" 0
has "6e: dialog hien Fake fakea" "Fake fakea" "$SB/jcid.calls"
has "6e: dialog co nut Open" "Open" "$SB/jcid.calls"
mkpkgs; mkfake fakea; rm -f "$SB/jcid.calls"; printf '2\n' > "$SB/jcid.seq"
runit ""; eq "6e: dialog Exit rc" "$?" 0
[ ! -f "$HOOK" ] && ok || bad "6e: dialog Exit van chay"
rm -f "$JCI/tools/jci-dialog" "$SB/jcid.seq" "$SB/jcid.calls"; rmdir "$JCI/tools" 2>/dev/null
mkpkgs

# =================== 6f. Save Logs for ALL packages (home button / terminal "l") ===================
mkpkgs; mkfake fakea 30; mkfake fakeb 40; rm -f "$SB/pk_fakea.logs" "$SB/pk_fakeb.logs"
# fakeb: package.sh hong (checksum lech) -> bi bo qua, KHONG chan cac package khac
echo "# tamper" >> "$USB/packages/fakeb/package.sh"
# fakec: logs that bai (fail) -> cac package khac van chay
mkfake fakec 50; sed -i.b 's#echo ran > "[^"]*";#fail "boom";#' "$USB/packages/fakec/package.sh"; rm -f "$USB/packages/fakec/package.sh.b"; pkgsums fakec
mkdir -p "$DP/hudlogs"; printf 'line a\n' > "$DP/hudlogs/vmcap_20261218.log"; printf 'rad\n' > "$DP/hudlogs/radio_20261218.log"
( HUD_ASK_ANSWER=no; export HUD_ASK_ANSWER; runit "l" ); eq "6f: logs-all rc" "$?" 0
has "6f: menu co l)" "l) Save logs of all packages" "$SB/stdout.txt"
[ -s "$USB/logs/logs-all.log" ] && ok || bad "6f: thieu logs/logs-all.log"
[ -f "$SB/pk_fakea.logs" ] && ok || bad "6f: fakea logs khong chay"
[ ! -f "$SB/pk_fakeb.logs" ] && ok || bad "6f: package hong khong duoc chay"
has "6f: nav da luu" "logs-all: nav saved" "$USB/logs/logs-all.log"
has "6f: fakea da luu" "logs-all: fakea saved" "$USB/logs/logs-all.log"
has "6f: fakec that bai ghi log" "logs-all: fakec FAILED" "$USB/logs/logs-all.log"
[ -f "$USB/logs/hudlogs/vmcap_20261218.log" ] && ok || bad "6f: nav hudlogs chua copy"
[ -s "$DP/hudlogs/vmcap_20261218.log" ] && ok || bad "6f: answer=no ma van xoa log tren xe"
# khong package nao co logs -> khong co tuy chon l
mkpkgs; sed -i.b 's#^actions=.*#actions=install uninstall#' "$USB/packages/nav/package.conf"; rm -f "$USB/packages/nav/package.conf.b"; pkgsums nav
mkfake fakea 30; sed -i.b 's#^actions=.*#actions=install uninstall#' "$USB/packages/fakea/package.conf"; rm -f "$USB/packages/fakea/package.conf.b"; pkgsums fakea
runit "l"; eq "6f: khong co logs -> thoat rc" "$?" 0
! grep -q "Save logs of all" "$SB/stdout.txt" && ok || bad "6f: khong package logs ma van hien tuy chon"
# radio + optimizer: action logs doc lap (khong can nav)
PKGS="optimizer radio"; mkpkgs; PKGS=""
mkdir -p "$DP/hudlogs" "$DP/cmu-service-trim"; printf 'rad1\n' > "$DP/hudlogs/radio_20261218.log"; printf 'rad2\n' > "$DP/hudlogs/radio_20261218_2.log"
printf 'opt log\n' > "$DP/cmu-service-trim/update.log"
runit "l"; eq "6f: radio+optimizer logs-all rc" "$?" 0
eq "6f: radio log 1" "$(cat "$USB/logs/radio/radio_20261218.log" 2>/dev/null)" rad1
eq "6f: radio log 2" "$(cat "$USB/logs/radio/radio_20261218_2.log" 2>/dev/null)" rad2
[ -s "$USB/logs/radio/state.txt" ] && ok || bad "6f: thieu radio state.txt"
eq "6f: optimizer update.log" "$(cat "$USB/logs/optimizer/update.log" 2>/dev/null)" "opt log"
[ -s "$USB/logs/optimizer/state.txt" ] && ok || bad "6f: thieu optimizer state.txt"
[ -s "$DP/hudlogs/radio_20261218.log" ] && [ -s "$DP/cmu-service-trim/update.log" ] && ok || bad "6f: log tren xe bi xoa"
mkpkgs

# =================== 6. Save Logs ===================
mksys; mkpayload; runit 1
mkdir -p "$DP/hudlogs"
printf 'line a\n' > "$DP/hudlogs/vmcap_20261218.log"; printf 'line bb\n' > "$DP/hudlogs/vmcap_20261218_2.log"
printf 'uc\n' > "$DP/hudlogs/usercfg_20261218.log"
runit 1   # Install/Update KHONG duoc xoa hudlogs
[ -s "$DP/hudlogs/vmcap_20261218.log" ] && [ -s "$DP/hudlogs/usercfg_20261218.log" ] && ok || bad "update khong duoc xoa hudlogs"
rm -rf "$USB/logs"
before=$(snap); rm -f "$SB/reboots"
# Save Logs + tra loi NO: copy len USB nhung KHONG xoa gi tren xe
( HUD_ASK_ANSWER=no; export HUD_ASK_ANSWER; runit 3 ); eq "save logs (no) rc" "$?" 0
eq "hudlogs copy 1" "$(cat "$USB/logs/hudlogs/vmcap_20261218.log")" "line a"
eq "hudlogs copy 2" "$(cat "$USB/logs/hudlogs/vmcap_20261218_2.log")" "line bb"
[ -f "$USB/logs/hudlogs/usercfg_20261218.log" ] && ok || bad "thieu usercfg log tren USB"
has "verified list" "vmcap_20261218.log 7" "$USB/logs/hudlogs_verified.lst"
eq "save logs (no) khong doi he thong" "$(snap)" "$before"
# khong tra loi (jci-dialog vang, stdin het) = mac dinh GIU
rm -rf "$USB/logs"; runit 3; eq "save logs (default) rc" "$?" 0
[ -s "$DP/hudlogs/vmcap_20261218.log" ] && ok || bad "mac dinh phai giu log"
eq "save logs (default) khong doi he thong" "$(snap)" "$before"
# Save Logs + tra loi YES: xoa dung cac file da chep & kiem
rm -rf "$USB/logs"
( HUD_ASK_ANSWER=yes; export HUD_ASK_ANSWER; runit 3 ); eq "save logs (yes) rc" "$?" 0
[ ! -e "$DP/hudlogs/vmcap_20261218.log" ] && [ ! -e "$DP/hudlogs/vmcap_20261218_2.log" ] && [ ! -e "$DP/hudlogs/usercfg_20261218.log" ] && ok || bad "yes phai xoa log da chep"
eq "yes: ban USB con nguyen" "$(cat "$USB/logs/hudlogs/vmcap_20261218_2.log")" "line bb"
[ ! -f "$SB/reboots" ] && ok || bad "save logs khong duoc reboot"
[ -s "$USB/logs/diag.log" ] && ok || bad "thieu diag.log"
[ -s "$USB/logs/io_bench.txt" ] && ok || bad "thieu io_bench.txt"
[ -f "$USB/logs/usercfg_config.txt" ] && ok || bad "thieu usercfg_config.txt"
[ -f "$USB/logs/usercfg_dir.txt" ] && ok || bad "thieu usercfg_dir.txt"
[ -f "$USB/logs/usercfg_sm_entry.txt" ] && ok || bad "thieu usercfg_sm_entry.txt"
has "diag co usercfg entry" 'name="usercfg"' "$USB/logs/usercfg_sm_entry.txt"
[ -f "$USB/logs/navigation_hud_svc_dir.txt" ] && ok || bad "thieu navigation_hud_svc_dir.txt"
has "diag co navhud entry" 'name="navigation_hud_svc"' "$USB/logs/navigation_hud_svc_sm_entry.txt"
[ -f "$USB/logs/drive_assist_svc_dir.txt" ] && ok || bad "thieu drive_assist_svc_dir.txt"
has "diag co da entry" 'name="drive_assist_svc"' "$USB/logs/drive_assist_svc_sm_entry.txt"
[ -f "$USB/logs/btle_svc_dir.txt" ] && ok || bad "thieu btle_svc_dir.txt"
[ -f "$USB/logs/health_svc_dir.txt" ] && ok || bad "thieu health_svc_dir.txt"
has "diag co hs entry" 'name="health_svc"' "$USB/logs/health_svc_sm_entry.txt"
has "diag co bs entry" 'name="btle_svc"' "$USB/logs/btle_svc_sm_entry.txt"
[ -f "$USB/logs/splimd_dir.txt" ] && ok || bad "thieu splimd_dir.txt"
[ ! -f "$SB/reboots" ] && ok || bad "save logs khong duoc reboot"
# menu thoat
runit 9; eq "menu thoat rc" "$?" 0
eq "thoat khong doi" "$(snap | grep -v hudlogs)" "$(printf "%s\n" "$before" | grep -v hudlogs)"
# Uninstall: mac dinh GIU hudlogs; chi xoa khi xac nhan YES
printf 'keep\n' > "$DP/hudlogs/usercfg_20261220.log"
runit 2; eq "uninstall (default) rc" "$?" 0
[ -s "$DP/hudlogs/usercfg_20261220.log" ] && ok || bad "uninstall phai giu hudlogs mac dinh"
mkpayload; runit 1
( HUD_ASK_ANSWER=yes; export HUD_ASK_ANSWER; runit 2 ); eq "uninstall (yes) rc" "$?" 0
[ ! -e "$DP/hudlogs" ] && ok || bad "uninstall YES phai xoa hudlogs"

# =================== 6b. Tien do (progress file) ===================
# Khong co opera trong sandbox -> menu dong; HUD_PROGRESS_FILE/HIST kiem pct (don dieu, cuoi = 100).
progcheck() { # $1 = nhan, $2 = hist, $3 = status
    eq "$1: co hist" "$([ -s "$2" ] && echo y)" y
    mono=$(awk 'NR>1 && $1<prev {bad=1} {prev=$1} END{print bad?"no":"yes"}' "$2")
    eq "$1: pct don dieu" "$mono" yes
    eq "$1: pct cuoi 100" "$(tail -1 "$2")" 100
    big=$(awk '$1>100||$1<0{n++} END{print n+0}' "$2"); eq "$1: pct trong 0..100" "$big" 0
    pre=$(awk '$1==100{n++} END{print n+0}' "$2"); [ "$pre" -le 2 ] && ok || bad "$1: 100 ghi som ($pre lan)"
    has "$1: state=done" 'state=done' "$3"
}
mksys; mkpayload
head -c 5242880 /dev/zero > "$NAPP/data/vn_speed_hkt.idx"   # >4 MB: nhanh copy chunked
grep -v " data/vn_speed_hkt.idx$" "$NAPP/checksums.txt" > "$NAPP/checksums.tmp"; mv "$NAPP/checksums.tmp" "$NAPP/checksums.txt"
printf '%s %s %s\n' "$(md5sum "$NAPP/data/vn_speed_hkt.idx" | awk '{print $1}')" 5242880 data/vn_speed_hkt.idx >> "$NAPP/checksums.txt"
PH="$SB/prog.hist"; PS="$SB/prog.status"; rm -f "$PH" "$PS"
HUD_PROGRESS_HIST="$PH" HUD_PROGRESS_FILE="$PS" runit 1; eq "progress install rc" "$?" 0
progcheck "install" "$PH" "$PS"
has "install: stepi cuoi" 'installed=1' "$PS"
rm -f "$PH" "$PS"
HUD_PROGRESS_HIST="$PH" HUD_PROGRESS_FILE="$PS" runit 2; eq "progress uninstall rc" "$?" 0
progcheck "uninstall" "$PH" "$PS"
has "uninstall: installed=0" 'installed=0' "$PS"
rm -f "$PH" "$PS"; mksys; mkpayload; runit 1
rm -f "$PH" "$PS"
HUD_PROGRESS_HIST="$PH" HUD_PROGRESS_FILE="$PS" runit 3; eq "progress logs rc" "$?" 0
progcheck "logs" "$PH" "$PS"

# =================== 6c. Full-screen UI qua helper that (curl nhu trang): ready -> install -> running -> done ===================
# opera/dbus-send/wayland gia; helper = build/installer_ui_host. Kiem: running NGAY khi nhan request (du buoc truoc ui_begin cham),
# instance thu 2 thoat im lang, khoa cu (pid chet) khong chan.
UIH="$ROOT/build/installer_ui_host"
if [ -x "$UIH" ] && command -v curl >/dev/null && command -v python3 >/dev/null; then
    mksys; mkpayload
    mkdir -p "$SB/bin" "$SB/jcio/opera_home"
    printf '#!/bin/sh\necho "$@" >> "%s/opera.starts"\nwhile :; do /bin/sleep 1; done\n' "$SB" > "$SB/jcio/opera"; chmod 755 "$SB/jcio/opera"
    printf '#!/bin/sh\necho "$@" >> "%s/dbus.calls"\nexit 0\n' "$SB" > "$SB/bin/dbus-send"; chmod 755 "$SB/bin/dbus-send"
    printf '#!/bin/sh\nexec tail -f -n 0 "%s/mon.feed"\n' "$SB" > "$SB/bin/dbus-monitor"; chmod 755 "$SB/bin/dbus-monitor"; : > "$SB/mon.feed"
    ( cd "$SB/tmp" && python3 -I -c 'import socket; s=socket.socket(socket.AF_UNIX); s.bind("wayland-0")' ) 2>/dev/null
    cp "$UIH" "$USB/ui/installer_ui"
    printf '<html><body id="iu" data-t="__TOKEN__"></body></html>\n' > "$USB/ui/ui_index.html"; echo "x{}" > "$USB/ui/ui.css"; echo "//js" > "$USB/ui/ui.js"
    dsums "$USB/ui" installer_ui ui_index.html ui.css ui.js
    mkdir -p "$JCI/tools"; rm -f "$SB/jcid.calls" "$SB/jcid.rc"
    printf '#!/bin/sh\necho "$@" >> "%s/jcid.calls"\nwhile [ ! -f "%s/jcid.rc" ]; do /bin/sleep 0.1; done\nrc=$(cat "%s/jcid.rc"); rm -f "%s/jcid.rc"; exit $rc\n' "$SB" "$SB" "$SB" "$SB" > "$JCI/tools/jci-dialog"; chmod 755 "$JCI/tools/jci-dialog"
    sed -e 's#^mount() { return 0; }#mount() { [ -z "$MOUNT_DELAY" ] || /bin/sleep "$MOUNT_DELAY"; return 0; }#' \
        -e 's#^sleep() { return 0; }#sleep() { /bin/sleep 0.2; }#' \
        -e "s#/jci/opera#$SB/jcio#g" -e "s#/usr/bin/dbus-send#$SB/bin/dbus-send#g" -e "s#/usr/bin/dbus-monitor#$SB/bin/dbus-monitor#g" "$USB/run.sh" > "$USB/run_ui.sh"
    # module ui.sh cung tro opera/dbus-send/dbus-monitor ve sandbox (khoi phuc bang mklib sau khi xong 6c)
    for m in "$USB"/lib/*.sh; do
        sed -e "s#/jci/opera#$SB/jcio#g" -e "s#/usr/bin/dbus-send#$SB/bin/dbus-send#g" -e "s#/usr/bin/dbus-monitor#$SB/bin/dbus-monitor#g" "$m" > "$m.new" && mv "$m.new" "$m"
    done; libsums
    grep -q "$SB/jcio" "$USB/run_ui.sh" && ok || bad "6c: sed opera"
    RUI="$USB/run_ui.sh"
    uiport() { # doi port-file cua helper; in "PORT TOKEN"
        i=0; while [ $i -lt 100 ]; do
            for pf in "$SB"/tmp/hudui.*/port; do [ -s "$pf" ] && { cat "$pf"; return 0; }; done
            /bin/sleep 0.1; i=$((i+1))
        done; return 1
    }
    ust() { curl -s -m 3 "http://127.0.0.1:$UP/status?t=$UT"; }
    upost() { curl -s -m 3 -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: text/plain;charset=UTF-8' -d "a=$1" "http://127.0.0.1:$UP/action?t=$UT"; }
    uwait() { # uwait <chuoi trong /status> <giay>: doi toi khi xuat hien; echo 1/0
        i=0; while [ $i -lt $(( $2 * 10 )) ]; do ust | grep -q "$1" && { echo 1; return; }; /bin/sleep 0.1; i=$((i+1)); done; echo 0
    }
    rm -f "$SB/opera.starts" "$SB/dbus.calls" "$SB/stdout.txt"
    MOUNT_DELAY=2 sh "$RUI" </dev/null >"$SB/ui_out1.txt" 2>&1 & APID=$!
    PT=$(uiport); UP=${PT%% *}; UT=${PT##* }
    [ -n "$UP" ] && ok || bad "6c: helper khong len"
    eq "6c: loading truoc khi trang san sang" "$(uwait '"state":"loading"' 5)" 1
    ust | grep -q 'Checking packages' && ok || bad "6c: loading thieu msg"
    eq "6c: ready 204 (som)" "$(upost ready)" 204
    eq "6c: home sau loading" "$(uwait '"state":"home"' 8)" 1
    i=0; while [ ! -s "$SB/opera.starts" ] && [ $i -lt 50 ]; do /bin/sleep 0.1; i=$((i+1)); done
    # instance thu 2 (auto-update chay .up 2 lan): thoat im lang, khong dong vao UI/khoa cua instance dau
    sh "$RUI" </dev/null >"$SB/ui_out2.txt" 2>&1; eq "6c: instance 2 rc" "$?" 0
    eq "6c: chi 1 thu muc hudui" "$(ls -d "$SB"/tmp/hudui.* 2>/dev/null | wc -l | tr -d ' ')" 1
    eq "6c: opera chi chay 1 lan" "$(wc -l < "$SB/opera.starts" 2>/dev/null | tr -d ' ')" 1
    [ -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "6c: instance 2 xoa khoa cua instance 1"
    eq "6c: UI instance 1 con song" "$(uwait '"state":"home"' 2)" 1
    eq "6c: ready 204" "$(upost ready)" 204
    # surface guard: dbus-monitor shim chay, yeu cau la (CarPlay) -> guard dat lai surface 10
    gmon() { ps ax 2>/dev/null | grep "[m]on.feed" | wc -l | tr -d ' '; }
    i=0; while [ "$(gmon)" = 0 ] && [ $i -lt 50 ]; do /bin/sleep 0.1; i=$((i+1)); done
    eq "6c: guard: dbus-monitor dang chay" "$(gmon)" 1
    G0=$(grep -c 'string:10' "$SB/dbus.calls" 2>/dev/null)
    printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "10"\n' >> "$SB/mon.feed"
    /bin/sleep 3; eq "6c: guard: request '10' (echo) bi bo qua" "$(grep -c 'string:10' "$SB/dbus.calls" 2>/dev/null)" "$G0"
    eq "6c: popup: khong co popup khi chua co request la" "$(cat "$SB/jcid.calls" 2>/dev/null | wc -l | tr -d ' ')" 0
    printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "5"\n' >> "$SB/mon.feed"
    i=0; while [ "$(grep -c 'string:10' "$SB/dbus.calls" 2>/dev/null)" -le "$G0" ] && [ $i -lt 100 ]; do /bin/sleep 0.1; i=$((i+1)); done
    [ "$(grep -c 'string:10' "$SB/dbus.calls")" -gt "$G0" ] && ok || bad "6c: guard khong dat lai surface 10"
    grep -rqF 'surface guard: other request "5"' "$SB" 2>/dev/null && ok || bad "6c: guard khong log request la"
    # fallback popup: 2nd foreign request within 5 s after our re-assert -> native popup (menu state), exactly once
    eq "6c: popup: chua hien sau 1 request la" "$(cat "$SB/jcid.calls" 2>/dev/null | wc -l | tr -d ' ')" 0
    /bin/sleep 3   # >2 s: our own re-assert echo is ignored; still <5 s after it
    printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "5"\n' >> "$SB/mon.feed"
    i=0; while [ ! -s "$SB/jcid.calls" ] && [ $i -lt 80 ]; do /bin/sleep 0.1; i=$((i+1)); done
    eq "6c: popup: hien 1 lan" "$(cat "$SB/jcid.calls" 2>/dev/null | wc -l | tr -d ' ')" 1
    grep -q 'waiting' "$SB/jcid.calls" && grep -q 'Show installer' "$SB/jcid.calls" && grep -q 'Exit installer' "$SB/jcid.calls" && ok || bad "6c: popup: sai noi dung menu"
    G1=$(grep -c 'string:10' "$SB/dbus.calls")
    echo 0 > "$SB/jcid.rc"   # nut "Show installer"
    i=0; while [ "$(grep -c 'string:10' "$SB/dbus.calls")" -le "$G1" ] && [ $i -lt 100 ]; do /bin/sleep 0.1; i=$((i+1)); done
    [ "$(grep -c 'string:10' "$SB/dbus.calls")" -gt "$G1" ] && ok || bad "6c: popup: Show installer khong dat lai surface 10"
    printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "5"\n' >> "$SB/mon.feed"
    /bin/sleep 4; printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "5"\n' >> "$SB/mon.feed"
    /bin/sleep 4; printf 'method call sender=:1.9 -> dest=com.jci.nativeguictrl member=SetRequiredSurfaces\n   string "5"\n' >> "$SB/mon.feed"
    /bin/sleep 2; eq "6c: popup: gioi han 30 s (khong hien lai)" "$(cat "$SB/jcid.calls" 2>/dev/null | wc -l | tr -d ' ')" 1
    usthas() { ust | grep -qF -- "$3" && ok || bad "$1: thieu $3"; }
    # home -> open-nav -> menu -> back -> home -> open-nav (sequence wait: req file must be consumed between posts)
    usthas "6c: home co feature nav" "" '"id":"nav"'
    usthas "6c: home feature rong" "" '"feature":""'
    eq "6c: open-BAD 400" "$(upost 'open-BAD!')" 400
    eq "6c: open-nope 204 (id hop le nhung khong dang ky)" "$(upost open-nope)" 204
    /bin/sleep 1; eq "6c: id la -> van home" "$(uwait '"state":"home"' 2)" 1
    eq "6c: open-nav 204" "$(upost open-nav)" 204
    eq "6c: open-nav -> menu hud" "$(uwait '"state":"menu"' 3)" 1
    usthas "6c: menu feature nav" "" '"feature":"nav"'
    eq "6c: back 204" "$(upost back)" 204
    eq "6c: back -> home" "$(uwait '"state":"home"' 3)" 1
    usthas "6c: home sau back khong feature" "" '"feature":""'
    eq "6c: open-nav lan 2 204" "$(upost open-nav)" 204
    eq "6c: open-nav lan 2 -> menu" "$(uwait '"state":"menu"' 3)" 1
    eq "6c: install 204" "$(upost install)" 204
    # buoc truoc ui_begin cham 2 s (remount) -> status phai la running NGAY (<1.5 s), khong ve menu
    eq "6c: running ngay khi nhan request" "$(uwait '"state":"running"' 1)" 1
    saw_menu=0; i=0; seen_done=0
    while [ $i -lt 200 ]; do
        J=$(ust); case "$J" in *'"state":"menu"'*) saw_menu=1 ;; *'"state":"done"'*) seen_done=1; break ;; esac
        /bin/sleep 0.1; i=$((i+1))
    done
    eq "6c: khong quay ve menu giua chung" "$saw_menu" 0
    eq "6c: toi done" "$seen_done" 1
    has "6c: done 100%" '"pct":100' /dev/stdin <<EOF
$J
EOF
    # 6d. Done (reboot needed): no auto-reboot; "Reboot later" -> home in a FRESH run (same UI/pid), flag pending; action B runs clean; "Reboot now" -> 1 reboot
    /bin/sleep 3; kill -0 $APID 2>/dev/null && ok || bad "6d: installer tu thoat/reboot khi chua chon"
    [ ! -f "$SB/reboots" ] && ok || bad "6d: reboot tu dong sau install"
    usthas "6d: done bao reboot_pending 1" "" '"reboot_pending":1'
    [ -f "$HOOK" ] && ok || bad "6d: install khong cai .so"
    for c in sm.conf sm_WCP.conf; do eq "6d: $c hook x1 sau install A" "$(cnt "$HOOK" "$JCI/sm/$c")" 1; done
    eq "6d: later 204" "$(upost later)" 204
    eq "6d: later -> home" "$(uwait '"state":"home"' 15)" 1
    # home is written by the OLD process BEFORE the slow cleanup/exec, and the request file is not deleted by the resume
    grep -q "Reboot later chosen" "$SB"/tmp/hudui.*/tail.log 2>/dev/null || :
    ! grep -B3 'ST_RESUME=1' "$PWD/installer/lib/ui.sh" | grep -q 'rm -f "$UI_REQ"' && ok || bad "6d: resume xoa UI_REQ"
    awk '/Reboot later chosen/{f=1} f&&/pkg_snapshot; UI_STATE=home/{h=1} f&&/KEEP_UI=1; cleanup/{ if(h) print "ok"; exit }' "$PWD/installer/run.sh" | grep -q ok && ok || bad "6d: later phai ghi home truoc cleanup"
    grep -n 'KEEP_UI=0; fail "Reboot failed"' "$PWD/installer/lib/common.sh" >/dev/null && ok || bad "6d: reboot loi phai hien trang loi (KEEP_UI=0 + fail)"
    usthas "6d: home reboot_pending 1" "" '"reboot_pending":1'
    [ ! -f "$SB/reboots" ] && ok || bad "6d: reboot khi chon later"
    [ -d "$SB/tmp/mazda-hud-installer.lock" ] && [ "$(cat "$SB/tmp/mazda-hud-installer.lock/pid")" = "$APID" ] && ok || bad "6d: process home moi phai giu khoa (cung pid)"
    eq "6d: opera chi chay 1 lan sau later" "$(wc -l < "$SB/opera.starts" 2>/dev/null | tr -d ' ')" 1
    grep -q "resumed after previous action" "$SB"/tmp/hudui.*/tail.log 2>/dev/null && ok || bad "6d: khong thay log resume"
    eq "6d: open-nav (B)" "$(upost open-nav)" 204
    eq "6d: B menu" "$(uwait '"state":"menu"' 5)" 1
    eq "6d: uninstall (B) 204" "$(upost uninstall)" 204
    i=0; seen_done=0; while [ $i -lt 300 ]; do ust | grep -q '"state":"done"' && { seen_done=1; break; }; /bin/sleep 0.1; i=$((i+1)); done
    eq "6d: B toi done" "$seen_done" 1
    for c in sm.conf sm_WCP.conf; do eq "6d: $c hook x0 sau uninstall B" "$(cnt "$HOOK" "$JCI/sm/$c")" 0; done
    [ ! -f "$SB/reboots" ] && ok || bad "6d: reboot truoc khi bam Reboot now"
    eq "6d: reboot 204" "$(upost reboot)" 204
    # UI stays up showing "rebooting" through cleanup + reboot (no blank/stuck screen), then exits after the wait
    eq "6d: rebooting trong status" "$(uwait '"state":"rebooting"' 5)" 1
    kill -0 $APID 2>/dev/null && ok || bad "6d: process thoat truoc khi UI kip hien rebooting"
    wait $APID; eq "6d: rc" "$?" 0
    eq "6d: reboot dung 1 lan" "$(wc -l < "$SB/reboots" 2>/dev/null | tr -d ' ')" 1
    [ ! -f "$SB/tmp/hud-installer-reboot-pending" ] && ok || bad "6d: co pending con sot sau reboot"
    # khong co package hop le NHUNG UI da len: man loi "No packages found", cho Exit, khong doi gi
    mksys; rm -f "$HOOK"
    mv "$USB/packages" "$USB/packages.off"; mkdir "$USB/packages"
    rm -rf "$SB"/tmp/hudui.*
    sh "$RUI" </dev/null >"$SB/ui_out3.txt" 2>&1 & NPID=$!
    PT=$(uiport); UP=${PT%% *}; UT=${PT##* }
    eq "6c: no-package: loading" "$(uwait '"state":"loading"' 5)" 1
    eq "6c: no-package: ready" "$(upost ready)" 204
    eq "6c: no-package: man loi" "$(uwait '"state":"error"' 8)" 1
    ust | grep -q 'No packages found' && ok || bad "6c: no-package: thieu thong bao"
    eq "6c: no-package: exit 204" "$(upost exit)" 204
    wait $NPID; eq "6c: no-package: rc 1" "$?" 1
    [ ! -f "$HOOK" ] && ok || bad "6c: no-package: da doi gi do"
    rm -rf "$USB/packages"; mv "$USB/packages.off" "$USB/packages"
    mklib   # bo seds opera: cac runit sau day khong duoc khoi UI
    /bin/sleep 1
    eq "6c: guard: khong con dbus-monitor sau exit" "$(gmon)" 0
    eq "6c: popup: khong con process jci-dialog" "$(ps ax 2>/dev/null | grep "[t]ools/jci-dialog --question" | wc -l | tr -d ' ')" 0
    rm -f "$JCI/tools/jci-dialog"; rmdir "$JCI/tools" 2>/dev/null   # runit below must not see a dialog shim
    eq "6c: guard: surface 9 la lenh cuoi" "$(tail -n 1 "$SB/dbus.calls" | grep -c 'string:9')" 1
    [ ! -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "6c: khoa con sot"
    # khoa cu cua run crash (pid chet) khong duoc chan
    mksys; mkpayload_ui=1
    mkdir "$SB/tmp/mazda-hud-installer.lock"; ( : ) & DEAD=$!; wait $DEAD; echo "$DEAD" > "$SB/tmp/mazda-hud-installer.lock/pid"
    runit 1; eq "6c: khoa cu (pid chet) khong chan, install rc" "$?" 0
    [ -f "$HOOK" ] && ok || bad "6c: khoa cu chan install"
    [ ! -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "6c: khoa con sot sau khoa cu"
    # khoa do instance SONG giu -> thoat im lang, khong cai
    mksys; mkdir "$SB/tmp/mazda-hud-installer.lock"; ( while :; do /bin/sleep 1; done ) & LIVE=$!; echo "$LIVE" > "$SB/tmp/mazda-hud-installer.lock/pid"
    runit 1; eq "6c: khoa song -> rc 0" "$?" 0
    [ ! -f "$HOOK" ] && ok || bad "6c: instance trung van cai"
    [ -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "6c: instance trung xoa khoa nguoi khac"
    kill $LIVE 2>/dev/null; rm -rf "$SB/tmp/mazda-hud-installer.lock"
    rm -f "$USB/run_ui.sh" "$JCI/tools/jci-dialog"; rmdir "$JCI/tools" 2>/dev/null
    mksys; mkpayload; mklib
else echo "SKIP 6c: thieu build/installer_ui_host (make installer_ui_host), curl hoac python3"; fi

# =================== 6d. Module lib/*.sh: fail-closed truoc khi doi bat cu thu gi ===================
mksys; mkpayload; mklib; LS0=$(snap)
rm -f "$USB/lib/svc.sh"; runit 1; [ "$?" -ne 0 ] && ok || bad "6d: thieu module phai fail"
has "6d: thong bao thieu module" "lib/svc.sh missing" "$SB/stderr.txt"
eq "6d: thieu module khong doi he thong" "$(snap)" "$LS0"
mklib; echo "# tamper" >> "$USB/lib/svc.sh"; runit 1; [ "$?" -ne 0 ] && ok || bad "6d: module sua phai fail"
has "6d: thong bao lech checksum" "lib/svc.sh size mismatch" "$SB/stderr.txt"
eq "6d: module sua khong doi he thong" "$(snap)" "$LS0"
mklib; sed '2s/^# /#_/' "$USB/lib/svc.sh" > "$USB/lib/svc.sh.x"; mv "$USB/lib/svc.sh.x" "$USB/lib/svc.sh"   # cung size, khac md5
runit 1; [ "$?" -ne 0 ] && ok || bad "6d: module cung size khac md5 phai fail"
has "6d: thong bao md5" "lib/svc.sh md5 mismatch" "$SB/stderr.txt"
eq "6d: md5 lech khong doi he thong" "$(snap)" "$LS0"
mklib; rm -f "$USB/lib/checksums.txt"; runit 1; [ "$?" -ne 0 ] && ok || bad "6d: thieu lib/checksums.txt phai fail"
eq "6d: thieu checksums khong doi he thong" "$(snap)" "$LS0"
mklib; runit 1; eq "6d: lib nguyen ven -> install rc" "$?" 0
# thu vien rieng cua nav: sua -> loi khi mo goi, khong doi gi
mksys; mkpayload; mklib; LS0=$(snap)
mklib; echo "# tamper" >> "$USB/packages/nav/lib/data.sh"; runit 1; [ "$?" -ne 0 ] && ok || bad "6d: nav lib sua phai fail"
eq "6d: nav lib sua khong doi he thong" "$(snap)" "$LS0"
mklib; rm -f "$USB/packages/nav/lib/checksums.txt"; runit 1; [ "$?" -ne 0 ] && ok || bad "6d: thieu nav/lib/checksums.txt phai fail"
eq "6d: thieu nav/lib checksums khong doi he thong" "$(snap)" "$LS0"
mklib; runit 1; eq "6d: nav lib nguyen ven -> install rc" "$?" 0
# file phang cu (stale) trong app/ bi bo qua: khong duoc cai thanh binary
cmp -s "$DP/usercfg/usercfg" "$NAPP/usercfg" && bad "6d: stale usercfg phang bi cai" || ok
cmp -s "$DP/usercfg/usercfg" "$NAPP/bin/usercfg" && ok || bad "6d: bin/usercfg khong duoc cai"
mksys; mkpayload

# =================== 7. Chung song voi MZD Tweaks (footprint gia) ===================
# MZD Tweaks 2.0.0: /tmp/mnt/data/integration/developer_mode_GuiConfig.js + /data_persist/mzd-tweaks. Ta KHONG duoc dong vao.
# Tweak "Remove Safety Warnings" doi systemApp.js (md5 f683cb5a...) -> ta van phai cai duoc va go dung.
ORG7="${SYSAPP_ORG:-$HOME/Downloads/mzd-v74-tweaks-1.0.1/jci-org/systemApp.js.org}"
RSWP7="${MZD2_RSW_PATCH:-$HOME/Downloads/mzd-v74-tweaks-2.0.0/tweaks/remove-safety-warnings/assets/change.patch}"
printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_VER_PATCH="A"\n' > "$SB/version.ini"; SYSHEALTH_VER_INI="$SB/version.ini"; export SYSHEALTH_VER_INI
mzfoot() { # footprint cua MZD Tweaks: cksum + cay thu muc
    { find "$SB/tmp/mnt/data/integration" "$DP/mzd-tweaks" 2>/dev/null | sort
      find "$SB/tmp/mnt/data/integration" "$DP/mzd-tweaks" -type f 2>/dev/null | sort | while read -r f; do cksum "$f"; done; }
}
mkmzd() {
    mkdir -p "$SB/tmp/mnt/data/integration/mzd-gui-runtime" "$DP/mzd-tweaks/gui-provider"
    echo "/* developer_mode_GuiConfig (fake boot.js) */" > "$SB/tmp/mnt/data/integration/developer_mode_GuiConfig.js"
    echo "window.mzdGuiRegistry={api:1,modules:[]};" > "$SB/tmp/mnt/data/integration/mzd-gui-registry.js"
    echo "/* fake runtime */" > "$SB/tmp/mnt/data/integration/mzd-gui-runtime/runtime.js"
    echo "x" > "$DP/mzd-tweaks/gui-provider/state"
}
if [ -f "$ORG7" ] && [ "$(md5sum "$ORG7" | awk '{print $1}')" = 383d7e688256e09b825ced9e3eb69ee9 ]; then
    for variant in stock rsw; do
        mksys; mkpayload; rm -rf "$SB/tmp/mnt"
        cp "$ORG7" "$JCI/gui/apps/system/js/systemApp.js"
        if [ "$variant" = rsw ]; then
            if [ -f "$RSWP7" ] && command -v patch >/dev/null 2>&1; then
                cp "$JCI/gui/apps/system/js/systemApp.js" "$SB/t.data"; ( cd "$SB" && patch -s t.data < "$RSWP7" >/dev/null 2>&1 ); cp "$SB/t.data" "$JCI/gui/apps/system/js/systemApp.js"
            else echo "SKIP RSW installer variant"; continue; fi
        fi
        PRE_SA=$(md5sum "$JCI/gui/apps/system/js/systemApp.js" | awk '{print $1}')
        mkmzd; MZ0=$(mzfoot)
        runit 1; eq "mzd/$variant: install rc" "$?" 0
        eq "mzd/$variant: marker 1 khoi" "$(cnt syshealth-begin "$JCI/gui/apps/system/js/systemApp.js")" 1
        [ -f "$JCI/gui/apps/syshealth/syshealth.js" ] && ok || bad "mzd/$variant: GUI khong duoc cai"
        [ -f "$JCI/gui/apps/syshealth/img/sign_44.png" ] && ok || bad "mzd/$variant: PNG bien khong duoc cai"
        eq "mzd/$variant: footprint MZD Tweaks khong doi sau install" "$(mzfoot)" "$MZ0"
        runit 1; eq "mzd/$variant: update rc" "$?" 0
        eq "mzd/$variant: update van 1 khoi" "$(cnt syshealth-begin "$JCI/gui/apps/system/js/systemApp.js")" 1
        eq "mzd/$variant: footprint khong doi sau update" "$(mzfoot)" "$MZ0"
        rm -rf "$USB/logs"; runit 3; eq "mzd/$variant: save logs rc" "$?" 0
        has "mzd/$variant: diag co md5 systemApp" "systemApp.js md5:" "$USB/logs/mzd_tweaks_coexist.txt"
        has "mzd/$variant: diag marker" "syshealth marker: present" "$USB/logs/mzd_tweaks_coexist.txt"
        has "mzd/$variant: diag developer_mode" "present: $SB/tmp/mnt/data/integration/developer_mode_GuiConfig.js" "$USB/logs/mzd_tweaks_coexist.txt"
        has "mzd/$variant: diag mzd-tweaks dir" "present: $DP/mzd-tweaks" "$USB/logs/mzd_tweaks_coexist.txt"
        eq "mzd/$variant: footprint khong doi sau save logs" "$(mzfoot)" "$MZ0"
        runit 2; eq "mzd/$variant: uninstall rc" "$?" 0
        eq "mzd/$variant: uninstall tra systemApp.js dung ban truoc" "$(md5sum "$JCI/gui/apps/system/js/systemApp.js" | awk '{print $1}')" "$PRE_SA"
        [ ! -e "$JCI/gui/apps/syshealth" ] && ok || bad "mzd/$variant: con GUI dir"
        eq "mzd/$variant: footprint khong doi sau uninstall" "$(mzfoot)" "$MZ0"
        # thu tu nguoc: MZD Tweaks xuat hien SAU khi ta cai, va bi go truoc khi ta go
        runit 1; rm -rf "$SB/tmp/mnt" "$DP/mzd-tweaks"; runit 2; eq "mzd/$variant: go khi MZD Tweaks da bi go rc" "$?" 0
        eq "mzd/$variant: ... systemApp.js dung ban truoc" "$(md5sum "$JCI/gui/apps/system/js/systemApp.js" | awk '{print $1}')" "$PRE_SA"
    done
else echo "SKIP installer mzd coexist: khong co systemApp.js goc ($ORG7)"; fi
unset SYSHEALTH_VER_INI

# =================== 8. GUI archive + batched preflight (unit, sourced libs) ===================
mksys; mkpayload
UT="$SB/ut"; rm -rf "$UT"; mkdir -p "$UT/gui"
_SR0=$SETROW
( APP="$NAPP"; UI_STATUS=""
  LIBD="$(cd "$(dirname "$0")/../installer/lib" && pwd)"
  NAVL="$LIBD/../packages/nav/lib"
  . "$LIBD/common.sh"; . "$LIBD/preflight.sh"; . "$NAVL/paths.sh"; . "$NAVL/preflight.sh"; . "$NAVL/gui.sh"
  APP="$NAPP"; SUMS="$NAPP/checksums.txt"
  GUIDIR="$UT/gui/syshealth"; MOD_DIR="$UT/splimd"; SETROW=$_SR0; UI_STATUS=""
  log() { echo "$*" >> "$UT/log"; }
  ui_add() { :; }
  mkdir -p "$GUIDIR"
  gui_tar_install; echo "rc1=$?"
  [ -f "$GUIDIR/syshealth.js" ] && [ -f "$GUIDIR/img/sign_44.png" ] && [ -f "$GUIDIR/img/sign_none_44.png" ] && echo "files=ok"
  [ ! -e "$GUIDIR/.stage" ] && [ ! -e "$GUIDIR/.img.old" ] && echo "clean=ok"
  gui_tar_install; echo "rc2=$?"
  echo stale > "$GUIDIR/img/stale.png"; rm -f "$GUIDIR/.tar.sig"
  gui_tar_install; echo "rc3=$?"; [ ! -e "$GUIDIR/img/stale.png" ] && echo "stale-gone=ok"
  # tampered archive -> md5 mismatch -> fallback rc 1, nothing changed
  cp "$NAPP/syshealth/syshealth.tar" "$UT/tar.bak"; echo x >> "$NAPP/syshealth/syshealth.tar"; rm -f "$GUIDIR/.tar.sig"
  gui_tar_install; echo "rc4=$?"; cp "$UT/tar.bak" "$NAPP/syshealth/syshealth.tar"
  # evil member names -> refused (md5 must match, so rebuild archive + checksums)
  ( cd "$UT" && mkdir -p ev && echo x > ev/evil && COPYFILE_DISABLE=1 tar -cf "$NAPP/syshealth/syshealth.tar" -C ev evil )
  _m=$(md5sum "$NAPP/syshealth/syshealth.tar" | awk '{print $1}'); _z=$(wc -c < "$NAPP/syshealth/syshealth.tar" | tr -d ' ')
  grep -v ' syshealth/syshealth.tar$' "$NAPP/checksums.txt" > "$UT/ck"; echo "$_m $_z syshealth/syshealth.tar" >> "$UT/ck"; cp "$UT/ck" "$NAPP/checksums.txt"
  rm -f "$GUIDIR/.tar.sig"; gui_tar_install; echo "rc5=$?"
  # archive missing -> rc 1, nothing extracted, no loose-file fallback
  rm -rf "$GUIDIR"; mkdir -p "$GUIDIR"; mv "$NAPP/syshealth/syshealth.tar" "$UT/tar.gone"
  gui_tar_install; echo "rc6=$?"; [ ! -e "$GUIDIR/syshealth.js" ] && echo "noloose=ok"
  # sums_verify batched: ok, then corrupt one file -> BAD name
  mkpayload
  sums_verify bin/usercfg bin/btle_svc scripts/settings-row.sh >/dev/null; echo "sv1=$?"
  echo corrupt >> "$NAPP/bin/btle_svc"; sums_verify bin/usercfg bin/btle_svc > "$UT/sv.out"; echo "sv2=$?"
  cat "$UT/sv.out"
  mkpayload
  # preflight: installed+verified idx is not hashed; a missing sig forces hashing
  mkdir -p "$MOD_DIR"; cp "$NAPP/data/vn_speed_waze.idx" "$MOD_DIR/"
  _s=$(lookup_sum data/vn_speed_waze.idx); echo "${_s%% *}:${_s#* }" > "$MOD_DIR/.vn_speed_waze.idx.sig"
  preflight_payload; echo "pf1=$?"
  grep -q 'vn_speed_waze.idx already installed+verified' "$UT/log" && echo "idx-skip=ok"
  echo junk >> "$NAPP/data/vn_speed_waze.idx"   # USB copy corrupt but installed copy verified: not read -> still passes
  ( preflight_payload ) >/dev/null 2>&1; echo "pf2=$?"
  rm -f "$MOD_DIR/.vn_speed_waze.idx.sig"          # must be copied -> must be hashed -> mismatch fails
  ( preflight_payload ) >/dev/null 2>&1; echo "pf3=$?"
) > "$UT/out" 2>&1
has "gui tar: rc1 0" "rc1=0" "$UT/out"; has "gui tar: files" "files=ok" "$UT/out"; has "gui tar: staging sach" "clean=ok" "$UT/out"
has "gui tar: skip unchanged rc 0" "rc2=0" "$UT/out"; has "gui tar: skip log" "Skip unchanged GUI archive" "$UT/log"
has "gui tar: reinstall rc 0" "rc3=0" "$UT/out"; has "gui tar: stale img bi thay" "stale-gone=ok" "$UT/out"
has "gui tar: tampered -> rc 1" "rc4=1" "$UT/out"; has "gui tar: missing -> rc 1" "rc6=1" "$UT/out"; has "gui tar: missing -> no loose files" "noloose=ok" "$UT/out"; has "gui tar: evil member -> rc 1" "rc5=1" "$UT/out"
has "sums_verify ok" "sv1=0" "$UT/out"; has "sums_verify bad" "sv2=1" "$UT/out"; has "sums_verify ten file" "BAD bin/btle_svc" "$UT/out"
has "preflight ok" "pf1=0" "$UT/out"; has "preflight idx skip" "idx-skip=ok" "$UT/out"
has "preflight idx da cai khong bi hash" "pf2=0" "$UT/out"; has "preflight idx can copy bi hash -> fail" "pf3=1" "$UT/out"

# 8b. UI_MSG ("Copying ...") khong dinh sang step sau; file bo qua khong hien "Copying"
UM="$SB/um"; rm -rf "$UM"; mkdir -p "$UM/dst"
( LIBD="$(cd "$(dirname "$0")/../installer/lib" && pwd)"; . "$LIBD/common.sh"; . "$LIBD/preflight.sh"
  APP="$NAPP"; SUMS="$NAPP/checksums.txt"; UI_STATUS="$UM/status"; UI_TOTAL=1000; UI_DONE=0; UI_FIX=1; HAVE_MD5=1; NICE=""
  log() { :; }
  ui_stage 1 "First"
  install_file bin/usercfg "$UM/dst/usercfg" "$UM/dst/.sig"; echo "after1=[$UI_MSG]"
  install_file bin/usercfg "$UM/dst/usercfg" "$UM/dst/.sig"; echo "after2=[$UI_MSG]"
  [ "$(sed -n 's/^msg=//p' "$UI_STATUS")" != "" ] && echo "stale-status"
  UI_MSG="Copying leftover (3 MB)"; ui_stage 2 "Second"
  echo "stage=[$(sed -n 's/^msg=//p' "$UI_STATUS")]" ) > "$UM/out" 2>&1
has "8b: UI_MSG xoa sau install_file" "after1=[]" "$UM/out"; has "8b: UI_MSG xoa khi skip" "after2=[]" "$UM/out"
has "8b: ui_stage xoa msg trong status" "stage=[]" "$UM/out"; hasnt "8b: khong con msg cu trong status" "stale-status" "$UM/out"

# =================== 9. Service Optimizer (package rieng "optimizer" + framework lib/smconf.sh) ===================
OPTD="$DP/cmu-service-trim"; LAY="$DP/installer-layers/optimizer"
mkoptconf() { # 14 dich vu recipe + stage_ir + dich vu phu thuoc (1 cai tro blm_ira_aha -> chuyen sang stage_ir) + bds + jciCARPLAY
    {
    echo '<services autorun="yes">'
    for n in jcitv jcidvd jciCD jciDAB jciSXMS jciXMMGR jcitraffic blm_ira_pandora irs_server blm_ira_stitcher irsstitcher_server blm_ira_aha offboard_service kapture; do
        printf '    <service type="process" name="%s" path="/jci/bin/%s" autorun="yes">\n    </service>\n' "$n" "$n"
    done
    printf '    <service type="process" name="stage_ir" path="/jci/bin/stage_ir" autorun="yes">\n    </service>\n'
    printf '    <service type="process" name="needsaha" path="/jci/bin/needsaha" autorun="yes">\n        <dependency type="service" value="blm_ira_aha"/>\n    </service>\n'
    printf '    <service type="process" name="needstv" path="/jci/bin/needstv" autorun="yes">\n        <dependency type="service" value="jcitv"/>\n    </service>\n'
    printf '    <service name="jciCARPLAY" path="/jci/bin/jciCARPLAY" reset_board="yes">\n    </service>\n'
    printf '    <service name="bds" path="/usr/bin/bds">\n        <environ_var env_name="BAR" env_value="2"/>\n    </service>\n'
    echo '</services>'
    } > "$1"
}
mkoptsys() { mksys; mkoptconf "$JCI/sm/sm.conf"; mkoptconf "$JCI/sm/sm_WCP.conf"
    printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_FLAVOR="cmu150_ADR"\n' > "$JCI/version.ini"
    printf '1 0 0:1 / / rw - ext4 /dev/root rw\n' > "$SB/mountinfo"; }
noauto() { grep -c 'autorun="no"' "$1"; }
fresh() { mkoptsys; mkpayload; PKGS="nav optimizer" mklib; }       # USB co CA nav + optimizer (menu: 1=nav 2=optimizer)
navi() { runit "1
1"; }; navu() { runit "1
2"; }; opti() { runit "2
1"; }; optu() { runit "2
2"; }
nav_only() { runit 1; }                                  # USB chi co nav (xoa goi optimizer)
dropopt() { rm -rf "$USB/packages/optimizer"; }
mkoptconf "$SB/opt.orig"
HUD_PROGRESS_FILE="$SB/prog.txt"; export HUD_PROGRESS_FILE
chk14() { for c in sm.conf sm_WCP.conf; do eq "$1 $c: 14 autorun=no" "$(noauto "$JCI/sm/$c")" 14; done; }
chk0() { for c in sm.conf sm_WCP.conf; do eq "$1 $c: 0 autorun=no" "$(noauto "$JCI/sm/$c")" 0; done; }
chknav() { for c in sm.conf sm_WCP.conf; do eq "$1 $c: usercfg marker x2" "$(cnt '<!--usercfg-->' "$JCI/sm/$c")" 2; eq "$1 $c: hook jciCARPLAY x1" "$(cnt "$HOOK" "$JCI/sm/$c")" 1; done; }
chknonav() { for c in sm.conf sm_WCP.conf; do eq "$1 $c: khong marker usercfg" "$(cnt '<!--usercfg-->' "$JCI/sm/$c")" 0; eq "$1 $c: khong hook" "$(cnt "$HOOK" "$JCI/sm/$c")" 0; done; }

# 9a. optimizer mot minh (khong nav)
fresh; rm -f "$SB/prog.txt"; opti; eq "9a: optimizer install rc" "$?" 0
chk14 "9a"; chknonav "9a"
for c in sm.conf sm_WCP.conf; do f="$JCI/sm/$c"
    has "9a $c: stage_ir van chay" 'name="stage_ir" path="/jci/bin/stage_ir" autorun="yes"' "$f"
    hasnt "9a $c: dep jcitv bi go" 'value="jcitv"' "$f"
    has "9a $c: dep aha -> stage_ir" 'value="stage_ir"' "$f"
    hasnt "9a $c: khong con dep blm_ira_aha" 'value="blm_ira_aha"' "$f"
    has "9a $c: jciCARPLAY khong bi dung" 'name="jciCARPLAY" path="/jci/bin/jciCARPLAY" reset_board="yes"' "$f"
    has "9a $c: bds khong bi dung" 'name="bds" path="/usr/bin/bds"' "$f"
    hasnt "9a $c: jciCARPLAY khong autorun=no" 'jciCARPLAY" path="/jci/bin/jciCARPLAY" autorun="no"' "$f"
    has "9a $c: original luu" 'autorun="yes"' "$OPTD/active/original.$c"
    hasnt "9a $c: original khong autorun=no" 'autorun="no"' "$OPTD/active/original.$c"
done
[ -f "$OPTD/active/checksums.md5" ] && ok || bad "9a: thieu checksums.md5"
[ -f "$LAY/layer.sh" ] && [ -f "$LAY/optimizer.sh" ] && [ -f "$LAY/recipe" ] && [ -f "$LAY/smedit.awk" ] && [ -f "$LAY/checksums.txt" ] && ok || bad "9a: thieu layer dang ky"
[ ! -d "$OPTD/tool" ] && ok || bad "9a: khong con tool/ cu"
has "9a: DONE note" "14 unused services disabled" "$SB/prog.txt"
[ -s "$OPTD/update.log" ] && ok || bad "9a: thieu update.log"
cp "$JCI/sm/sm.conf" "$SB/opt_only.conf"
opti; eq "9a: reinstall rc" "$?" 0; chk14 "9a reinstall"
cmp -s "$JCI/sm/sm.conf" "$SB/opt_only.conf" && ok || bad "9a: reinstall doi conf (khong idempotent)"
optu; eq "9a: optimizer uninstall rc" "$?" 0; chk0 "9a un"
for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/opt.orig" && ok || bad "9a $c: uninstall khong tra conf goc"; done
[ ! -d "$OPTD/active" ] && ok || bad "9a: active phai duoc luu tru"
[ ! -d "$LAY" ] && [ ! -d "$OPTD/tool" ] && ok || bad "9a: layer phai bi go dang ky"
ls -d "$OPTD"/restored.*/backup >/dev/null 2>&1 && ok || bad "9a: thieu restored.*/backup"

# 9b. nav mot minh: optimizer OFF van OFF, khong tao state
fresh; navi; eq "9b: nav install rc" "$?" 0
chk0 "9b"; chknav "9b"
[ ! -d "$OPTD/active" ] && [ ! -d "$LAY" ] && ok || bad "9b: nav khong duoc tu bat optimizer"
cp "$JCI/sm/sm.conf" "$SB/nav_only.conf"

# 9c. nav roi optimizer ; 9d. optimizer roi nav -> conf cuoi giong nhau
fresh; navi; opti; eq "9c: nav->opt rc" "$?" 0
chk14 "9c"; chknav "9c"; cp "$JCI/sm/sm.conf" "$SB/nav_then_opt.conf"; cp "$JCI/sm/sm_WCP.conf" "$SB/nav_then_opt_wcp.conf"
has "9c: original co marker nav" '<!--usercfg-->' "$OPTD/active/original.sm.conf"
fresh; opti; navi; eq "9d: opt->nav rc" "$?" 0
chk14 "9d"; chknav "9d"
cmp -s "$JCI/sm/sm.conf" "$SB/nav_then_opt.conf" && cmp -s "$JCI/sm/sm_WCP.conf" "$SB/nav_then_opt_wcp.conf" && ok || bad "9d: hai thu tu cai cho conf khac nhau"
has "9d: original (rebase) co marker nav" '<!--usercfg-->' "$OPTD/active/original.sm.conf"
cp "$SB/nav_then_opt.conf" "$SB/both.conf"

# 9e. nav update khi optimizer ON, USB KHONG co goi optimizer -> dung layer tren xe
fresh; opti; navi; dropopt; nav_only; eq "9e: nav update (khong co goi optimizer) rc" "$?" 0
chk14 "9e"; chknav "9e"
cmp -s "$JCI/sm/sm.conf" "$SB/both.conf" && ok || bad "9e: conf khac sau update"

# 9f. layer dang ky bi mat (state ON): USB co optimizer -> dang ky lai ; USB khong co -> nav tu choi, khong doi gi
fresh; opti; navi; rm -rf "$LAY"; rm -f "$SB/prog.txt"; navi; eq "9f: update (USB co optimizer) rc" "$?" 0
chk14 "9f"; chknav "9f"; [ -f "$LAY/recipe" ] && [ -f "$LAY/layer.sh" ] && ok || bad "9f: layer phai duoc dang ky lai tu USB"
fresh; opti; navi; rm -rf "$LAY"; dropopt; F7=$(snap); nav_only; [ "$?" -ne 0 ] && ok || bad "9f: khong co layer + khong co goi USB -> nav phai tu choi"
eq "9f: tu choi: khong doi gi" "$(snap)" "$F7"
chk14 "9f refuse"

# 9g. layer tren xe bi sua: USB co goi -> dung ban USB va dang ky lai ; khong co USB -> nav tu choi, khong doi gi
fresh; opti; navi; echo "# tamper" >> "$LAY/recipe"; navi; eq "9g: layer sua + USB rc" "$?" 0
chk14 "9g"; chknav "9g"; ! grep -q '# tamper' "$LAY/recipe" && ok || bad "9g: layer phai duoc dang ky lai sach"
fresh; opti; navi; echo "# tamper" >> "$LAY/recipe"; dropopt; F8=$(snap); nav_only; [ "$?" -ne 0 ] && ok || bad "9g: layer sua, khong USB -> nav phai tu choi"
eq "9g: layer sua, khong USB: khong doi gi" "$(snap)" "$F8"

# 9h. nav uninstall khi optimizer ON: optimizer o lai, marker nav sach
fresh; opti; navi; navu; eq "9h: nav uninstall rc" "$?" 0
chk14 "9h"; chknonav "9h"
cmp -s "$JCI/sm/sm.conf" "$SB/opt_only.conf" && ok || bad "9h: conf != conf optimizer-only"
[ -d "$OPTD/active" ] && [ -f "$LAY/recipe" ] && ok || bad "9h: optimizer state + layer phai con"
has "9h: original khong con marker nav" 'autorun="yes"' "$OPTD/active/original.sm.conf"
hasnt "9h: original khong con marker nav (usercfg)" '<!--usercfg-->' "$OPTD/active/original.sm.conf"

# 9i. optimizer uninstall khi nav co mat: hook nav nguyen
fresh; navi; opti; optu; eq "9i: opt uninstall rc" "$?" 0
chk0 "9i"; chknav "9i"
cmp -s "$JCI/sm/sm.conf" "$SB/nav_only.conf" && ok || bad "9i: conf != conf nav-only"
[ ! -d "$OPTD/active" ] && [ ! -d "$LAY" ] && ok || bad "9i: state optimizer + layer phai bi go"

# 9j. go ca hai theo 2 thu tu -> conf trung byte voi goc
fresh; navi; opti; optu; navu; eq "9j1: rc" "$?" 0
for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/opt.orig" && ok || bad "9j1 $c: != goc"; done
fresh; navi; opti; navu; optu; eq "9j2: rc" "$?" 0
for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/opt.orig" && ok || bad "9j2 $c: != goc"; done

# 9k. state standalone/cu (chua co layer dang ky): USB co optimizer -> dang ky + nav tiep tuc ; USB khong co -> nav tu choi
fresh
mkdir -p "$OPTD/active"; for c in sm.conf sm_WCP.conf; do cp "$JCI/sm/$c" "$OPTD/active/original.$c"; done
for c in sm.conf sm_WCP.conf; do awk -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$JCI/sm/$c" "$JCI/sm/$c" > "$OPTD/active/patched.$c" 2>/dev/null; done
(cd "$OPTD/active" && md5sum original.sm.conf original.sm_WCP.conf patched.sm.conf patched.sm_WCP.conf > checksums.md5)
for c in sm.conf sm_WCP.conf; do cp "$OPTD/active/patched.$c" "$JCI/sm/$c"; done
eq "9k: standalone dang ON" "$(noauto "$JCI/sm/sm.conf")" 14
navi; eq "9k: nav install tren state standalone rc" "$?" 0
chk14 "9k"; chknav "9k"
[ -f "$LAY/recipe" ] && ok || bad "9k: layer phai duoc dang ky tu USB"
fresh
mkdir -p "$OPTD/active"; for c in sm.conf sm_WCP.conf; do cp "$JCI/sm/$c" "$OPTD/active/original.$c"; done
for c in sm.conf sm_WCP.conf; do awk -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$JCI/sm/$c" "$JCI/sm/$c" > "$OPTD/active/patched.$c" 2>/dev/null; done
(cd "$OPTD/active" && md5sum original.sm.conf original.sm_WCP.conf patched.sm.conf patched.sm_WCP.conf > checksums.md5)
for c in sm.conf sm_WCP.conf; do cp "$OPTD/active/patched.$c" "$JCI/sm/$c"; done
dropopt; F9=$(snap); nav_only; [ "$?" -ne 0 ] && ok || bad "9k: legacy khong co goi optimizer -> nav phai tu choi"
eq "9k: legacy khong goi: khong doi gi" "$(snap)" "$F9"; [ ! -d "$LAY" ] && ok || bad "9k: khong duoc dang ky layer"

# 9l. foreign KHONG tai tao duoc (sua dong ma optimizer da dung): moi thao tac tu choi, khong doi gi
fresh; opti
sed 's/name="jcitv" path="\/jci\/bin\/jcitv"/name="jcitv" path="\/jci\/bin\/jcitv2"/' "$JCI/sm/sm.conf" > "$SB/foreign" && cp "$SB/foreign" "$JCI/sm/sm.conf"
F0=$(snap)
for op in navi navu opti optu; do $op; [ "$?" -ne 0 ] && ok || bad "9l: foreign -> $op phai fail"; eq "9l: foreign: $op khong doi gi" "$(snap)" "$F0"; done

# 9m. firmware la / conf khong an toan -> optimizer tu choi, khong doi gi (nav khong dung toi optimizer)
fresh; printf 'JCI_SW_VER="x"\n' > "$JCI/version.ini"; F1=$(snap); opti; [ "$?" -ne 0 ] && ok || bad "9m: firmware la -> optimizer install phai fail"
eq "9m: firmware la: khong doi gi" "$(snap)" "$F1"
fresh; mkconf "$JCI/sm/sm.conf"; mkconf "$JCI/sm/sm_WCP.conf"; F2=$(snap); opti; [ "$?" -ne 0 ] && ok || bad "9m: conf khong an toan -> install phai fail"
eq "9m: conf khong an toan: khong doi gi" "$(snap)" "$F2"
fresh; printf 'JCI_SW_VER="x"\n' > "$JCI/version.ini"; navi; eq "9m: nav tren firmware la khong bi optimizer anh huong (rc=0 hoac ly do rieng)" "$([ "$(noauto "$JCI/sm/sm.conf")" = 0 ] && echo 0 || echo 1)" 0

# 9n. goi optimizer bi sua -> tu choi, khong doi gi
fresh; echo "# tamper" >> "$USB/packages/optimizer/recipe"; F3=$(snap); opti; chk0 "9n: recipe sua (goi bi vo hieu)"
eq "9n: recipe sua: khong doi gi" "$(snap)" "$F3"
fresh; echo "# tamper" >> "$USB/packages/optimizer/package.sh"; F4=$(snap); opti; chk0 "9n: package.sh sua (goi bi vo hieu)"
eq "9n: package.sh sua: khong doi gi" "$(snap)" "$F4"
fresh; rm -f "$USB/packages/optimizer/smedit.awk"; F5=$(snap); opti; chk0 "9n: thieu smedit.awk (goi bi vo hieu)"
eq "9n: thieu smedit.awk: khong doi gi" "$(snap)" "$F5"
fresh; echo "# tamper" >> "$USB/packages/optimizer/layer.sh"; F4b=$(snap); opti; chk0 "9n: layer.sh sua (goi bi vo hieu)"
eq "9n: layer.sh sua: khong doi gi" "$(snap)" "$F4b"
fresh; echo "# tamper" >> "$USB/packages/optimizer/optimizer.sh"; F4c=$(snap); opti; chk0 "9n: optimizer.sh sua (goi bi vo hieu)"
eq "9n: optimizer.sh sua: khong doi gi" "$(snap)" "$F4c"
# thu vien smconf bi sua -> run.sh thoat 1, khong doi gi
fresh; echo "# tamper" >> "$USB/lib/smconf.sh"; F6=$(snap); navi; [ "$?" -ne 0 ] && ok || bad "9n: lib/smconf.sh sua phai fail"
eq "9n: lib/smconf.sh sua: khong doi gi" "$(snap)" "$F6"
unset HUD_PROGRESS_FILE

# 9o. bi ngat giua commit (cleanup -> smconf_undo): conf tra ve dung trang thai truoc commit, khong con staging
fresh; opti; chk14 "9o pre"
( . "$USB/lib/common.sh"; . "$USB/lib/packages.sh"; . "$USB/lib/smconf.sh"
  log() { :; }; fail() { echo "FAIL: $*" >&2; exit 1; }
  trap 'smconf_undo' EXIT
  smconf_preflight && smconf_begin || exit 2
  for c in sm.conf sm_WCP.conf; do cp "$JCI/sm/$c" "$SB/pre9o.$c"; done
  _die=1; mv() { case "$*" in *"/sm_WCP.conf") [ "$_die" = 1 ] && { _die=0; exit 9; } ;; esac; command mv "$@"; }   # chet giua 2 lan ghi conf
  smconf_commit; exit 3 ) > "$SB/o9.out" 2>&1; eq "9o: bi ngat (rc 9)" "$?" 9
for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/pre9o.$c" && ok || bad "9o $c: undo khong tra conf ve truoc commit"; done
[ -z "$(ls -A "$JCI/sm" | grep '^\.cmu-service-trim\.')" ] && ok || bad "9o: con thu muc staging"
chk0 "9o after undo"
fresh; opti; navi; chk14 "9o: sau ngat, cai lai ok"

# 9p. kiem tinh: framework khong chua kien thuc optimizer
if grep -rniE 'opt_|cmu-service-trim|smedit|recipe' "$ROOT/installer/lib" "$ROOT/installer/ui" >/dev/null 2>&1; then bad "9p: installer/lib con nhac optimizer"; else ok; fi

# 9q. nhieu package cung luc (PKGS="nav optimizer radio"): menu da cap + nav/optimizer van dung. Radio KHONG cai duoc trong
# sandbox (can jciMMUI trong sm*.conf + binary MMUI ARM that: fixture khong co) -> chi kiem radio hien trong menu, khong cai.
mkoptsys; mkpayload; PKGS="nav optimizer radio" mklib
opti; eq "9q: optimizer (3 package) rc" "$?" 0; chk14 "9q opt"
navi; eq "9q: nav (3 package) rc" "$?" 0; chk14 "9q nav+opt"; chknav "9q"
optu; eq "9q: optimizer uninstall rc" "$?" 0; chk0 "9q un"; chknav "9q un"


# 9r. ca xe that: state cu (active/, chua dang ky layer) + package khac sua sm*.conf KHONG qua smconf (foreign) -> tu phuc hoi
mkext() { # mkext <wrap 0|1> <ins|mod|bad>: package "ext" (order 300 -> menu 3) sua 1 dong/khoi trong sm*.conf; EXT_FWD/EXT_REV = awk tien/lui
    case "$2" in
        ins) EXT_FWD='{print} /env_name="BAR"/{print "        <environ_var env_name=\"EXT\" env_value=\"1\"/>"}'; EXT_REV='/env_name="EXT"/{next} {print}' ;;
        mod) EXT_FWD='{sub(/env_name="BAR" env_value="2"/,"env_name=\"BAR\" env_value=\"3\"");print}'; EXT_REV='{sub(/env_name="BAR" env_value="3"/,"env_name=\"BAR\" env_value=\"2\"");print}' ;;
        bad) EXT_FWD='{sub(/path="\/jci\/bin\/jcitv"/,"path=\"/jci/bin/jcitv2\"");print}'; EXT_REV='{sub(/path="\/jci\/bin\/jcitv2"/,"path=\"/jci/bin/jcitv\"");print}' ;;
    esac
    d="$USB/packages/ext"; mkdir -p "$d"
    sed -e 's#^id=.*#id=ext#' -e 's#^title=.*#title=Ext edit#' -e 's#^order=.*#order=300#' -e 's#^actions=.*#actions=install uninstall#' \
        -e "s#^probe=.*#probe=$SB/probe_ext#" "$PKGSRC/_template/package.conf" > "$d/package.conf"
    { echo "pkg_ext_edit() {"
      [ "$1" != 1 ] || echo '    smconf_preflight; smconf_begin'
      echo "    for c in sm.conf sm_WCP.conf; do f=\"$JCI/sm/\$c\"; awk \"\$1\" \"\$f\" > \"\$f.ext\" && mv \"\$f.ext\" \"\$f\" || fail ext; done"
      [ "$1" != 1 ] || echo '    smconf_commit'
      echo "}"
      echo "pkg_ext_install() { pkg_ext_edit '$EXT_FWD'; progress 100 Done; }"
      echo "pkg_ext_uninstall() { pkg_ext_edit '$EXT_REV'; progress 100 Done; }"
    } > "$d/package.sh"
    pkgsums ext
}
mklegacy() { # xe that: optimizer ON (state cu active/, chua dang ky layer), USB co nav + optimizer + ext
    fresh
    mkdir -p "$OPTD/active"; for c in sm.conf sm_WCP.conf; do cp "$JCI/sm/$c" "$OPTD/active/original.$c"; done
    for c in sm.conf sm_WCP.conf; do awk -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$JCI/sm/$c" "$JCI/sm/$c" > "$OPTD/active/patched.$c" 2>/dev/null; done
    (cd "$OPTD/active" && md5sum original.sm.conf original.sm_WCP.conf patched.sm.conf patched.sm_WCP.conf > checksums.md5)
    for c in sm.conf sm_WCP.conf; do cp "$OPTD/active/patched.$c" "$JCI/sm/$c"; done
    mkext "$1" "$2"
}
extonly() { for c in sm.conf sm_WCP.conf; do awk "$EXT_FWD" "$SB/opt.orig" > "$SB/ext.$c"; done; }
exti() { runit "3
1"; }; extu() { runit "3
2"; }
actsnap() { { for c in sm.conf sm_WCP.conf; do cksum "$JCI/sm/$c"; done; (cd "$OPTD/active" 2>/dev/null && cksum *); ls "$OPTD" | grep -v '^\.' ; } 2>/dev/null; }
for kind in ins mod; do
    # (a) ext KHONG qua smconf -> foreign ; nav install thanh cong
    mklegacy 0 $kind; exti; eq "9r $kind: ext (raw) install rc" "$?" 0; chk14 "9r $kind ext-raw (conf bi sua ngoai)"
    [ "$(sed -n 's/^ *//p' "$JCI/sm/sm.conf" | grep -c 'EXT\|"3"')" -ge 1 ] && ok || bad "9r $kind: ext khong sua conf"
    navi; eq "9r $kind: nav install tren foreign rc" "$?" 0
    chk14 "9r $kind nav"; chknav "9r $kind nav"
    [ -f "$LAY/recipe" ] && ok || bad "9r $kind: layer phai duoc dang ky"
    [ -n "$(ls "$OPTD" | grep '^restored\.')" ] && ok || bad "9r $kind: backup cu phai nam trong restored.*"
    has "9r $kind: update.log ghi reconcile" "reconciled external edit" "$OPTD/update.log"
    # (b) optimizer uninstall: conf == goc + sua ngoai, byte-identical ; ext uninstall -> goc
    mklegacy 0 $kind; exti; optu; eq "9r $kind: optimizer uninstall rc" "$?" 0
    extonly; for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/ext.$c" && ok || bad "9r $kind $c: != goc + sua ngoai"; done
    chk0 "9r $kind opt-un"
    extu; eq "9r $kind: ext uninstall rc" "$?" 0
    for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/opt.orig" && ok || bad "9r $kind $c: != goc sau ext uninstall"; done
done
# (c) sua cham dong optimizer da dung -> van tu choi, conf + active khong doi
mklegacy 0 bad; exti; eq "9r bad: ext install rc" "$?" 0; F0=$(actsnap)
for op in navi opti optu; do $op; [ "$?" -ne 0 ] && ok || bad "9r bad: $op phai tu choi"; eq "9r bad: $op khong doi conf/active" "$(actsnap)" "$F0"; done
# (d) original/patched trong active bi hong -> tu choi
mklegacy 0 ins; exti; echo junk >> "$OPTD/active/original.sm.conf"; F0=$(actsnap)
for op in navi optu; do $op; [ "$?" -ne 0 ] && ok || bad "9r hong: $op phai tu choi"; eq "9r hong: $op khong doi" "$(actsnap)" "$F0"; done
# (e) B: USB co optimizer, state cu chua dang ky, package KHAC sua conf QUA smconf -> layer tu dang ky, van ON
for kind in ins mod; do
    mklegacy 1 $kind; exti; eq "9r B $kind: ext (smconf) rc" "$?" 0
    chk14 "9r B $kind"; [ -f "$LAY/recipe" ] && ok || bad "9r B $kind: layer phai tu dang ky"
    [ "$(cat "$JCI/sm/sm.conf" | tr -d ' ' | grep -c 'EXT\|env_value="3"')" -ge 1 ] && ok || bad "9r B $kind: ext khong ap dung"
    extu; eq "9r B $kind: ext uninstall rc" "$?" 0; chk14 "9r B $kind un"
    optu; eq "9r B $kind: optimizer uninstall rc" "$?" 0
    for c in sm.conf sm_WCP.conf; do cmp -s "$JCI/sm/$c" "$SB/opt.orig" && ok || bad "9r B $kind $c: != goc"; done
done
# (f) USB khong co optimizer + state cu + goi khac qua smconf: khong claim duoc -> nav van tu choi (nguyen tac cu)
mklegacy 0 ins; dropopt; F0=$(actsnap); navi; [ "$?" -ne 0 ] && ok || bad "9r: nav khong goi optimizer phai tu choi"; eq "9r: khong doi" "$(actsnap)" "$F0"
# (g) tieu de log theo package dang chay
mklegacy 0 ins; exti; has "9r: log title = package title" "Ext edit: install (package ext)" "$USB/logs/ext-install.log"

# smedit check-mode: conf da va pass; chua va fail; dep con tro dich vu da tat fail
mkoptconf "$SB/u.conf"; awk -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$SB/u.conf" "$SB/u.conf" > "$SB/u.patched" 2>/dev/null; eq "9 smedit: edit rc" "$?" 0
awk -v MODE=check -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$SB/u.patched" >/dev/null 2>&1; eq "9 smedit: check patched ok" "$?" 0
awk -v MODE=check -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$SB/u.conf" >/dev/null 2>&1; [ "$?" -ne 0 ] && ok || bad "9 smedit: check chua va phai fail"
sed 's#<service type="process" name="needstv" path="/jci/bin/needstv" autorun="yes">#&\n        <dependency type="service" value="jcitv"/>#' "$SB/u.patched" > "$SB/u.bad"
awk -v MODE=check -v RECIPE="$OPTSRC/recipe" -f "$OPTSRC/smedit.awk" "$SB/u.bad" >/dev/null 2>&1; [ "$?" -ne 0 ] && ok || bad "9 smedit: dep con lai phai fail"

# =================== 6g. Version + dau update: ban ghi installed-state, so sanh version/build ===================
RECD="$DP/installer-state"
fakev() { # $1 = version, $2 = build: chi con fakea (1 package -> terminal vao thang), probe co san
    mkpkgs; rm -rf "$USB/packages"; mkfake fakea
    sed -i.b -e "s#^version=.*#version=$1#" "$USB/packages/fakea/package.conf"; echo "build=$2" >> "$USB/packages/fakea/package.conf"
    rm -f "$USB/packages/fakea/package.conf.b"; pkgsums fakea; : > "$SB/probe_fakea"; rm -rf "$RECD"
}
fakeset() { mkdir -p "$RECD"; printf '%s\n' "$1" > "$RECD/fakea"; }
fakev 3.9 aaaaaaaa; runit 1; eq "6g: khong ban ghi -> install rc" "$?" 0
has "6g: khong ban ghi -> update" "fakea 3.9:update" "$SB/stdout.txt"
eq "6g: install ghi ban ghi" "$(cat "$RECD/fakea" 2>/dev/null)" "3.9|aaaaaaaa"
runit 1; has "6g: cung version+build -> current" "fakea 3.9:current" "$SB/stdout.txt"
fakev 3.9 bbbbbbbb; fakeset "3.9|aaaaaaaa"; runit 1; has "6g: cung version khac build -> update" "fakea 3.9:update (installed 3.9)" "$SB/stdout.txt"
eq "6g: ban ghi cap nhat build" "$(cat "$RECD/fakea" 2>/dev/null)" "3.9|bbbbbbbb"
fakev 3.10 cccccccc; fakeset "3.9|aaaaaaaa"; runit 1; has "6g: 3.10 > 3.9 -> update" "fakea 3.10:update (installed 3.9)" "$SB/stdout.txt"
fakev 3.9 cccccccc; fakeset "3.10|cccccccc"; runit 1; has "6g: 3.9 < 3.10 -> older" "fakea 3.9:older (installed 3.10)" "$SB/stdout.txt"
eq "6g: install older ghi 3.9" "$(cat "$RECD/fakea" 2>/dev/null)" "3.9|cccccccc"
fakev 1.0 aaaaaaaa; fakeset "1|aaaaaaaa"; runit 1; has "6g: 1 == 1.0 -> current" "fakea 1.0:current" "$SB/stdout.txt"
fakev 1.0 aaaaaaaa; fakeset "junk"; runit 1; has "6g: ban ghi rac -> update" "fakea 1.0:update" "$SB/stdout.txt"
fakev 1.0 aaaaaaaa; fakeset "0.07|aaaaaaaa"; runit 1; has "6g: 0.07 (khong octal) < 1.0 -> update" "fakea 1.0:update (installed 0.07)" "$SB/stdout.txt"
fakev 1.0 aaaaaaaa; rm -f "$SB/probe_fakea"; fakeset "1.0|aaaaaaaa"; runit 1; has "6g: chua cai bo qua ban ghi" "fakea 1.0:none" "$SB/stdout.txt"
fakev 2.0 aaaaaaaa; fakeset "1.0|aaaaaaaa"; echo 'pkg_fakea_install() { fail "boom"; }' >> "$USB/packages/fakea/package.sh"; pkgsums fakea
runit 1; [ "$?" -ne 0 ] && ok || bad "6g: install loi phai fail rc"
[ ! -e "$RECD/fakea" ] && ok || bad "6g: install loi con ban ghi"
fakev 2.0 aaaaaaaa; fakeset "2.0|aaaaaaaa"; runit 2; eq "6g: uninstall rc" "$?" 0
[ ! -e "$RECD" ] && ok || bad "6g: uninstall con ban ghi/thu muc"

echo "installer: $PASS pass, $FAIL fail"
[ "$FAIL" -eq 0 ]
