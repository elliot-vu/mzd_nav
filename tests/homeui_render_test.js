// Render + behaviour check of the patched MainMenu control in headless Chrome (Chrome is not the car's Opera: -o- transitions never run
// here, which exercises the select-callback safety timer). Stock files come from HOMEUI_STOCK_ROOT (default: extracted rootfs); the
// patched copies are produced by installer/packages/homeui/homeui.sh in a temp sandbox. Usage: node tests/homeui_render_test.js [out.png]
var fs = require("fs"), os = require("os"), path = require("path"), cp = require("child_process");
var ROOT = path.join(__dirname, "..");
var STOCK = process.env.HOMEUI_STOCK_ROOT || path.join(os.homedir(), "workspace/retrofit/extracted/rootfs1upd/rootfs");
var MM = "jci/gui/apps/system/controls/MainMenu";
var CHROMES = ["/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/Applications/Chromium.app/Contents/MacOS/Chromium", "/usr/bin/google-chrome", "/usr/bin/chromium"];
var out = process.argv[2] || path.join(os.tmpdir(), "homeui.png");
if (!fs.existsSync(path.join(STOCK, MM, "js/MainMenuCtrl.js"))) { console.log("SKIP homeui_render: stock rootfs not found"); process.exit(0); }
var chrome = CHROMES.filter(function (p) { return fs.existsSync(p); })[0];
if (!chrome) { console.log("SKIP homeui_render: no Chrome"); process.exit(0); }

var T = fs.mkdtempSync(path.join(os.tmpdir(), "homeui-r-"));
var R = path.join(T, "root");
["js", "css", "images"].forEach(function (d) { fs.mkdirSync(path.join(R, MM, d), { recursive: true }); });
fs.mkdirSync(path.join(R, "jci"), { recursive: true });
["js/MainMenuCtrl.js", "css/MainMenuCtrl.css"].forEach(function (f) { fs.copyFileSync(path.join(STOCK, MM, f), path.join(R, MM, f)); });
fs.copyFileSync(path.join(STOCK, "jci/version.ini"), path.join(R, "jci/version.ini"));
var env = Object.assign({}, process.env, { HOMEUI_ROOT: R, HOMEUI_STATE: path.join(T, "state") });
cp.execFileSync("sh", [path.join(ROOT, "installer/packages/homeui/homeui.sh"), "install"], { env: env, stdio: "pipe" });

