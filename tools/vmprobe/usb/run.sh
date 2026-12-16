#!/bin/sh
# vmprobe: bo cai USB DOC LAP, chi tim hieu luong video/du lieu CarPlay (khong dung toi HUD mod).
#   Video CarPlay duoc giai ma trong /usr/bin/carplayd (gst 0.10 + mfw_vpudec + v4lsink), nen probe duoc
#   inject vao carplayd (khong phai jciCARPLAY).
#   Modes: Install (safe: jciCARPLAY) = libvmprobe_diag.so ONLY in jciCARPLAY (fb dumper, khong dong carplayd);
#          Install (diag) = libvmprobe_diag.so trong carplayd (chi log tin hieu/exit); Install (full) = libvmprobe.so day du trong carplayd.
#          Mode ghi vao /jci/vmprobe/mode. Cac mode deu chep .so chon vao /jci/vmprobe/libvmprobe.so.
#   Install:   chep libvmprobe.so -> /jci/vmprobe/ (rootfs, carplayd chay truoc khi /data_persist mount),
#              them vao LD_PRELOAD cua dich vu carplayd trong sm.conf + sm_WCP.conf (GIU cac muc khac),
#              go muc vmprobe cu khoi khoi jciCARPLAY (ban truoc) -> reboot. Log/dump: /data_persist/vmprobe/.
#   Uninstall: go muc vmprobe khoi carplayd (+ jciCARPLAY cu), khoi phuc reset_board, xoa /jci/vmprobe
#              va /data_persist/vmprobe + backup -> reboot.
#   Save Logs: chep log/dump/binary/thu vien lien quan ra USB logs/vmprobe/ (khong reboot).
# KHONG dong toi: .so HUD (muc HUD trong LD_PRELOAD cua jciCARPLAY), settings JS, idx, /data_persist/splimd.
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH

SELF=$(readlink -f "$0" 2>/dev/null) || exit 1
MYDIR=$(dirname "$SELF")
APP="$MYDIR/app"

PROBE_DIR=/data_persist/vmprobe            # log + dump (probe tu mkdir; co the chua mount luc carplayd khoi dong)
SO_DIR=/jci/vmprobe                        # .so nam tren rootfs (da remount rw de sua sm.conf)
PROBE_SO="$SO_DIR/libvmprobe.so"
RESET_ORIG="$SO_DIR/carplayd_reset.orig"   # dong: "<ten conf> <goc>" (reset_board cua carplayd) | "jci_<ten conf> <goc>" (jciCARPLAY, mode safe)
MODE_FILE="$SO_DIR/mode"
OLD_SO=/data_persist/vmprobe/libvmprobe.so # ban truoc: probe nam trong LD_PRELOAD cua jciCARPLAY (chi de don dep)
OLD_RESET="$PROBE_DIR/reset_board.orig"    # ban truoc: dong "<conf> <reset goc cua jciCARPLAY>"
OLD_LLP="$PROBE_DIR/llp_added"             # ban truoc: conf ma ta da them LD_LIBRARY_PATH vao jciCARPLAY
CONFS="/jci/sm/sm.conf /jci/sm/sm_WCP.conf"
LOCK=/tmp/vmprobe-installer.lock
TMP=""
ROOT_WAS_RO=0
ROOT_CHANGED=0
LOCKED=0
KIND=""
MOD_NAME="VM Probe (CarPlay stream discovery)"
DONE_NOTE=""

