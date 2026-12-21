#!/bin/sh
# settings-row.sh — thêm/gỡ các row splimd trong Settings > AD-Disp (HUD) của MZD.
#
# KHOÁ theo firmware 74.00.324A (version.ini + md5 file gốc), rồi VÁ TẠI CHỖ theo
# "mỏ neo" (anchor); KHÔNG thay cả file. Nguyên tắc AN TOÀN: fail-closed — nếu không khớp đủ
# anchor (đúng 1 lần) thì KHÔNG đổi gì và báo lỗi; luôn backup .org để gỡ.
#
#   sh settings-row.sh install   <vehsettingsApp.js>
#   sh settings-row.sh uninstall <vehsettingsApp.js>
#   sh settings-row.sh check     <vehsettingsApp.js>   # chỉ kiểm, không sửa
#   sh settings-row.sh current   <vehsettingsApp.js>   # exit 0 nếu đã vá bản hiện tại
#
# Hai điểm chèn:
#   1) 4 item vào CUỐI cả 3 list tab HUD, mỗi list bump itemCount +4:
#        _HUDTabCtxtDataListBrightnessControlOn      (context "HUDTab")
#        _HUDJ78TabCtxtDataListBrightnessControlOn   (context "HUDTabJ78", WHUD)
#        _CHUDJ36CtxtDataListBrightnessControlOn     (context "HUDTabJ36", CHUD — Mazda 2)
#      MMUI tự chọn context theo xe/loại HUD, nên vá cả 3 để row luôn hiện. (Bản v2 chỉ
#      vá HUDTab -> Mazda 2 dùng HUDTabJ36 nên không thấy row.)
#      Chèn ở CUỐI vì firmware truy cập item theo chỉ số cố định (HUDTab/J36: 0..5,
#      J78: 0..6, vòng for disable cũng cố định) -> item thêm không làm lệch gì.
#      Row 1 "Secondary source": chạm để xoay HKT <-> Waze (mặc định HKT; query source=hkt|waze; Vietmap luôn ưu tiên cao nhất, không chọn được).
#      Row 2 "Secondary source enabled": item styleOnOff (checkbox vẽ bên phải như Settings Mazda, value 1 = chọn, 2 = bỏ chọn, nhãn cố định); checkbox được chọn = fallback=1 (khi Vietmap không có giới hạn/làn thì HUD hiện của Waze/HKT; mặc định chọn). Chạm gửi fallback=<ngược lại trạng thái đã xác nhận>, checkbox vẽ theo trả lời usercfg; usercfg không trả lời -> bỏ chọn + "Unavailable" tới khi trả lời lại.
#      Row 3 "Auto Street/Lane": chạm để xoay Off -> Settings -> HUD direct (v7; mặc định Off;
#      query autostreet=0|1|2) — tự chuyển CHudNavigation 4->3 khi có gợi ý làn rồi về 4 (logic nằm trong .so;
#      1 = ghi registry qua Settings, 2 = gửi thẳng HUD).
#      Row 4 "Speed Limit Alert": đọc GET /speedalert sau khi sync settings (vào tab HUD), ghi PUT /speedalert alert=N (đích tường minh, JS tính; chưa biết trạng thái -> chỉ đọc, KHÔNG ghi đoán), bấm để chuyển Off → Visual → Audio & Visual → Off.
#   2) 1 case vào switch(appData) của _menuItemSelectCallback -> gọi listener
#      usercfg 127.0.0.1:47650 (chương trình riêng; GET|PUT /settings cho 3 row còn lại; GET|PUT /speedalert (D-Bus Mazda, chậm) cho Speed Limit Alert) bằng XHR (usercfg trả header CORS *, kể cả preflight OPTIONS), đồng
#      thời tự đổi nhãn row cho khớp trạng thái.
#
#   2b) (v6) Dong bo nhan khi vao tab HUD: 3 ham ContextIn (_HUDTabCtxtIn / _HUDJ78TabCtxtIn /
#      _CHUDJ36CtxtIn) goi them this._splimdSync() -> XHR GET /settings -> usercfg tra
#      "source=hkt;fallback=1;autostreet=1" -> _splimdApply() dat 3 bo dem + nhan + updateItems.
#      Moi lan toggle cung dung body tra ve de dat nhan (nguon su that = .so). XHR loi -> giu nhan cu.
#
#   3) Mở khoá mục "Navigation" ở Settings > AD-Disp > Display Information (CHUD J36)
#      khi KHÔNG có thẻ SD bản đồ: firmware chỉ khoá ở GUI (_cachedSDcardStatus) -> cho
#      người dùng chọn Off/Adaptive/Lane+TBT/Street+TBT bằng menu gốc (đi đúng đường
#      MMUI -> BLM -> HUD). Đánh dấu  /*splimd-navunlock*/  trên 2 dòng đổi.
#
# Marker nhận diện đã vá: chuỗi  SplimdSource