var html = '<!DOCTYPE html><html><head><meta charset="utf-8"><link rel="stylesheet" href="root/' + MM + '/css/MainMenuCtrl.css">' +
 '<style>@font-face{font-family:Tipperary;src:url("file://' + path.join(STOCK, 'jci/fonts/Tipperary.ttf') + '")}body{margin:0;width:800px;height:484px;background:#444;overflow:hidden}#sb{position:absolute;left:0;top:0;width:800px;height:64px;background:#0a0b0d}#par{position:absolute;left:0;top:64px;width:800px;height:420px}</style></head><body>' +
 '<div id="sb"></div><div id="par"></div><pre id="res" style="display:none"></pre><script>' +
 'var NAMES={Applications:"Applications",Entertainment:"Entertainment",Communication:"Phone",NavigationTitle:"Navigation",Settings:"Settings",AppleCarPlay:"Apple CarPlay",FmRadio:"FM"};' +
 'var sent=[],items=[{text1Id:"FmRadio",image1:"common/images/icons/IcnListEntNowPlaying_En.png"}];' +
 'var framework={localize:{getLocStr:function(u,k){return NAMES[k]||k;},getTimeFormat:function(){return "24hrs";}},common:{beep:function(){},stealFocus:function(){},_remoteUiBtns:{},statusBar:{clock:{textContent:"9:41"}}},' +
 ' getAppInstance:function(){return {_masterEntertainmentDataList:{items:items}};},sendEventToMmui:function(u,e){sent.push(e);},registerCtrlLoaded:function(){}};' +
 'var log={addSrcFile:function(){},debug:function(){},info:function(){}};</script>' +
 '<script src="root/' + MM + '/js/MainMenuCtrl.js"></script><script>' +
 'var res={sel:[],hit:[],errors:[]},H=location.hash;window.onerror=function(m){res.errors.push(String(m));document.getElementById("res").textContent=JSON.stringify(res);};' +
 'var c=new MainMenuCtrl("system",document.getElementById("par"),"mm",{selectCallback:function(ctrl,d,o){res.sel.push(o.icon);}});' +
 'function T(s){return document.querySelector(s).textContent;}function D(s){return getComputedStyle(document.querySelector(s)).display;}' +
 'res.hmui=c._hmui===true; res.cls=c.divElt.className;' +
 'c.handleControllerEvent("acceptFocusInit");c.handleControllerEvent("ccw");res.f0=c._getFocus();res.title=T(".HmuiTitle");' +
 'for(var i=0;i<5;i++){var h=c._coins[i].currentHitArea;res.hit.push([c._hitTestEvent({pageX:h.x+10,pageY:h.y+10}),c._hitTestEvent({pageX:h.x+h.w-10,pageY:h.y+h.h-10}),c._hitTestEvent({pageX:10,pageY:h.y+10})]);}' +
 'res.rows=[0,1,2,3,4].map(function(i){var d=c._coins[i].div;return [d.offsetLeft,d.offsetTop,d.offsetWidth,d.offsetHeight];});' +
 'res.txt=[T(".HmuiTime"),T(".HmuiHint"),T(".HmuiSub"),D(".HmuiPill"),D(".MainMenuCtrlIconName"),T(".MainMenuCtrlEntDiv .HmuiLabel"),T(".MainMenuCtrlComDiv .HmuiLabel")];' +
 'items[0].image1="";c._hmuiRefresh();res.idle=T(".HmuiHint");items[0].image1="x";c._hmuiRefresh();' +
 'res.upNo=c.handleControllerEvent("upStart");res.timers=!!c._hmuiClockId;' +
 'framework.common._remoteUiBtns.system={appName:"carplay",appData:"SelectCarPlay"};c.getRemoteUiButtonStatus(true);' +
 'res.cp=[D(".HmuiPill"),T(".HmuiPillTxt"),/HmuiCP/.test(c.divElt.className)];' +
 'res.up=c.handleControllerEvent("upStart");res.card=/HmuiCardOn/.test(c.divElt.className);res.cardTitle=T(".HmuiTitle")+"|"+T(".HmuiSub");res.noHL=!document.querySelector(".MainMenuCtrlCoinFocus");' +
 'c.handleControllerEvent("select");c.handleControllerEvent("selectStart");c.handleControllerEvent("select");res.sent=sent.slice();' +
 'res.down=c.handleControllerEvent("downStart");res.back=!/HmuiCardOn/.test(c.divElt.className);res.f=c._getFocus();' +
 'c.handleControllerEvent("upStart");' +
 'if(H!=="#shotcp"){c.handleControllerEvent("downStart");framework.common._remoteUiBtns.system=null;c.getRemoteUiButtonStatus(false);res.cpOff=D(".HmuiPill");}' +
 'if(H==="#shotcp"||H==="#shot4"||H==="#shot"){/* keep */}' +
 'setTimeout(function(){res.fully=c._fullyHighlightedIndex;' +
 ' if(H.indexOf("#shot")===0){var st=document.createElement("style");st.textContent="*{transition:none!important}";document.head.appendChild(st);} if(H==="#shot4"){for(var k=0;k<4;k++){c.handleControllerEvent("cw");}c.endTransitionTo();} else if(H==="#shot"){c.endTransitionTo();} else if(H==="#shotcp"){c.endTransitionTo();} else {c.handleControllerEvent("selectStart");c.handleControllerEvent("select");}' +
 ' setTimeout(function(){document.getElementById("res").textContent=JSON.stringify(res);document.body.setAttribute("data-done","1");},700);},600);' +
 '</script></body></html>';