log() { printf '[vmprobe-installer] %s\n' "$*"; }
message() {
    if [ -x /jci/tools/jci-dialog ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --info --title="$MOD_NAME" \
            --text="$1" --no-cancel 2>/dev/null &
    else
        printf '[INFO] %s\n' "$1"
    fi
}
cleanup() {
    [ -z "$TMP" ] || rm -f "$TMP" 2>/dev/null
    if [ "$ROOT_CHANGED" = 1 ] && [ "$ROOT_WAS_RO" = 1 ]; then
        sync
        mount -o remount,ro / 2>/dev/null || :
    fi
    [ "$LOCKED" != 1 ] || rmdir "$LOCK" 2>/dev/null || :
    :
}
fail() {
    log "ERROR: $*" >&2
    message "Operation FAILED: $*\nCheck logs/ on the USB drive. No reboot requested."
    sync
    exit 1
}
trap cleanup 0
trap 'exit 1' 1 2 15

# patch_svc <conf> <service> <token> <action> <reset> <always> <dropllp> <expect> : ket qua ra stdout.
#   Tim khoi <service ... name="<service>" ...> (bat ke kieu thuoc tinh/type/the mo tren nhieu dong).
#   action add    : them <token> vao CUOI LD_PRELOAD (cach nhau dau cach), giu muc khac; chua co LD_PRELOAD ->
#                   them dong LD_PRELOAD; reset_board "yes" -> "no" (giu nguyen khoang trang/dau nhay).
#          remove : bo dung muc <token>; dong LD_PRELOAD thanh rong -> xoa dong; neu da bo duoc muc nao va
#                   <reset> khac rong va (khong con muc nao || always=1) -> reset_board "no" -> <reset>;
#                   dropllp=1 + khong con muc nao -> xoa LD_LIBRARY_PATH (ban truoc ta da them).
#          query  : in reset_board hien tai cua khoi dich vu.   print: in nguyen khoi dich vu.
#   expect one: khong dung 1 khoi (hoac khoi tu dong/khong sua duoc) -> exit 1 (fail closed). any: chap nhan 0..n.
patch_svc() {
    awk -v svc="$2" -v probe="$3" -v action="$4" -v reset="$5" -v always="$6" -v dropllp="$7" -v expect="$8" '
    BEGIN { Q="[\"\047]"; nre="(^|[[:space:]])name[[:space:]]*=[[:space:]]*" Q svc Q; state=0; targets=0; bad=0 }
    function hastok(v,   n,j,part) {
        n=split(v,part,/[ \t:]+/)
        for(j=1;j<=n;j++) if(part[j]==probe) return 1
        return 0
    }
    # bo moi lan xuat hien cua token, giu nguyen phan con lai (khoang trang/dau : cua cac muc khac)
    function strip(v,   p,l,b,a,cb,ca) {
        l=length(probe)
        while ((p=index(v,probe))>0) {
            b=substr(v,1,p-1); a=substr(v,p+l)
            cb=(p==1) ? "" : substr(b,length(b),1)
            ca=substr(a,1,1)
            if ((p>1 && cb!=" " && cb!=":" && cb!="\t") || (ca!="" && ca!=" " && ca!=":" && ca!="\t")) break
            if (a!="" && p==1) a=substr(a,2)
            else if (p>1 && a=="") b=substr(b,1,length(b)-1)
            else if (p>1) a=substr(a,2)
            v=b a
        }
        return v
    }
    function setreset(line, from, to,   s,q) {
        if (!match(line, "reset_board[[:space:]]*=[[:space:]]*" Q "[^\"\047]*" Q)) return line
        s=substr(line,RSTART,RLENGTH)
        if (s !~ (Q from Q "$")) return line
        q=substr(s,length(s),1)
        s=substr(s,1,length(s)-length(from)-1) to q
        return substr(line,1,RSTART-1) s substr(line,RSTART+RLENGTH)
    }
    function curreset(t,   v) {
        if (!match(t, "reset_board[[:space:]]*=[[:space:]]*" Q "[^\"\047]*" Q)) return ""
        v=substr(t,RSTART,RLENGTH)
        sub("^[^\"\047]*[\"\047]","",v); sub("[\"\047].*$","",v)
        return v
    }
    function show(   i) { for (i=1;i<=lines;i++) print block[i] }
    function flush() { if (action!="print" && action!="query") show(); lines=0 }
    function decide(   t,rest) {
        t=tagtxt; sub(/>.*$/,">",t)
        rest=substr(tagtxt,length(t)+1)
        tagend=lines; target=0; selfclose=0
        if (t ~ nre) {
            targets++; target=1
            selfclose=(t ~ /\/[[:space:]]*>$/)
            tagonly=t
            if (selfclose || rest ~ /<\/service/) bad=1
        }
        if (!target || bad) { flush(); state=0 } else state=2
    }
    function newvalue(line, nv,   s,pre) {
        match(line, /env_value[[:space:]]*=[[:space:]]*"[^"]*"/)
        s=substr(line,RSTART,RLENGTH); pre=substr(s,1,index(s,"\""))
        return substr(line,1,RSTART-1) pre nv "\"" substr(line,RSTART+RLENGTH)
    }
    function emit(   i,line,first,seen,remaining,tmp,v,stripped,ind,m) {
        if (action=="query") { print curreset(tagonly); return }
        if (action=="print") { show(); return }
        first=0; seen=0; remaining=0; stripped=0
        for (i=tagend+1;i<=lines;i++) {
            line=block[i]
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/) llpline[i]=1
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
                if (line !~ /env_value[[:space:]]*=[[:space:]]*"[^"]*"/) { bad=1; return }
                v=line; sub(/^.*env_value[[:space:]]*=[[:space:]]*"/,"",v); sub(/".*$/,"",v)
                if (!first) first=i
                isld[i]=1; oldv[i]=v
                if (hastok(v)) seen=1
                if (action=="add") newv[i]=v
                else { newv[i]=strip(v); if (newv[i]!=v) { stripped=1; chg[i]=1 } }
            }
        }
        if (action=="add" && first && !seen) { v=newv[first]; newv[first]=(v=="" ? probe : v " " probe); chg[first]=1 }
        for (i=tagend+1;i<=lines;i++) if (isld[i] && newv[i]!="") {
            tmp=newv[i]; gsub(/[ \t:]+/," ",tmp); if (tmp!=" " && tmp!="") remaining++
        }
        for (i=1;i<=lines;i++) {
            line=block[i]
            if (i<=tagend) {
                if (action=="add") line=setreset(line,"yes","no")
                else if (stripped && reset!="" && (remaining==0 || always==1)) line=setreset(line,"no",reset)
                print line
                if (i==tagend && action=="add" && !first) {
                    ind="            "
                    if (lines>tagend+1) { m=block[tagend+1]; if (match(m,/^[ \t]*/)) ind=substr(m,1,RLENGTH) }
                    print ind "<environ_var env_name=\"LD_PRELOAD\" env_value=\"" probe "\"/>"
                }
                continue
            }
            if (isld[i]) {
                if (chg[i] && newv[i]=="" && action=="remove") continue
                if (chg[i]) line=newvalue(line, newv[i])
                print line
            } else if (action=="remove" && dropllp==1 && stripped && remaining==0 && llpline[i]) {
                # LD_LIBRARY_PATH do ta them (ban truoc): bo
            } else print line
        }
    }
    state==0 {
        if ($0 ~ /<service([[:space:]]|>|$)/) {
            lines=0; block[++lines]=$0
            tagtxt=substr($0,index($0,"<service"))
            if (tagtxt ~ />/) decide(); else state=1
            next
        }
        if (action!="print" && action!="query") print
        next
    }
    state==1 { block[++lines]=$0; tagtxt=tagtxt " " $0; if ($0 ~ />/) decide(); next }
    state==2 { block[++lines]=$0; if ($0 ~ /<\/service[[:space:]]*>/) { emit(); state=0 } next }
    END { if (state!=0 || bad || (expect=="one" && targets!=1)) exit 1 }
    ' "$1"
}

hwclock --hctosys 2>/dev/null || :