PORT=47650
MARKER="SplimdSource"
# Dau hieu ban va HIEN TAI (v22: row Secondary source enabled doi sang styleOnOff, checkbox ben phai (value 1/2); v21: row Secondary source enabled doi tu tick sang checkbox; v20: bo che do Demo cua Speed Limit Alert (Off/Visual/Audio & Visual); v19: doi nhan row dau thanh Secondary source; v18: row Secondary source HKT/Waze + row Secondary source enabled dang o tick, bo Off/Lane guide, itemCount +4; v17: them row Speed fallback On/Off, row Speed data chi Waze/HKT/Off, bo Vietmap; v16: GET/set; v15: Lane guide chi Off/On, bo Demo; v10: row Speed data 4 trang thai Waze/Vietmap/HKT/Off (them nguon HKT); v9: row Speed data 3 trang thai Waze/Vietmap/Off, bo OSM; v8: 4 trang thai OSM/Waze/Vietmap/Off; v7: row Auto 3 trang thai Off/Settings/HUD direct; v6: 3 row — Speed data + Lane guide + Auto Street/Lane — trong ca 3 list HUD + mo khoa Navigation J36 + dong bo nhan tu .so khi vao tab HUD). Ban cu (v1..v7, khong co CUR_SIG) -> go bang backup roi va lai.
CUR_SIG="splimd-v22-onoff"


# KHOA THEO FIRMWARE: chi va dung vehsettingsApp.js GOC cua MAZ_CMU-150_74.00.324A
# (da kiem layout list AD-Disp tren ban nay). Khac md5 -> KHONG sua gi.
LOCK_VER="74.00.324A"
LOCK_MD5="c7efc0822bd22e2566b6cfb06dbabf0a"
VER_INI="${SPLIMD_VER_INI:-/jci/version.ini}"

ACTION="$1"
F="$2"
[ -n "$ACTION" ] && [ -n "$F" ] || { echo "dung: $0 install|uninstall|check <file>"; exit 2; }
[ -f "$F" ] || { echo "LOI: khong thay file $F"; exit 2; }

# Backup tên RIÊNG của splimd (không dùng ".org" chung) để không đụng/khôi phục
# nhầm backup của mod khác hoặc bản firmware cũ sót lại.
BAK="$F.splimd.org"

# --- các anchor bắt buộc phải tồn tại đúng trong file gốc ---
need_anchors() {
    _ok=1
    for _l in _HUDTabCtxtDataListBrightnessControlOn _HUDJ78TabCtxtDataListBrightnessControlOn _CHUDJ36CtxtDataListBrightnessControlOn; do
        [ "$(grep -c "$_l[ \t]*=" "$F")" = 1 ] || { echo "  [thieu] $_l (dung 1 dinh nghia)"; _ok=0; }
    done
    for _l in _HUDTabCtxtIn _HUDJ78TabCtxtIn _CHUDJ36CtxtIn; do
        [ "$(grep -cE "prototype\.$_l[ \t]*=[ \t]*function" "$F")" = 1 ] || { echo "  [thieu] ham $_l (dung 1 dinh nghia)"; _ok=0; }
    done
    [ "$(grep -c 'case "HUDDisplayInformationJ36"' "$F")" = 1 ] || { echo "  [thieu] case HUDDisplayInformationJ36 (dung 1)"; _ok=0; }
    grep -qE "_menuItemSelectCallback[ \t]*=[ \t]*function" "$F" || { echo "  [thieu] dinh nghia _menuItemSelectCallback"; _ok=0; }
    grep -q "switch(appData)" "$F" || grep -q "switch (appData)" "$F" || { echo "  [thieu] switch(appData)"; _ok=0; }
    return $((1-_ok))
}

