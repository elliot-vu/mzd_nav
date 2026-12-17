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
trap 'rm -rf "$SB"' EXIT INT TERM
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); }
bad() { FAIL=$((FAIL+1)); echo "FAIL: $1"; }
eq()  { [ "$2" = "$3" ] && ok || bad "$1: got '$2' want '$3'"; }
has() { grep -qF -- "$2" "$3" 2>/dev/null && ok || bad "$1: thieu '$2' trong $3"; }
hasnt() { grep -qF -- "$2" "$3" 2>/dev/null && bad "$1: con '$2' trong $3" || ok; }
cnt() { grep -cF -- "$1" "$2" 2>/dev/null; }

sh -n "$RUN" && ok || bad "sh -n run.sh"
if command -v dash >/dev/null 2>&1; then dash -n "$RUN" && ok || bad "dash -n run.sh"; fi

DP="$SB/data_persist"; JCI="$SB/jci"; ETC="$SB/etc"; USB="$SB/usb"
HOOK="$DP/cp-hud-mod/libpatch-blmjcicarplay.so"
mkdir -p "$SB/tmp" "$DP" "$JCI/sm" "$JCI/gui/apps/vehsettings/js" "$ETC" "$USB/app"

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
REBOOT_LOG="$SB/reboots"; export REBOOT_LOG
grep -q "$DP" "$USB/run.sh" && ok || bad "sed sandbox"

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
    rm -rf "$DP" "$JCI/sm" "$ETC"; mkdir -p "$DP" "$JCI/sm" "$ETC" "$JCI/gui/apps/vehsettings/js"
    mkconf "$JCI/sm/sm.conf"; mkconf "$JCI/sm/sm_WCP.conf"; mkmaster
    echo "// not the real vehsettingsApp.js" > "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js"
    rm -rf "$USB/logs" "$SB/reboots" "$SB/tmp/mazda-hud-installer.lock"
}
mkpayload() {
    rm -rf "$USB/app"; mkdir -p "$USB/app"
    echo "fake-hud-so-v1" > "$USB/app/libpatch-blmjcicarplay.so"
    echo "fake-btle-so-v1" > "$USB/app/libbtle_shim.so"
    printf '#!/bin/sh\necho fake-usercfg-v1\n' > "$USB/app/usercfg"
    cp "$SETROW" "$USB/app/settings-row.sh"
    head -c 4096 /dev/zero > "$USB/app/vn_speed_waze.idx"
    echo lanes > "$USB/app/vn_lanes_waze.idx"
    : > "$USB/app/checksums.txt"
    for f in libpatch-blmjcicarplay.so libbtle_shim.so usercfg settings-row.sh vn_speed_waze.idx vn_lanes_waze.idx; do
        printf '%s %s %s\n' "$(md5sum "$USB/app/$f" | awk '{print $1}')" "$(wc -c < "$USB/app/$f" | tr -d ' ')" "$f" >> "$USB/app/checksums.txt"
    done
}
runit() { # $1 = lua chon menu; tra ve rc; log: $USB/logs/<mode>.log
    printf '%s\n' "$1" | sh "$USB/run.sh" >"$SB/stdout.txt" 2>"$SB/stderr.txt" </dev/stdin; return $?
}
snap() { # snapshot trang thai he thong (noi dung + cay thu muc)
    { find "$DP" "$JCI" "$ETC" -type d | sort
      find "$DP" "$JCI" "$ETC" -type f | sort | while read -r f; do cksum "$f"; done; } 2>/dev/null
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
cmp -s "$USB/app/libpatch-blmjcicarplay.so" "$HOOK" && ok || bad ".so khong duoc cai"
cmp -s "$USB/app/libbtle_shim.so" "$DP/btle_shim/libbtle_shim.so" && ok || bad "btle shim khong duoc cai"
for f in vn_speed_waze.idx vn_lanes_waze.idx settings-row.sh; do
    cmp -s "$USB/app/$f" "$DP/splimd/$f" && ok || bad "payload $f khong duoc chep"
done
[ ! -e "$DP/splimd/vn_speed_hkt.idx" ] && ok || bad "optional vang thi khong duoc tao"
cmp -s "$USB/app/usercfg" "$DP/usercfg/usercfg" && ok || bad "usercfg binary khong duoc cai"
[ -x "$DP/usercfg/usercfg" ] && ok || bad "usercfg khong executable"
[ ! -e "$DP/splimd/usercfg" ] && ok || bad "usercfg khong duoc nam trong splimd"
[ ! -e "$DP/splimd/config" ] && ok || bad "khong con ghi config o splimd"
eq "config mac dinh" "$(cat "$DP/usercfg/config")" "enabled=1
source=waze
lanes=1
autostreet=0"
[ -f "$SB/reboots" ] && ok || bad "khong goi reboot"
[ ! -d "$SB/tmp/mazda-hud-installer.lock" ] && ok || bad "lock con sot"
has "log install" "install finished" "$USB/logs/install.log"
hasnt "settings khong va firmware lech" SplimdSource "$JCI/gui/apps/vehsettings/js/vehsettingsApp.js"
snap_inst=$(snap)
sm_inst=$(cat "$JCI/sm/sm.conf")

# =================== 2. Cai lai (idempotent, giu config) ===================
printf 'enabled=0\nsource=hkt\nlanes=2\nautostreet=1\n' > "$DP/usercfg/config"
rm -f "$SB/reboots"
runit 1; eq "reinstall rc" "$?" 0
has "menu Update" "Update" "$SB/stdout.txt"
eq "reinstall: sm.conf giu nguyen" "$(cat "$JCI/sm/sm.conf")" "$sm_inst"
eq "reinstall: hook x1" "$(cnt "$HOOK" "$JCI/sm/sm.conf")" 1
eq "reinstall: bds x1" "$(cnt '<!--btle_shim-->' "$JCI/sm/sm_WCP.conf")" 1
eq "reinstall: usercfg marker x2" "$(cnt '<!--usercfg-->' "$JCI/sm/sm.conf")" 2
eq "reinstall: usercfg service x1" "$(cnt 'name="usercfg"' "$JCI/sm/sm_WCP.conf")" 1
eq "reinstall: config giu" "$(cat "$DP/usercfg/config")" "enabled=0
source=hkt
lanes=2
autostreet=1"
cmp -s "$SB/orig.conf" "$DP/sm.conf.bak_precphud" && ok || bad "reinstall: backup bi ghi de"
[ -f "$SB/reboots" ] && ok || bad "reinstall khong reboot"
has "log update" "update finished" "$USB/logs/update.log"
# cap nhat payload moi -> .so moi duoc chep
echo "fake-hud-so-v2" > "$USB/app/libpatch-blmjcicarplay.so"
sed '/libpatch-blmjcicarplay.so$/d' "$USB/app/checksums.txt" > "$SB/ck"
printf '%s %s %s\n' "$(md5sum "$USB/app/libpatch-blmjcicarplay.so" | awk '{print $1}')" "$(wc -c < "$USB/app/libpatch-blmjcicarplay.so" | tr -d ' ')" libpatch-blmjcicarplay.so >> "$SB/ck"
cp "$SB/ck" "$USB/app/checksums.txt"
runit 1; eq "update payload moi rc" "$?" 0
cmp -s "$USB/app/libpatch-blmjcicarplay.so" "$HOOK" && ok || bad ".so khong duoc cap nhat"
eq "update: hook van x1" "$(cnt "$HOOK" "$JCI/sm/sm.conf")" 1
printf '#!/bin/sh\necho fake-usercfg-v2\n' > "$USB/app/usercfg"
sed '/ usercfg$/d' "$USB/app/checksums.txt" > "$SB/ck"
printf '%s %s %s\n' "$(md5sum "$USB/app/usercfg" | awk '{print $1}')" "$(wc -c < "$USB/app/usercfg" | tr -d ' ')" usercfg >> "$SB/ck"
cp "$SB/ck" "$USB/app/checksums.txt"
runit 1; eq "update usercfg moi rc" "$?" 0
cmp -s "$USB/app/usercfg" "$DP/usercfg/usercfg" && ok || bad "usercfg khong duoc cap nhat"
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
printf 'enabled=0\nsource=hkt\nlanes=2\nautostreet=2\n' > "$DP/splimd/config"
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
f_badsum() { echo corrupted-different-size > "$USB/app/libpatch-blmjcicarplay.so"; }
f_badmd5() { printf 'fake-hud-so-v9' > "$USB/app/libpatch-blmjcicarplay.so"
             sz=$(wc -c < "$USB/app/libpatch-blmjcicarplay.so" | tr -d ' ')
             # cung kich thuoc, khac md5
             head -c "$(grep libpatch "$USB/app/checksums.txt" | awk '{print $2}')" /dev/zero > "$USB/app/libpatch-blmjcicarplay.so"; }
f_miss_idx() { rm -f "$USB/app/vn_speed_waze.idx"; }
f_miss_uc()  { rm -f "$USB/app/usercfg"; }
f_foreign_uc() { sed 's#<service name="bds"#<service type="process" name="usercfg" path="/x/other"/>\n    <service name="bds"#' "$JCI/sm/sm.conf" > "$SB/x" && cp "$SB/x" "$JCI/sm/sm.conf"; }
f_miss_so()  { rm -f "$USB/app/libbtle_shim.so"; }
f_empty()    { : > "$USB/app/vn_speed_waze.idx"; }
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
    has "$c: reset_board khoi phuc" 'reset_board="yes"' "$JCI/sm/$c"
    cmp -s "$SB/orig.conf" "$JCI/sm/$c" && ok || bad "$c: khong giong goc sau uninstall"
done
has "NaviSupported khoi phuc" '<value>FALSE</value>' "$ETC/devmgr_config_master.xml"
for d in "$DP/splimd" "$DP/cp-hud-mod" "$DP/btle_shim" "$DP/usercfg"; do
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
eq "vong doi usercfg x2" "$(cnt '<!--usercfg-->' "$JCI/sm/sm.conf")" 2

# =================== 6. Save Logs ===================
mksys; mkpayload; runit 1
before=$(snap); rm -f "$SB/reboots"
runit 3; eq "save logs rc" "$?" 0
[ -s "$USB/logs/diag.log" ] && ok || bad "thieu diag.log"
[ -f "$USB/logs/usercfg_config.txt" ] && ok || bad "thieu usercfg_config.txt"
[ -f "$USB/logs/usercfg_dir.txt" ] && ok || bad "thieu usercfg_dir.txt"
[ -f "$USB/logs/usercfg_sm_entry.txt" ] && ok || bad "thieu usercfg_sm_entry.txt"
has "diag co usercfg entry" 'name="usercfg"' "$USB/logs/usercfg_sm_entry.txt"
[ -f "$USB/logs/splimd_dir.txt" ] && ok || bad "thieu splimd_dir.txt"
eq "save logs khong doi he thong" "$(snap)" "$before"
[ ! -f "$SB/reboots" ] && ok || bad "save logs khong duoc reboot"
# menu thoat
runit 9; eq "menu thoat rc" "$?" 0
eq "thoat khong doi" "$(snap)" "$before"

echo "installer: $PASS pass, $FAIL fail"
[ "$FAIL" -eq 0 ]