# Remount the filesystem containing the USB folder read-write for logs.
MP="$MYDIR"
while [ "$MP" != / ] && ! awk -v p="$MP" '$2==p {f=1} END {exit !f}' /proc/mounts; do
    MP=$(dirname "$MP")
done
[ "$MP" = / ] || mount -o remount,rw "$MP" 2>/dev/null || :
mkdir -p "$MYDIR/logs" 2>/dev/null || :

# ==============================================================================
# Menu: Install | Uninstall | Save Logs
# ==============================================================================
if [ -x /jci/tools/jci-dialog ]; then
    killall -q jci-dialog 2>/dev/null || :
    /jci/tools/jci-dialog --3-button-dialog \
        --title="$MOD_NAME" \
        --text="What would you like to do?" \
        --ok-label="Install (safe: jciCARPLAY)" \
        --cancel-label="More..." \
        --button3-label="Save Logs"
    case "$?" in
        0) MODE=install; KIND=safe ;;
        1)
            killall -q jci-dialog 2>/dev/null || :
            /jci/tools/jci-dialog --3-button-dialog \
                --title="$MOD_NAME" \
                --text="More options" \
                --ok-label="Install (diag)" \
                --cancel-label="Install (full)" \
                --button3-label="Uninstall"
            case "$?" in
                0) MODE=install; KIND=diag ;;
                1) MODE=install; KIND=full ;;
                2) MODE=uninstall ;;
                *) exit 0 ;;
            esac ;;
        2) MODE=logs ;;
        *) exit 0 ;;
    esac
else
    echo "=== $MOD_NAME ==="
    echo "1) Install (safe: jciCARPLAY, recommended)   2) Install (diag)   3) Install (full)"
    echo "4) Uninstall   5) Save Logs   *) Exit"
    printf "Select [1-5]: "; read CHOICE
    case "$CHOICE" in
        1) MODE=install; KIND=safe ;;
        2) MODE=install; KIND=diag ;;
        3) MODE=install; KIND=full ;;
        4) MODE=uninstall ;;
        5) MODE=logs ;;
        *) exit 0 ;;
    esac
fi

exec >> "$MYDIR/logs/vmprobe_${MODE}.log" 2>&1
log "$MOD_NAME: $MODE $KIND ($(date 2>/dev/null))"

# ==============================================================================
# Save Logs (khong reboot, khong doi gi tren xe)
# ==============================================================================
run_to() {   # run_to <sec> cmd... : gioi han thoi gian (busybox co the thieu timeout)
    _t=$1; shift
    "$@" 2>&1 &
    _p=$!
    ( sleep "$_t"; kill $_p 2>/dev/null ) >/dev/null 2>&1 &
    _k=$!
    wait $_p 2>/dev/null
    kill $_k 2>/dev/null
    return 0
}