fw_version() {
    [ -f "$VER_INI" ] || { echo "?"; return; }
    _v=$(tr -d '\r' < "$VER_INI" | sed -n 's/^JCI_SW_VER=".*_\([0-9][0-9.]*\)".*/\1/p' | head -n 1)
    _p=$(tr -d '\r' < "$VER_INI" | sed -n 's/^JCI_SW_VER_PATCH="\([^"]*\)".*/\1/p' | head -n 1)
    echo "$_v$_p"
}
# $1 = file GOC (chua va) can kiem md5
version_locked_ok() {
    command -v md5sum >/dev/null 2>&1 || { echo "  [khoa] khong co md5sum -> khong xac minh duoc"; return 1; }
    _fv=$(fw_version)
    [ "$_fv" = "$LOCK_VER" ] || { echo "  [khoa] firmware=$_fv, chi ho tro $LOCK_VER"; return 1; }
    _m=$(md5sum "$1" 2>/dev/null | awk '{print $1}')
    [ "$_m" = "$LOCK_MD5" ] || { echo "  [khoa] md5 vehsettingsApp.js=$_m khac ban goc $LOCK_VER"; return 1; }
    return 0
}

is_current() { grep -qF "$CUR_SIG" "$F" && grep -qF "splimd-navunlock" "$F"; }

do_check() {
    echo "Kiem tra anchor trong: $F"
    _orig="$F"; grep -q "$MARKER" "$F" && [ -f "$BAK" ] && _orig="$BAK"
    if ! grep -q "$MARKER" "$_orig"; then
        version_locked_ok "$_orig" || { echo "  => SAI firmware/ban file, se KHONG va (an toan)."; return 1; }
    fi
    if need_anchors; then echo "  => DU anchor, co the va."; else echo "  => THIEU anchor, se KHONG va (an toan)."; return 1; fi
    if grep -q "$MARKER" "$F"; then echo "  (da co row splimd roi)"; fi
    return 0
}