var page = path.join(T, "page.html"); fs.writeFileSync(page, html);
function runChrome(args) {
  return cp.execFileSync(chrome, ["--headless=new", "--disable-gpu", "--no-sandbox", "--hide-scrollbars", "--allow-file-access-from-files", "--virtual-time-budget=4000", "--window-size=800,484"].concat(args), { stdio: ["ignore", "pipe", "ignore"], maxBuffer: 1 << 26, timeout: 30000 }).toString();
}
runChrome(["--screenshot=" + out, "file://" + page + "#shot"]);
runChrome(["--screenshot=" + out.replace(/\.png$/, "_f4.png"), "file://" + page + "#shot4"]);
runChrome(["--screenshot=" + out.replace(/\.png$/, "_cp.png"), "file://" + page + "#shotcp"]);
var dom = runChrome(["--dump-dom", "file://" + page + "#run"]);
var m = /<pre id="res"[^>]*>([^<]*)<\/pre>/.exec(dom);
var bad = 0; function ok(c, msg) { if (!c) { bad++; console.log("FAIL: " + msg); } }
ok(!!m, "result present");
if (m) {
  var r = JSON.parse(m[1].replace(/&quot;/g, '"').replace(/&amp;/g, "&"));
  ok(r.errors.length === 0, "no page errors: " + r.errors.join(";"));
  ok(r.hmui && /HmuiOn/.test(r.cls), "HmuiOn applied");
  r.hit.forEach(function (h, i) { ok(h[0] === i && h[1] === i && h[2] === -1, "row hit test " + i + " -> " + JSON.stringify(h)); });
  r.rows.forEach(function (w, i) { ok(w[0] === 48 + 146 * i && w[2] === 120 && w[3] === 87 && w[1] === 329, "row slot " + i + " " + JSON.stringify(w)); });
  ok(r.txt[0] === "9:41", "clock from status bar: " + r.txt[0]); ok(r.txt[1] === "Now playing \u00b7 FM" && r.txt[2] === "02 / 05" && r.title === "Entertainment", "title/hint from the focused item + real source: " + r.txt[1] + "/" + r.title);
  ok(r.idle === "Press to open", "no source -> generic hint"); ok(r.txt[3] === "none", "pill hidden without a phone"); ok(r.txt[4] === "none", "IconName hidden");
  ok(r.txt[5] === "Entertainment" && r.txt[6] === "Phone", "row labels localized"); ok(r.timers, "refresh interval running");
  ok(r.upNo === "giveFocusUp", "upStart without phone gives focus up");
  ok(r.cp[0] === "block" && r.cp[1] === "Apple CarPlay" && r.cp[2], "CarPlay pill appears: " + JSON.stringify(r.cp));
  ok(r.up === "consumed" && r.card && r.noHL && r.cardTitle === "Apple CarPlay|READY", "upStart focuses the CarPlay entry and clears the row focus: " + r.cardTitle);
  ok(r.sent.length === 1 && r.sent[0] === "SelectCarPlay", "select on card sends SelectCarPlay once: " + JSON.stringify(r.sent));
  ok(r.down === "consumed" && r.back && r.f === 1, "downStart returns to the row (Ent)");
  ok(r.cpOff === "none", "pill disappears when the phone goes away");
  ok(r.fully === 1, "safety timer completed the highlight without OTransitionEnd");
  ok(r.sel.length === 1 && r.sel[0] === "ent", "select callback fired once for ent: " + JSON.stringify(r.sel));
}
console.log(bad ? "homeui_render: FAILED" : "homeui_render: OK, screenshot " + out);
fs.rmSync(T, { recursive: true, force: true });
process.exit(bad ? 1 : 0);