sys_snapshot() {
    echo "=== VMPROBE SYSTEM SNAPSHOT ($(date 2>/dev/null)) ==="
    echo "--- uname / version ---"
    uname -a 2>&1 || :
    cat /jci/version.ini 2>/dev/null || :
    echo "--- uptime ---"
    uptime 2>&1 || :
    echo "--- ps ---"
    ps 2>&1 || :
    if [ -n "$(pidof carplayd 2>/dev/null)" ]; then echo "CARPLAYD PRESENT: yes (pid $(pidof carplayd 2>/dev/null))"; else echo "CARPLAYD PRESENT: NO (not running)"; fi
    echo "--- carplayd processes (pid ppid state, from /proc/<pid>/stat) ---"
    for _d in /proc/[0-9]*; do
        [ -r "$_d/stat" ] || continue
        _c=$(cat "$_d/comm" 2>/dev/null)
        [ "$_c" = carplayd ] || continue
        _st=$(cat "$_d/stat" 2>/dev/null)
        _r=${_st#*) }
        set -- $_r
        echo "carplayd pid=${_d#/proc/} state=$1 PPID=$2"
    done
    echo "--- /tmp/vmprobe_crash.log ---"
    cat /tmp/vmprobe_crash.log 2>&1 || :
    echo "--- /tmp/vmprobe_exit.log (exit/_exit calls) ---"
    cat /tmp/vmprobe_exit.log 2>&1 || :
    echo "--- /tmp/vmprobe_diag.log ---"
    cat /tmp/vmprobe_diag.log 2>&1 || :
    echo "--- $PROBE_DIR/diag.log ---"
    cat "$PROBE_DIR/diag.log" 2>&1 || :
    echo "--- $PROBE_DIR/fb.log ---"
    cat "$PROBE_DIR/fb.log" 2>&1 || :
    echo "--- $SO_DIR/mode ---"
    cat "$SO_DIR/mode" 2>&1 || :
    echo "--- dmesg (full) ---"
    dmesg 2>&1 || :
    echo "--- logread ---"
    if command -v logread >/dev/null 2>&1; then logread 2>&1 || :; else echo "(no logread)"; fi
    echo "--- ls -la /tmp /tmp/log* /var/log ---"
    ls -la /tmp /tmp/log* /var/log 2>&1 || :
    echo "--- files named *sm*log* under /tmp /var ---"
    find /tmp /var -name '*sm*log*' 2>/dev/null || :
    echo "--- latch files in $PROBE_DIR (crashed/disabled) ---"
    ls -la "$PROBE_DIR/crashed" "$PROBE_DIR/disabled" 2>&1 || :
    echo "--- sm.conf / sm_WCP.conf: carplayd block (full) ---"
    for C in $CONFS; do
        [ -f "$C" ] || continue
        echo "# $C"
        patch_svc "$C" carplayd "$PROBE_SO" print "" 0 0 any 2>&1 || :
    done
    echo "--- sm.conf / sm_WCP.conf: jciCARPLAY block ---"
    for C in $CONFS; do
        [ -f "$C" ] || continue
        echo "# $C"
        patch_svc "$C" jciCARPLAY "$PROBE_SO" print "" 0 0 any 2>&1 || :
    done
    echo "--- /tmp/vmprobe_loaded.log (which processes loaded the probe) ---"
    cat /tmp/vmprobe_loaded.log 2>&1 || :
    echo "--- ls -la $SO_DIR ---"
    ls -la "$SO_DIR" 2>&1 || :
    echo "--- v4l: /sys/class/video4linux/*/name ---"
    for N in /sys/class/video4linux/*/name; do
        [ -f "$N" ] || continue
        echo "$N: $(cat "$N" 2>/dev/null)"
    done
    ls -l /dev/video* 2>&1 || :
    echo "--- /dev/fb* /dev/mxc* ---"
    ls -l /dev/fb* /dev/mxc* 2>&1 || :
    echo "--- /dev listing: mxc* video* fb* ipu* galcore ---"
    ls -l /dev/mxc* /dev/video* /dev/fb* /dev/ipu* /dev/galcore* 2>&1 || :
    echo "--- /proc/interrupts ---"
    cat /proc/interrupts 2>&1 || :
    echo "--- /sys/class/graphics/fb*/ attributes ---"
    for D in /sys/class/graphics/fb*; do
        [ -d "$D" ] || continue
        echo "# $D"
        for A in "$D"/*; do
            [ -f "$A" ] && [ -r "$A" ] || continue
            printf '%s: ' "${A##*/}"; head -c 300 "$A" 2>/dev/null | tr '\n' ' '; echo
        done
    done
    for _n in carplayd jciCARPLAY; do
        for _p in $(pidof $_n 2>/dev/null); do
            echo "--- $_n fds (readlink /proc/$_p/fd/*) ---"
            for _f in /proc/$_p/fd/*; do
                [ -e "$_f" ] || [ -L "$_f" ] || continue
                echo "${_f##*/} -> $(readlink "$_f" 2>/dev/null)"
            done
            if [ "$_n" = carplayd ]; then
                echo "--- carplayd /proc/$_p/maps ---"
                cat "/proc/$_p/maps" 2>&1 || :
            fi
        done
    done
    echo "--- /proc/fb ---"
    cat /proc/fb 2>&1 || :
    echo "--- df ---"
    df 2>&1 || :
    echo "--- ls $PROBE_DIR ---"
    ls -la "$PROBE_DIR" 2>&1 || :
    echo "--- processes whose maps mention gst|vpu|ipu|h264|airplay ---"
    for P in /proc/[0-9]*; do
        [ -r "$P/maps" ] || continue
        _m=$(grep -a -i -E 'gst|vpu|ipu|h264|airplay' "$P/maps" 2>/dev/null | awk '{print $6}' | sort -u)
        [ -n "$_m" ] || continue
        echo "pid=${P#/proc/} cmdline=$(tr '\0' ' ' < "$P/cmdline" 2>/dev/null)"
        echo "$_m" | sed 's/^/    /'
    done
    echo "=== END SNAPSHOT ==="
}