do_install() {
    if grep -q "$MARKER" "$F"; then
        if is_current; then echo "Da cai roi (idempotent), bo qua."; return 0; fi
        # Ban va cu (v1, sai list) -> khoi phuc tu backup (phai dung ban goc) roi va lai.
        if [ -f "$BAK" ] && ! grep -q "$MARKER" "$BAK" && version_locked_ok "$BAK"; then
            cat "$BAK" > "$F" || { echo "LOI: khong khoi phuc duoc tu $BAK"; return 1; }
            echo "Nang cap: da go ban va cu tu backup, va lai (4 row) vao ca 3 list HUD."
        else
            echo "LOI: co ban va cu nhung khong co backup goc hop le -> KHONG sua gi."
            return 1
        fi
    fi
    version_locked_ok "$F" || { echo "LOI: khong dung firmware $LOCK_VER, KHONG sua gi."; return 1; }
    need_anchors || { echo "LOI: thieu anchor, KHONG sua gi."; return 1; }

    # Tới đây chắc chắn F CHƯA bị ta vá (đã qua kiểm MARKER ở trên) -> nội dung
    # hiện tại = trạng thái trước-khi-ta-vá, LUÔN backup đè để backup khớp đúng.
    cp "$F" "$BAK"

    TMP="$F.splimd.tmp"
    awk -v port="$PORT" '
    BEGIN { cur=""; inItems=0; bumped=0; nrows=0; nbump=0; doneSwitch=0; inSwitch=0; inJ36=0; nDis=0; nCar=0; doneHelpers=0; inCtxIn=0; nSync=0 }
    {
        line=$0

        # --- Khoi 1: chen 1 row vao CUOI moi list tab HUD (3 bien the do MMUI chon theo xe):
        #     HUDTab (_HUDTabCtxt...), HUDTabJ78 (WHUD), HUDTabJ36 (CHUD, vd Mazda 2) ---
        if (cur == "") {
            if (line ~ /_HUDTabCtxtDataListBrightnessControlOn[ \t]*=/) cur="hud"
            else if (line ~ /_HUDJ78TabCtxtDataListBrightnessControlOn[ \t]*=/) cur="j78"
            else if (line ~ /_CHUDJ36CtxtDataListBrightnessControlOn[ \t]*=/) cur="j36"
            if (cur != "" && (cur in done)) cur=""
            bumped=0; inItems=0
        }
        if (cur != "" && !bumped && line ~ /itemCount[ \t]*:[ \t]*[0-9]+/) {
            match(line, /itemCount[ \t]*:[ \t]*[0-9]+/)
            seg=substr(line, RSTART, RLENGTH)
            n=seg; sub(/.*:[ \t]*/, "", n); n=n+4
            pre=substr(line,1,RSTART-1); post=substr(line,RSTART+RLENGTH)
            print pre "itemCount : " n post
            bumped=1; nbump++
            next
        }
        if (cur != "" && bumped && !inItems && line ~ /items[ \t]*:[ \t]*\[/) { inItems=1; print line; next }
        # dong "]" dau tien cua items -> chen row o CUOI list (truoc "]")
        if (cur != "" && inItems && line ~ /^[ \t]*\]/) {
            print "            { appData : '\''SplimdSource'\'', text1 : '\''Secondary source: HKT'\'', hasCaret : false, itemStyle : '\''style01'\'' },"
            print "            { appData : '\''SplimdFallback'\'', text1 : '\''Secondary source enabled'\'', hasCaret : false, itemStyle : '\''styleOnOff'\'', value : 1 },"
            print "            { appData : '\''SplimdAutoStreet'\'', text1 : '\''Auto Street/Lane: Off'\'', hasCaret : false, itemStyle : '\''style01'\'' },"
            print "            { appData : '\''SplimdSpeedAlert'\'', text1 : '\''Speed Limit Alert'\'', label1 : '\''Unavailable'\'', hasCaret : false, itemStyle : '\''style06'\'' },"
            print line
            done[cur]=1; nrows++; cur=""; bumped=0; inItems=0
            next
        }

        # --- Khoi 4 (v6): dong bo nhan khi vao tab HUD. Chen helper truoc ham _HUDTabCtxtIn,
        #     va them this._splimdSync(); sau _HudInstalledStatusHandler(); trong 3 ham ContextIn.
        if (line ~ /prototype\._HUDTabCtxtIn[ \t]*=[ \t]*function/ && !doneHelpers) { printHelpers(); doneHelpers=1 }
        if (line ~ /prototype\._(HUDTab|HUDJ78Tab|CHUDJ36)CtxtIn[ \t]*=[ \t]*function/) inCtxIn=1
        if (inCtxIn && line ~ /_HudInstalledStatusHandler\(\);/) {
            print line
            print "    this._splimdSync(); /*splimd-sync*/"
            nSync++; inCtxIn=0
            next
        }

        # --- Khoi 3: mo khoa muc "Navigation" (CHUD) o man Display Information J36 khi KHONG
        #     co the SD ban do: nhanh else dang dat disabled=true/hasCaret=false -> doi thanh
        #     false/true (giu nguyen moi thu khac). Chi trong case "HUDDisplayInformationJ36".
        if (line ~ /case[ \t]*"HUDDisplayInformationJ36"[ \t]*:/) inJ36=1
        if (inJ36) {
            if (nDis==0 && line ~ /_CHUDDispInfoJ36List\.items\[0\]\.disabled[ \t]*=[ \t]*true;/) {
                sub(/disabled[ \t]*=[ \t]*true;/, "disabled = false; /*splimd-navunlock*/", line); nDis=1; print line; next
            }
            if (nCar==0 && nDis==1 && line ~ /_CHUDDispInfoJ36List\.items\[0\]\.hasCaret[ \t]*=[ \t]*false;/) {
                sub(/hasCaret[ \t]*=[ \t]*false;/, "hasCaret = true; /*splimd-navunlock*/", line); nCar=1; print line; next
            }
            if (line ~ /^[ \t]*break;/) inJ36=0
        }

        # --- Khoi 2: chen 1 case vao switch(appData) cua _menuItemSelectCallback ---
        # CHI latch o dong DINH NGHIA ham (= function), khong latch o tham chieu .bind()
        if (line ~ /_menuItemSelectCallback[ \t]*=[ \t]*function/) inSwitch=1
        if (inSwitch && doneSwitch==0 && (line ~ /switch[ \t]*\(appData\)/)) {
            print line
            # dong mo ngoac { cua switch co the cung dong hoac dong sau
            if (line ~ /\{/) {
                printSwitchCases()
                doneSwitch=1; inSwitch=0
            } else { pendingBrace=1 }
            next
        }
        if (pendingBrace==1 && line ~ /\{/) {
            print line
            printSwitchCases()
            pendingBrace=0; doneSwitch=1; inSwitch=0
            next
        }

        print line
    }
    function printSwitchCases() {
        print "        case '\''SplimdSpeedAlert'\'':"
        print "            this._splimdAlertClick();"
        print "            break;"
        # Secondary source: xoay HKT <-> Waze (mac dinh HKT); Secondary source enabled: checkbox (fallback=0|1).
        print "        case '\''SplimdSource'\'':"
        print "        case '\''SplimdFallback'\'':"
        print "        case '\''SplimdAutoStreet'\'':"
        print "            this._splimdCycle(appData);"
        print "            break;"
    }
    function printHelpers() {
        print "//splimd-v22-onoff (v22): XHR toi usercfg 127.0.0.1:47650; ghi (PUT) gui bang GET ?set=1&... (khong preflight CORS); chi xoay row khi da dong bo that + retry sync."
        print "vehsettingsApp.prototype._splimdReq = function(m, p, b, done)"
        print "{"
        print "    var t = this;"
        print "    try {"
        print "        var x = new XMLHttpRequest();"
        print "        var wr = (m === '\''PUT'\'' && b !== null && b !== undefined);"
        print "        var u = '\''http://127.0.0.1:" port "/'\'' + p + '\''?'\'' + (wr ? '\''set=1&'\'' + b + '\''&'\'' : '\'''\'') + '\''t='\'' + (new Date()).getTime();"
        print "        x.open('\''GET'\'', u, true);"
        print "        x.onreadystatechange = function() {"
        print "            if (x.readyState !== 4) return;"
        print "            var body = x.status === 200 ? x.responseText : '\'''\'';"
        print "            if (done) done(body);"
        print "            else if (body) t._splimdApply(body);"
        print "        };"
        print "        x.send(null);"
        print "    } catch(e){ if (done) done('\'''\''); }"
        print "};"
        print "vehsettingsApp.prototype._splimdSync = function()"
        print "{"
        print "    var t = this;"
        print "    t._splimdAlertRetried = false;"
        print "    t._splimdStatus(0, function() { t._splimdSpeedAlert(0); });"
        print "};"
        print "vehsettingsApp.prototype._splimdStatus = function(n, done)"
        print "{"
        print "    var t = this;"
        print "    try { if (t._splimdRetryTimer) { clearTimeout(t._splimdRetryTimer); t._splimdRetryTimer = null; } } catch(e){}"
        print "    t._splimdReq('\''GET'\'', '\''settings'\'', null, function(body) {"
        print "        var ok = t._splimdApply(body);"
        print "        if (ok) { if (done) done(true); return; }"
        print "        if (n < 30) {"
        print "            try { t._splimdRetryTimer = setTimeout(function() { t._splimdRetryTimer = null; t._splimdStatus(n + 1, done); }, 2000); } catch(e){}"
        print "        } else if (done) done(false);"
        print "    });"
        print "};"
        print "vehsettingsApp.prototype._splimdCycle = function(kind)"
        print "{"
        print "    var t = this;"
        print "    var go = function() {"
        print "        try {"
        print "            var q, txt;"
        print "            if (kind === '\''SplimdSource'\'') {"
        print "                t._splimdSrc = 1 - t._splimdSrc;"
        print "                q = '\''source='\'' + ['\''waze'\'','\''hkt'\''][t._splimdSrc];"
        print "                txt = ['\''Secondary source: Waze'\'','\''Secondary source: HKT'\''][t._splimdSrc];"
        print "            } else if (kind === '\''SplimdFallback'\'') {"
        print "                t._splimdReq('\''PUT'\'', '\''settings'\'', '\''fallback='\'' + (t._splimdFb ? 0 : 1), function(body) { if (!t._splimdApply(body)) t._splimdTick(null); });"
        print "                return;"
        print "            } else if (kind === '\''SplimdAutoStreet'\'') {"
        print "                t._splimdAuto = (t._splimdAuto + 1) % 3;"
        print "                q = '\''autostreet='\'' + t._splimdAuto;"
        print "                txt = ['\''Auto Street/Lane: Off'\'','\''Auto Street/Lane: Settings'\'','\''Auto Street/Lane: HUD direct'\''][t._splimdAuto];"
        print "            } else return;"
        print "            t._splimdReq('\''PUT'\'', '\''settings'\'', q);"
        print "            t._splimdSetText(kind, txt);"
        print "        } catch(e){}"
        print "    };"
        print "    if (t._splimdKnown) { go(); return; }"
        print "    t._splimdReq('\''GET'\'', '\''settings'\'', null, function(body) {"
        print "        if (t._splimdApply(body)) go();"
        print "        else if (kind === '\''SplimdFallback'\'') t._splimdTick(null);"
        print "        else t._splimdSetText(kind, ({SplimdSource: '\''Secondary source'\'', SplimdAutoStreet: '\''Auto Street/Lane'\''})[kind] + '\'': Unavailable'\'');"
        print "    });"
        print "};"
        print "vehsettingsApp.prototype._splimdSetText = function(kind, txt)"
        print "{"
        print "    try {"
        print "        var L = [this._HUDTabCtxtDataListBrightnessControlOn, this._HUDJ78TabCtxtDataListBrightnessControlOn, this._CHUDJ36CtxtDataListBrightnessControlOn];"
        print "        for (var q = 0; q < L.length; q++) { var it = L[q] && L[q].items; if (!it) continue; for (var k = 0; k < it.length; k++) { if (it[k].appData === kind) { it[k].text1 = txt; break; } } }"
        print "        var lc = this._currentContextTemplate && this._currentContextTemplate.list2Ctrl;"
        print "        if (lc && lc.dataList && lc.dataList.items) { var di = lc.dataList.items; for (var j = 0; j < di.length; j++) { if (di[j].appData === kind) { di[j].text1 = txt; lc.updateItems(j, j); break; } } }"
        print "    } catch(e){}"
        print "};"
        print "vehsettingsApp.prototype._splimdTick = function(v)"
        print "{"
        print "    try {"
        print "        var L = [this._HUDTabCtxtDataListBrightnessControlOn, this._HUDJ78TabCtxtDataListBrightnessControlOn, this._CHUDJ36CtxtDataListBrightnessControlOn];"
        print "        var lc = this._currentContextTemplate && this._currentContextTemplate.list2Ctrl;"
        print "        if (lc && lc.dataList) L.push(lc.dataList);"
        print "        for (var q = 0; q < L.length; q++) {"
        print "            var it = L[q] && L[q].items; if (!it) continue;"
        print "            for (var k = 0; k < it.length; k++) {"
        print "                if (it[k].appData !== '\''SplimdFallback'\'') continue;"
        print "                it[k].value = (v === 1) ? 1 : 2;"
        print "                it[k].text1 = (v === null) ? '\''Secondary source enabled: Unavailable'\'' : '\''Secondary source enabled'\'';"
        print "                if (lc && L[q] === lc.dataList) lc.updateItems(k, k);"
        print "                break;"
        print "            }"
        print "        }"
        print "    } catch(e){}"
        print "};"
        print "vehsettingsApp.prototype._splimdSpeedAlert = function(next)"
        print "{"
        print "    if (this._splimdAlertBusy) return;"
        print "    this._splimdAlertBusy = true;"
        print "    this._splimdAlertLabel(next ? '\''Applying...'\'' : '\''Checking...'\'');"
        print "    var t = this;"
        print "    this._splimdReq(next ? '\''PUT'\'' : '\''GET'\'', '\''speedalert'\'', next ? '\''alert='\'' + next : null, function(body) {"
        print "        t._splimdAlertBusy = false;"
        print "        var m = {}, p = String(body).split('\'';'\'');"
        print "        for (var i = 0; i < p.length; i++) { var kv = p[i].split('\''='\''); if (kv.length === 2) m[kv[0]] = kv[1]; }"
        print "        var modes = {1: '\''Off'\'', 2: '\''Visual'\'', 3: '\''Audio & Visual'\''};"
        print "        var mode = modes[m.alert];"
        print "        t._splimdAlertCur = mode ? parseInt(m.alert, 10) : 0;"
        print "        if (!mode && !next && !t._splimdAlertRetried) {"
        print "            t._splimdAlertRetried = true;"
        print "            try { setTimeout(function() { t._splimdSpeedAlert(0); }, 2500); } catch(e){}"
        print "            return;"
        print "        }"
        print "        t._splimdAlertLabel(mode ? mode + (m.alertfailed === '\''1'\'' ? '\'' (unchanged)'\'' : '\'''\'') : '\''Unavailable'\'');"
        print "    });"
        print "};"
        print "vehsettingsApp.prototype._splimdAlertClick = function()"
        print "{"
        print "    var c = this._splimdAlertCur;"
        print "    this._splimdSpeedAlert((c >= 1 && c <= 3) ? (c === 3 ? 1 : c + 1) : 0);"
        print "};"
        print "vehsettingsApp.prototype._splimdAlertLabel = function(label)"
        print "{"
        print "    var lists = [this._HUDTabCtxtDataListBrightnessControlOn, this._HUDJ78TabCtxtDataListBrightnessControlOn, this._CHUDJ36CtxtDataListBrightnessControlOn];"
        print "    var ctrl = this._currentContextTemplate && this._currentContextTemplate.list2Ctrl;"
        print "    if (ctrl) lists.push(ctrl.dataList);"
        print "    for (var i = 0; i < lists.length; i++) {"
        print "        var items = lists[i] && lists[i].items;"
        print "        if (!items) continue;"
        print "        for (var j = 0; j < items.length; j++) {"
        print "            if (items[j].appData !== '\''SplimdSpeedAlert'\'') continue;"
        print "            items[j].label1 = label;"
        print "            if (ctrl && lists[i] === ctrl.dataList && i === lists.length - 1) ctrl.updateItems(j, j);"
        print "            break;"
        print "        }"
        print "    }"
        print "};"
        print "vehsettingsApp.prototype._splimdApply = function(body)"
        print "{"
        print "    try {"
        print "        var m = {}, p = String(body).split('\'';'\'');"
        print "        for (var i = 0; i < p.length; i++) { var kv = p[i].split('\''='\''); if (kv.length === 2) m[kv[0]] = kv[1]; }"
        print "        if (m.source === undefined || m.fallback === undefined || m.autostreet === undefined) return false;"
        print "        this._splimdSrc = (m.source === '\''waze'\'') ? 0 : 1;"
        print "        this._splimdFb = (parseInt(m.fallback, 10) === 0) ? 0 : 1;"
        print "        var au = parseInt(m.autostreet, 10); this._splimdAuto = (au === 2) ? 2 : (au ? 1 : 0);"
        print "        var lab = {};"
        print "        lab.SplimdSource = ['\''Secondary source: Waze'\'','\''Secondary source: HKT'\''][this._splimdSrc];"
        print "        lab.SplimdFallback = '\''Secondary source enabled'\'';"
        print "        lab.SplimdAutoStreet = ['\''Auto Street/Lane: Off'\'','\''Auto Street/Lane: Settings'\'','\''Auto Street/Lane: HUD direct'\''][this._splimdAuto];"
        print "        var L = [this._HUDTabCtxtDataListBrightnessControlOn, this._HUDJ78TabCtxtDataListBrightnessControlOn, this._CHUDJ36CtxtDataListBrightnessControlOn];"
        print "        for (var q = 0; q < L.length; q++) { var it = L[q] && L[q].items; if (!it) continue; for (var k = 0; k < it.length; k++) { if (lab[it[k].appData] !== undefined) { it[k].text1 = lab[it[k].appData]; if (it[k].appData === '\''SplimdFallback'\'') it[k].value = (this._splimdFb === 1) ? 1 : 2; } } }"
        print "        var lc = this._currentContextTemplate && this._currentContextTemplate.list2Ctrl;"
        print "        if (lc && lc.dataList && lc.dataList.items) { var di = lc.dataList.items; for (var j = 0; j < di.length; j++) { if (lab[di[j].appData] !== undefined) { di[j].text1 = lab[di[j].appData]; if (di[j].appData === '\''SplimdFallback'\'') di[j].value = (this._splimdFb === 1) ? 1 : 2; lc.updateItems(j, j); } } }"
        print "        this._splimdKnown = true;"
        print "        return true;"
        print "    } catch(e){ return false; }"
        print "};"
    }
    END {
        if (nrows != 3) { print "ERR_NO_ROWS " nrows > "/dev/stderr" }
        # Moi row chen phai di kem 1 lan tang itemCount -> fail-closed neu lech.
        if (nbump != 3) { print "ERR_NO_BUMP " nbump > "/dev/stderr" }
        if (doneSwitch==0) { print "ERR_NO_SWITCH" > "/dev/stderr" }
        if (nSync != 3 || doneHelpers != 1) { print "ERR_NO_SYNC " nSync doneHelpers > "/dev/stderr" }
        if (nDis!=1 || nCar!=1) { print "ERR_NO_NAVUNLOCK " nDis nCar > "/dev/stderr" }
    }
    ' "$F" > "$TMP" 2> "$TMP.err"

    if grep -q ERR_NO_ROWS "$TMP.err" || grep -q ERR_NO_BUMP "$TMP.err" || grep -q ERR_NO_SWITCH "$TMP.err" || grep -q ERR_NO_SYNC "$TMP.err" || grep -q ERR_NO_NAVUNLOCK "$TMP.err"; then
        echo "LOI: khong tim du diem chen:"; cat "$TMP.err"
        rm -f "$TMP" "$TMP.err"
        echo "  => KHONG sua gi (file giu nguyen)."
        return 1
    fi

    # Kiem: dung 3 row (1 moi list HUD), 1 case, 1 URL (trong helper _splimdReq), 3 hook sync
    nrow=$(grep -c "SplimdSource', text1" "$TMP")
    nrowl=$(grep -c "SplimdLanes" "$TMP")
    nfrow=$(grep -c "SplimdFallback', text1" "$TMP")
    nfcase=$(grep -c "case 'SplimdFallback'" "$TMP")
    ncase=$(grep -c "case 'SplimdSource'" "$TMP")
    ncheckbox=$(grep -c "SplimdFallback', text1 : 'Secondary source enabled', hasCaret : false, itemStyle : 'styleOnOff', value : 1" "$TMP")
    narow=$(grep -c "SplimdAutoStreet', text1" "$TMP")
    nacase=$(grep -c "case 'SplimdAutoStreet'" "$TMP")
    nsarow=$(grep -c "SplimdSpeedAlert', text1" "$TMP")
    nsacase=$(grep -c "case 'SplimdSpeedAlert'" "$TMP")
    nurl=$(grep -c "127.0.0.1:$PORT/" "$TMP")
    nnav=$(grep -c "splimd-navunlock" "$TMP")
    nsync=$(grep -c "this._splimdSync(); /\*splimd-sync\*/" "$TMP")
    napply=$(grep -c "_splimdApply = function" "$TMP")
    nsig=$(grep -cF "$CUR_SIG" "$TMP")
    nreq=$(grep -c "this._splimdReq(" "$TMP")
    if [ "$nrow" -ne 3 ] || [ "$nrowl" -ne 0 ] || [ "$nfrow" -ne 3 ] || [ "$ncheckbox" -ne 3 ] || [ "$nfcase" -ne 1 ] || [ "$ncase" -ne 1 ] || [ "$narow" -ne 3 ] || [ "$nacase" -ne 1 ] || [ "$nurl" -ne 1 ] || [ "$nnav" -ne 2 ] || [ "$nsync" -ne 3 ] || [ "$napply" -ne 1 ] || [ "$nsarow" -ne 3 ] || [ "$nsacase" -ne 1 ] || [ "$nreq" -ne 1 ] || [ "$nsig" -ne 1 ]; then
        echo "LOI: so lan chen bat thuong (row=$nrow lrow=$nrowl frow=$nfrow fcase=$nfcase case=$ncase lanes=$nrowl checkbox=$ncheckbox arow=$narow acase=$nacase sarow=$nsarow sacase=$nsacase url=$nurl nav=$nnav sync=$nsync apply=$napply req=$nreq sig=$nsig), huy."
        rm -f "$TMP" "$TMP.err"; return 1
    fi

    # Sanity can ngoac { } : delta phai = 0 so voi ban goc (ta chen can doi)
    ob=$(tr -cd '{' < "$F" | wc -c); cb=$(tr -cd '}' < "$F" | wc -c)
    ob2=$(tr -cd '{' < "$TMP" | wc -c); cb2=$(tr -cd '}' < "$TMP" | wc -c)
    d1=$((ob-cb)); d2=$((ob2-cb2))
    if [ "$d1" -ne "$d2" ]; then
        echo "LOI: can bang ngoac thay doi ($d1 -> $d2), huy."
        rm -f "$TMP" "$TMP.err"; return 1
    fi

    cat "$TMP" > "$F"
    rm -f "$TMP" "$TMP.err"
    echo "OK: da chen row Secondary source (HKT/Waze) + row Secondary source enabled (checkbox) + row Auto Street/Lane (Off/Settings/HUD direct) + row Speed Limit Alert + mo khoa AD-Disp > Display Information > Navigation (backup: $BAK)."
    return 0
}

do_uninstall() {
    if [ -f "$BAK" ]; then
        cat "$BAK" > "$F" && rm -f "$BAK"
        echo "OK: da khoi phuc $F tu .org (go sach row splimd)."
        return 0
    fi
    if ! grep -q "$MARKER" "$F"; then echo "Khong co row splimd, bo qua."; return 0; fi
    echo "CANH BAO: khong co backup .org. Khong tu go bang text de tranh rui ro."
    echo "  => Hay copy lai vehsettingsApp.js goc len xe de khoi phuc."
    return 1
}

case "$ACTION" in
    install)   do_install ;;
    uninstall) do_uninstall ;;
    check)     do_check ;;
    current)   is_current ;;
    *) echo "action khong hop le: $ACTION"; exit 2 ;;
esac