if [ "$MODE" = logs ]; then
    message "Collecting logs to USB...\nDo not remove the USB drive."
    PD="$MYDIR/logs/vmprobe"
    mkdir -p "$PD" 2>/dev/null || :
    PCAP=153600   # KB
    PUSED=0
    probe_cp() {   # probe_cp <src> [dest-name]
        [ -f "$1" ] || return 0
        _n="${2:-${1##*/}}"
        _k=$(( $(wc -c < "$1" 2>/dev/null || echo 0) / 1024 + 1 ))
        [ $((PUSED + _k)) -gt "$PCAP" ] && { log "skip $1 (cap)"; return 0; }
        cp -f "$1" "$PD/$_n" 2>/dev/null && PUSED=$((PUSED + _k))
        return 0
    }
    KINDNOW=$(cat "$SO_DIR/mode" 2>/dev/null)
    case "$KINDNOW" in safe|diag) LEAN=1 ;; *) LEAN=0 ;; esac
    if [ "$LEAN" = 1 ]; then
        # ---- lean flow (safe/diag): USB writes are very slow -> target <= 4 MB, hard cap 5 MB, gzip when available
        PCAP=3072
        TMPD=/tmp/vmprobe_save.$$; mkdir -p "$TMPD" 2>/dev/null || :
        case "$PD" in */logs/vmprobe) rm -rf "$PD" 2>/dev/null || : ;; esac   # old run files only inside logs/vmprobe
        mkdir -p "$PD" 2>/dev/null || :
        if command -v gzip >/dev/null 2>&1; then GZ=1; else GZ=0; fi
        # time filter only for extra files in $PROBE_DIR (persistent); /tmp is tmpfs and known logs are always copied
        UP=$(cut -d' ' -f1 /proc/uptime 2>/dev/null); UP=${UP%%.*}
        case "$UP" in ''|*[!0-9]*) UP=0 ;; esac
        UPM=$(( UP / 60 + 2 ))
        : > "$TMPD/mm.t"
        if [ -n "$(find "$TMPD/mm.t" -mmin -1 2>/dev/null)" ]; then FMODE=mmin
        else
            OLDEST=$(ls -tr /tmp/redirlogs 2>/dev/null | head -n 1)
            if [ -n "$OLDEST" ] && [ -f "/tmp/redirlogs/$OLDEST" ] \
               && [ -n "$(find "$TMPD/mm.t" -newer "/tmp/redirlogs/$OLDEST" 2>/dev/null)" ]; then FMODE=newer
            else FMODE=none; fi
        fi
        log "time filter: $FMODE (uptime ${UP}s, window ${UPM} min)"
        fresh() {   # fresh <file>: 0 only if modified this boot; fail-safe = skip
            case "$FMODE" in
                mmin)  [ -n "$(find "$1" -type f -mmin -"$UPM" 2>/dev/null)" ] ;;
                newer) [ -n "$(find "$1" -type f -newer "/tmp/redirlogs/$OLDEST" 2>/dev/null)" ] ;;
                *) return 1 ;;
            esac
        }
        lean_put() {   # lean_put <src> <dest-name> [tail-bytes]: (tail) + gzip into a temp file, then copy if it fits the cap
            [ -f "$1" ] || return 0
            case "$1" in
                *.ppm) return 0 ;;
                "$PROBE_DIR"/msg.log|"$PROBE_DIR"/fb.log|"$PROBE_DIR"/diag.log|"$PROBE_DIR"/crash.log) ;;   # known capped logs: always
                "$PROBE_DIR"/*) fresh "$1" || { log "skip $1 (not from this boot)"; return 0; } ;;        # clock may be 1970 early, so only here
                *) ;;   # /tmp (tmpfs = this boot), $TMPD, $SO_DIR: no time filter
            esac
            _t="$TMPD/x.$$"
            if [ -n "$3" ]; then tail -c "$3" "$1" > "$_t" 2>/dev/null || return 0; else cp -f "$1" "$_t" 2>/dev/null || return 0; fi
            _dn="$2"
            if [ "$GZ" = 1 ] && gzip -c "$_t" > "$_t.gz" 2>/dev/null; then mv -f "$_t.gz" "$_t"; _dn="$2.gz"; fi
            _k=$(( $(wc -c < "$_t" 2>/dev/null || echo 0) / 1024 + 1 ))
            if [ $((PUSED + _k)) -gt "$PCAP" ]; then log "skip $1 (${_k} KB, cap)"; rm -f "$_t"; return 0; fi
            case "$_dn" in */*) mkdir -p "$PD/${_dn%/*}" 2>/dev/null || : ;; esac
            if cp -f "$_t" "$PD/$_dn" 2>/dev/null; then PUSED=$((PUSED + _k)); log "copied $1 (${_k} KB) [total ${PUSED} KB]"; fi
            rm -f "$_t"
            return 0
        }
        # ---- bluetooth (read-only; no scan/inquiry/up/down/reset). tg = 5 s timeout guard
        TGP=""
        if command -v timeout >/dev/null 2>&1; then
            if timeout 1 true >/dev/null 2>&1; then TGP="timeout 5"
            elif timeout -t 1 true >/dev/null 2>&1; then TGP="timeout -t 5"; fi
        fi
        tg() {
            if [ -n "$TGP" ]; then $TGP "$@" 2>&1; return 0; fi
            _o="$TMPD/tg.$$"; "$@" > "$_o" 2>&1 &
            _p=$!; _i=0
            while kill -0 "$_p" 2>/dev/null && [ "$_i" -lt 5 ]; do sleep 1; _i=$((_i + 1)); done
            kill -9 "$_p" 2>/dev/null || :
            wait "$_p" 2>/dev/null || :
            cat "$_o" 2>/dev/null; rm -f "$_o"; return 0
        }
        bt_snapshot() {
            echo "--- bluetooth ---"
            tg sh -c 'ls -la /sys/class/bluetooth /dev/ttymxc* /dev/rfcomm* /dev/hci* 2>&1'
            for _f in /sys/class/bluetooth/*/address /sys/class/bluetooth/*/type /sys/class/bluetooth/*/bus /sys/class/bluetooth/*/name; do
                [ -f "$_f" ] && echo "$_f: $(tg cat "$_f")"
            done
            if command -v hciconfig >/dev/null 2>&1; then echo "--- hciconfig -a ---"; tg hciconfig -a; fi
            if command -v hcitool >/dev/null 2>&1; then echo "--- hcitool dev ---"; tg hcitool dev; fi
            echo "--- ps (blue|bt|hci|bluego|dbus) ---"
            tg sh -c "ps 2>&1 | grep -iE 'blue|bt|hci|bluego|dbus' | grep -v grep"
            echo "--- lsmod / /proc/modules ---"
            tg lsmod; tg sh -c "grep -iE 'blue|bt|hci' /proc/modules 2>&1"
            echo "--- dmesg grep (tail 80) ---"
            tg sh -c "dmesg 2>&1 | grep -iE 'blue|hci|bt|l2cap|uart' | tail -n 80"
            echo "--- fds of bt/blue processes ---"
            for _d in /proc/[0-9]*; do
                [ -r "$_d/cmdline" ] || continue
                _c=$(tr '\0' ' ' < "$_d/cmdline" 2>/dev/null)
                case "$_c" in
                    *bluetoothd*|*bluego*|*hciattach*|*btattach*|*blue*|*/bt*|bt*|*" bt"*)
                        echo "pid ${_d#/proc/}: $_c"
                        tg ls -la "$_d/fd" ;;
                esac
            done
            for _f in /proc/net/bluetooth/*; do
                [ -f "$_f" ] && { echo "--- $_f ---"; tg cat "$_f"; }
            done
            return 0
        }
        lean_snapshot() {
            echo "=== VMPROBE LEAN SNAPSHOT ($(date 2>/dev/null)) ==="
            uname -a 2>&1 || :
            cat /jci/version.ini 2>/dev/null || :
            uptime 2>&1 || :
            echo "--- ps ---"; ps 2>&1 || :
            echo "--- $SO_DIR/mode ---"; cat "$SO_DIR/mode" 2>&1 || :
            echo "--- dmesg (tail 300) ---"
            dmesg 2>&1 | tail -n 300 || :
            bt_snapshot || :
            echo "=== END ==="
        }
        lean_snapshot > "$TMPD/snap.txt" 2>&1
        # jciCARPLAY: maps, fd links, environ (pid = process whose cmdline contains jciCARPLAY)
        JP=""
        for _d in /proc/[0-9]*; do
            [ -r "$_d/cmdline" ] || continue
            case "$(tr '\0' ' ' < "$_d/cmdline" 2>/dev/null)" in *jciCARPLAY*) JP=${_d#/proc/}; break ;; esac
        done
        {
            echo "jciCARPLAY pid=${JP:-none}"
            if [ -n "$JP" ]; then
                echo "--- maps ---"; cat "/proc/$JP/maps" 2>&1 || :
                echo "--- fd ---"
                for _f in /proc/$JP/fd/*; do echo "${_f##*/} -> $(readlink "$_f" 2>/dev/null)"; done
                echo "--- environ ---"; tr '\0' '\n' < "/proc/$JP/environ" 2>&1 || :
            fi
        } > "$TMPD/jci.txt" 2>&1
        log "step 1/2: text logs"
        lean_put "$TMPD/snap.txt" system_snapshot.txt
        lean_put "$TMPD/jci.txt" jcicarplay_proc.txt
        for f in "$PROBE_DIR"/msg.log "$PROBE_DIR"/fb.log "$PROBE_DIR"/diag.log "$PROBE_DIR"/crash.log; do lean_put "$f" "${f##*/}"; done
        for f in "$PROBE_DIR"/*; do
            [ -f "$f" ] || continue
            case "${f##*/}" in msg.log|fb.log|diag.log|crash.log|*.ppm|*.so|crashed|disabled) continue ;; esac
            [ "$(wc -c < "$f" 2>/dev/null || echo 0)" -le 1048576 ] && lean_put "$f" "probe_${f##*/}"
        done
        lean_put /tmp/carplay_bridge.log carplay_bridge.log 1048576
        lean_put /tmp/vmprobe_loaded.log vmprobe_loaded.log
        lean_put /tmp/vmprobe_diag.log vmprobe_diag.log
        lean_put "$SO_DIR/mode" mode.txt
        log "step 2/2: redirlogs + /tmp/*.log"
        for f in /tmp/redirlogs/*; do lean_put "$f" "redirlogs/${f##*/}" 1048576; done
        for f in /tmp/*.log; do
            [ -f "$f" ] || continue
            case "$f" in /tmp/carplay_bridge.log|/tmp/vmprobe_*) continue ;; esac
            lean_put "$f" "sys/$(echo "$f" | tr '/' '_')" 1048576
        done
        rm -rf "$TMPD"
    else
        sys_snapshot > "$PD/system_snapshot.txt" 2>&1
        for f in "$PROBE_DIR"/*; do
            [ -f "$f" ] || continue
            [ "${f##*/}" = libvmprobe.so ] && continue     # chinh no, khong can
            probe_cp "$f"
        done
        for f in /tmp/carplay_bridge.log*; do probe_cp "$f"; done
        probe_cp /tmp/vmprobe_loaded.log
        probe_cp /tmp/vmprobe.log
        probe_cp /tmp/vmprobe_crash.log
        probe_cp /tmp/vmprobe_exit.log
        probe_cp /tmp/vmprobe_diag.log
        probe_cp "$SO_DIR/mode" mode.txt
        # system logs: /tmp/*.log + /var/log/* (<= 2 MB each), then anything under /tmp /var/log mentioning carplayd (grep -l, capped)
        SYS="$PD/sys"; mkdir -p "$SYS" 2>/dev/null || :
        sys_cp() {   # sys_cp <file>: <= 2 MB, flat name
            [ -f "$1" ] || return 0
            _sz=$(wc -c < "$1" 2>/dev/null || echo 0)
            [ "$_sz" -le 2097152 ] || return 0
            _dn=$(echo "$1" | tr '/' '_')
            probe_cp "$1" "sys/$_dn"
        }
        for f in /tmp/*.log /var/log/* /var/log/*/*; do sys_cp "$f"; done
        grep -l -s -a carplayd /tmp/* /tmp/*/* /var/log/* /var/log/*/* 2>/dev/null | head -40 > "$PD/.cp.lst"
        while read -r f; do sys_cp "$f"; done < "$PD/.cp.lst"
        rm -f "$PD/.cp.lst"
        find /tmp /var -name '*sm*log*' 2>/dev/null | head -20 > "$PD/.sm.lst"
        while read -r f; do sys_cp "$f"; done < "$PD/.sm.lst"
        rm -f "$PD/.sm.lst"
        # Binaries / libs of the video path: fixed known paths (no pidof resolving).
        for L in /usr/bin/carplayd /usr/lib/libAirPlay.so /usr/lib/libAirPlaySupport.so \
                 /usr/lib/gstreamer-0.10/libmfw_vpu.so /usr/lib/gstreamer-0.10/libmfw_gst_v4lsink.so \
                 /usr/lib/libgstfsl* /jci/carplay/blmjcicarplay.so; do
            [ -f "$L" ] && probe_cp "$L"
        done
        # other libs listed in the maps snapshots ("# libs" section), filtered by lowercased basename
        for M in "$PROBE_DIR"/maps_*.txt; do
            [ -f "$M" ] || continue
            awk '/^# libs/ {f=1; next} /^#/ {f=0} f && /^\// {print}' "$M" 2>/dev/null
        done | sort -u | while read -r L; do
            LB=$(echo "${L##*/}" | tr 'A-Z' 'a-z')
            case "$LB" in jci*|*carplay*|*airplay*|*iap*|*gst*|*vpu*|*ipu*|*mfw*|*imx*|*h264*|*video*|*avc*|*screen*) echo "$L" ;; esac
        done > "$PD/.libs.lst" 2>/dev/null
        while read -r L; do probe_cp "$L"; done < "$PD/.libs.lst"
        rm -f "$PD/.libs.lst"
    fi
    log "copied ~${PUSED} KB to $PD"
    sync
    message "Logs saved to logs/vmprobe/ on USB!\nYou can remove the USB drive (no reboot needed)."
    sleep 5
    killall -q jci-dialog 2>/dev/null || :
    exit 0
fi

# ==============================================================================
# Common pre-flight & rw remount for install / uninstall
# ==============================================================================
mkdir "$LOCK" 2>/dev/null || fail "Another installation may be running"
LOCKED=1

[ -f /jci/sm/sm.conf ] || fail "Missing /jci/sm/sm.conf"

if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
    ROOT_WAS_RO=1
fi
mount -o remount,rw / || fail "Cannot remount root read-write"
ROOT_CHANGED=1
( echo 1 > "/sys/class/gpio/Watchdog Disable/value" ) 2>/dev/null || :
message "Running $MODE...\nDo not remove the USB drive."

backup_once() {
    if [ -e "$2" ] || [ -L "$2" ]; then
        [ -f "$2" ] && [ -s "$2" ] && [ ! -L "$2" ] || fail "Invalid backup: $2"
    else
        cp -p "$1" "$2" || fail "Backup failed: $1"
        cmp -s "$1" "$2" || fail "Backup verification failed: $1"
        log "Backup: $2"
    fi
}

# Verify payload file against app/checksums.txt (size always; md5 when md5sum exists).
verify_payload() {   # verify_payload <name> <file>
    _line=$(awk -v f="$1" '$3==f {print $1, $2; exit}' "$APP/checksums.txt" 2>/dev/null)
    [ -n "$_line" ] || return 1
    _em=${_line%% *}; _es=${_line#* }
    [ "$(wc -c < "$2" 2>/dev/null | tr -d ' ')" = "$_es" ] || return 1
    if command -v md5sum >/dev/null 2>&1; then
        [ "$(md5sum "$2" 2>/dev/null | awk '{print $1}')" = "$_em" ] || return 1
    fi
    return 0
}

has_line() {   # has_line <file> <line>
    [ -f "$1" ] && grep -x -F -q -- "$2" "$1" 2>/dev/null
}

# conf_vars <conf-name>: RST (reset_board goc cua carplayd, khi Uninstall) + LEG_RST/LEG_LLP (don dep ban truoc tren jciCARPLAY).
conf_vars() {
    RST=$(awk -v n="$1" '$1==n {print $2; exit}' "$RESET_ORIG" 2>/dev/null)
    LEG_RST=$(awk -v n="$1" '$1==n {print $2; exit}' "$OLD_RESET" 2>/dev/null)
    JRST=$(awk -v n="jci_$1" '$1==n {print $2; exit}' "$RESET_ORIG" 2>/dev/null)
    LEG_LLP=0
    has_line "$OLD_LLP" "$1" && LEG_LLP=1
    :
}

# build_conf <in> <out>: (1) go muc probe CU khoi jciCARPLAY (khong dong toi muc HUD),
# (2) install safe: go khoi carplayd, them vao CUOI LD_PRELOAD cua jciCARPLAY (sau muc HUD)
#     install diag|full: go khoi jciCARPLAY, them vao carplayd (dung 1 khoi) | uninstall: go khoi ca hai.
build_conf() {
    _t1="$2.1"; _t2="$2.2"
    patch_svc "$1" jciCARPLAY "$OLD_SO" remove "$LEG_RST" 0 "$LEG_LLP" any > "$_t1" 2>/dev/null || { rm -f "$_t1"; return 1; }
    [ -s "$_t1" ] || { rm -f "$_t1"; return 1; }
    _ok=1
    if [ "$MODE" = install ] && [ "$KIND" = safe ]; then
        patch_svc "$_t1" carplayd "$PROBE_SO" remove "$RST" 1 0 any > "$_t2" 2>/dev/null &&
            patch_svc "$_t2" jciCARPLAY "$PROBE_SO" add "" 0 0 one > "$2" 2>/dev/null || _ok=0
    elif [ "$MODE" = install ]; then
        patch_svc "$_t1" jciCARPLAY "$PROBE_SO" remove "$JRST" 0 0 any > "$_t2" 2>/dev/null &&
            patch_svc "$_t2" carplayd "$PROBE_SO" add "" 0 0 one > "$2" 2>/dev/null || _ok=0
    else
        patch_svc "$_t1" jciCARPLAY "$PROBE_SO" remove "$JRST" 0 0 any > "$_t2" 2>/dev/null &&
            patch_svc "$_t2" carplayd "$PROBE_SO" remove "$RST" 1 0 any > "$2" 2>/dev/null || _ok=0
    fi
    rm -f "$_t1" "$_t2"
    [ "$_ok" = 1 ] || { rm -f "$2"; return 1; }
    [ -s "$2" ]
}

# Kiem tra TRUOC khi doi gi: moi conf phai parse duoc (install: dung 1 khoi carplayd).
preflight_confs() {
    for CONF in $CONFS; do
        [ -f "$CONF" ] || continue
        [ ! -L "$CONF" ] || fail "Config is a symbolic link: $CONF"
        CN=$(basename "$CONF")
        conf_vars "$CN"
        _pf=$(mktemp /tmp/vmprobe.pf.XXXXXX) || fail "mktemp failed"
        if ! build_conf "$CONF" "$_pf"; then
            rm -f "$_pf" "$_pf.1" "$_pf.2"
            fail "Cannot patch $CONF (need exactly one carplayd/jciCARPLAY service with parseable LD_PRELOAD)"
        fi
        rm -f "$_pf" "$_pf.1" "$_pf.2"
    done
}

# Ap dung len tung conf (staged + mv). Dung $MODE.
apply_confs() {
    preflight_confs
    for CONF in $CONFS; do
        [ -f "$CONF" ] || continue
        CN=$(basename "$CONF")
        BAK="/data_persist/$CN.bak_prevmprobe"
        conf_vars "$CN"
        if [ "$MODE" = install ]; then
            backup_once "$CONF" "$BAK"
            _orig=$(patch_svc "$CONF" carplayd "$PROBE_SO" query "" 0 0 one 2>/dev/null)
            if [ "$_orig" = yes ] && ! grep -q "^$CN " "$RESET_ORIG" 2>/dev/null; then
                echo "$CN yes" >> "$RESET_ORIG" || fail "Cannot write $RESET_ORIG"
            fi
            if [ "$KIND" = safe ]; then
                _jorig=$(patch_svc "$CONF" jciCARPLAY "$PROBE_SO" query "" 0 0 one 2>/dev/null)
                if [ "$_jorig" = yes ] && ! grep -q "^jci_$CN " "$RESET_ORIG" 2>/dev/null; then
                    echo "jci_$CN yes" >> "$RESET_ORIG" || fail "Cannot write $RESET_ORIG"
                fi
            fi
            conf_vars "$CN"
        fi
        STAGE=$(mktemp "${CONF}.vmprobe.XXXXXX") || fail "Cannot stage $CONF"
        TMP="$STAGE"
        cp -p "$CONF" "$TMP" || fail "Cannot preserve permissions: $CONF"
        build_conf "$CONF" "$TMP" || fail "Cannot patch carplayd in $CONF"
        [ -s "$TMP" ] || fail "Empty patch result for $CONF"
        if cmp -s "$CONF" "$TMP"; then
            log "$CONF unchanged"
            rm -f "$TMP"
        else
            mv -f "$STAGE" "$CONF" || fail "Cannot replace $CONF"
            log "Updated carplayd/jciCARPLAY in $CONF"
        fi
        TMP=""
    done
}

run_install() {
    case "$KIND" in
        full) PAYLOAD=libvmprobe.so ;;
        safe|diag) PAYLOAD=libvmprobe_diag.so ;;
        *) fail "Unknown install kind: $KIND" ;;
    esac
    # Preflight (fail-closed): payload + checksum, conf parseable, BEFORE any change.
    [ -f "$APP/$PAYLOAD" ] && [ -s "$APP/$PAYLOAD" ] && [ -r "$APP/$PAYLOAD" ] \
        || fail "Missing/corrupt USB file: app/$PAYLOAD"
    verify_payload "$PAYLOAD" "$APP/$PAYLOAD" || fail "Checksum mismatch: app/$PAYLOAD"
    preflight_confs

    mkdir -p "$SO_DIR" || fail "Cannot create $SO_DIR"
    chmod 0755 "$SO_DIR" 2>/dev/null || :
    mkdir -p "$PROBE_DIR" || fail "Cannot create $PROBE_DIR"
    _stage=$(mktemp "$SO_DIR/.libvmprobe.so.XXXXXX") || fail "Cannot stage libvmprobe.so"
    TMP="$_stage"
    cp -f "$APP/$PAYLOAD" "$TMP" || fail "Copy $PAYLOAD failed"
    cmp -s "$APP/$PAYLOAD" "$TMP" || fail "Verify failed: $PAYLOAD"
    chmod 0644 "$TMP" 2>/dev/null || :
    mv -f "$TMP" "$PROBE_SO" || fail "Cannot replace $PROBE_SO"
    TMP=""
    echo "$KIND" > "$MODE_FILE" || fail "Cannot write $MODE_FILE"

    apply_confs
    # stale leftovers from older probe versions (install records in $SO_DIR are kept)
    rm -f "$PROBE_DIR"/*.ppm "$PROBE_DIR/msg.log" "$PROBE_DIR/fb.log" "$PROBE_DIR/diag.log" 2>/dev/null || :
    [ -e /tmp/.vmprobe_boot ] || : > /tmp/.vmprobe_boot 2>/dev/null || :
    rm -f "$PROBE_DIR/crashed" "$PROBE_DIR/disabled"     # re-arm the probe (latch from an earlier crash)
    rm -f "$OLD_SO" "$OLD_RESET" "$OLD_LLP"      # ban truoc da duoc don dep khoi jciCARPLAY
    case "$KIND" in
        safe) DONE_NOTE="\nA reboot is required. Mode safe: only jciCARPLAY is hooked (carplayd untouched). Use CarPlay with Vietmap Live ~5 minutes, then run Save Logs." ;;
        diag) DONE_NOTE="\nA reboot is required. Mode diag: signal/exit logging in carplayd. Start CarPlay, then (after carplayd dies or 5 minutes) run Save Logs." ;;
        *)    DONE_NOTE="\nA reboot is required. The probe runs by itself in the background (no menu). Use CarPlay with Vietmap Live for at least 5 minutes (include a music app full-screen), then run Save Logs." ;;
    esac
    log "install finished ($KIND)"
}

run_uninstall() {
    apply_confs
    rm -rf "$SO_DIR" "$PROBE_DIR"
    rm -f /data_persist/sm.conf.bak_prevmprobe /data_persist/sm_WCP.conf.bak_prevmprobe
    DONE_NOTE="\nVM Probe was removed."
    log "uninstall finished"
}

case "$MODE" in
    install)   run_install;   DONE_LBL=Install ;;
    uninstall) run_uninstall; DONE_LBL=Uninstall ;;
esac
sync
log "$MODE complete"
message "$DONE_LBL complete!$DONE_NOTE\nYou can remove the USB drive.\nRebooting in 5 seconds..."
sleep 5
killall -q jci-dialog 2>/dev/null || :
cleanup
ROOT_CHANGED=0
LOCKED=0
sync
reboot || fail "Reboot failed"
