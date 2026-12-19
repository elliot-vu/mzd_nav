# Apps menu: "System Health" entry

## 1. How mzd-v74-tweaks adds menu items (reference, read-only research)

Two generations exist for firmware 74.00.324A:

- **1.0.1** ships a whole replacement `systemApp.js` (stock copy kept as `jci-org/systemApp.js.org`) and overwrites
  `/jci/gui/apps/system/js/systemApp.js`. Whole-file replacement, so any other patch to that file is lost.
- **2.0.0** does not edit `systemApp.js`. It uses the GUI "developer mode" hook: `developer_mode_GuiConfig.js`
  (a copy of `lib/gui-runtime/boot.js`) under `/tmp/mnt/data/integration/` (served to the GUI as `/data/integration/...`).
  `boot.js` loads `mzd-gui-registry.js` (generated from `mzd-gui-modules/<id>/manifest.conf` by `gui-registry.awk`),
  then `mzd-gui-runtime/{residents,settings-host,services,i18n,runtime}.js`. `runtime.js` wraps at runtime
  `systemApp.prototype._initApplicationsDataList`, `_updateApplicationStructure` and `framework.sendEventToMmui`,
  appends rows (`text1Id:null, text1:<label>`) to `_masterApplicationDataList` and the `Applications` name list, intercepts the
  row's `mmuiEvent` (prefix based) and opens its own view; keys come from capture-phase `keydown/keyup` listeners
  (37-40 arrows, 13 select, 77/78 knob rotate right/left, 27 and 8 back; Back acts on keyup).
- Files it touches: `/tmp/mnt/data/integration/*` (data partition, no `/jci` write), provider
  `/tmp/mnt/data_persist/mzd-tweaks/gui-provider`. Its `developer_mode_GuiConfig.js` is a single hook file: whoever writes it last wins.

## 2. Our mechanism

We do NOT use or write mzd-tweaks files, and we reuse none of its code (no NOTICE entry needed).
`scripts/apps-menu.sh` inserts ONE marked ES5 block into `/jci/gui/apps/system/js/systemApp.js`, immediately before
`framework.registerAppLoaded("system", null, true);`:

```
/*syshealth-begin v2*/ ... /*syshealth-end*/
```

The block wraps `_initApplicationsDataList`, `_updateApplicationStructure` (adds the `syshealth` row, `text1:'System Health'`, and
its name in `_applicationsCtxtWiseAppNames.Applications`) and `_menuItemSelectCallback` (our row opens the GUI, everything else
is passed through). The GUI (`/jci/gui/apps/syshealth/syshealth.{js,css,html}`, ES5) is lazy-loaded on the first tap via a `<script>` tag
and talks to `health_svc` (`http://127.0.0.1:47670`, CORS `*`). Every wrapper is in try/catch; any exception leaves the stock menu untouched.

The Favorite shortcut uses a preload in `jciMMUI` on the matching 74.00.324A binaries. Its key handler calls Mazda's original handler and publishes a short-lived signal only for a short Favorite press. The GUI consumes that signal through `POST /favorite` once a native Favorites template is displayed. Mazda's native flow controls the screen handoff from CarPlay. See [the firmware research](favorite-syshealth-research.md).

Anchors (each must appear exactly once): the `registerAppLoaded` line, `_initApplicationsDataList = function`,
`_updateApplicationStructure = function`, `_menuItemSelectCallback = function`.

## 3. Safety rules

- **Version lock:** `/jci/version.ini` must be `74.00.324A` AND the md5 of `systemApp.js` (before our block) must be in a known list:
  stock `383d7e688256e09b825ced9e3eb69ee9`; stock + mzd-tweaks 2.0.0 tweak **remove-safety-warnings** (`change.patch`, only the "Disclaimer"
  context) `f683cb5aceac11b9318c6ed17967e2ec`; mzd-tweaks 1.0.1 `no-more-disclaimer` file `79f011431b0fdfd746c9fa214be45671`.
  All three keep each anchor exactly once. Anything else (unknown mod) = fail-closed: nothing is changed, the installer logs it and the rest of the mod still installs.
- **Coexistence with MZD Tweaks 2.0.0 (audit):** the only 2.0.0 tweak that writes `systemApp.js` is `remove-safety-warnings` (lock_group `systemApp`,
  requires the stock md5). Everything else (`lib/gui-runtime/*`, residents, other tweaks) only wraps prototypes at runtime. We write none of its files
  (`/tmp/mnt/data/integration/*`, `/data_persist/mzd-tweaks`) and never `developer_mode_GuiConfig.js`. Install order: ours then theirs ->
  their remove-safety-warnings refuses (its md5 lock sees our block; nothing changed on their side; uninstall ours first); theirs then ours -> we
  install on the patched md5 and uninstall back to exactly that md5. If their uninstall restores stock after ours, our block disappears:
  Install/Update re-adds it.
- **Runtime:** our block wraps `_initApplicationsDataList`/`_updateApplicationStructure`/`_menuItemSelectCallback`; theirs wraps the same two plus
  `framework.sendEventToMmui`; each calls the previous one, rows are added by exact name once, so load order does not matter. Keys: our overlay registers
  capture `keydown/keyup` on `window` only while open, consumes mapped keys (and Back on keyup) with `preventDefault` + `stopImmediatePropagation`,
  and removes them on close; their handlers act only while their own view is active. `make apps_test` runs `tests/apps_coexist_test.js`
  (node vm sandbox: their runtime.js loaded as data, fake DOM/timers/XHR, real stock `systemApp.js` when present, both orders).
- **Backup once:** `systemApp.js.syshealth.org` (own name, never the generic `.org`).
- **Idempotent:** an existing v2 block is kept. The patcher upgrades a v1 block after verifying the underlying stock file or supported variant.
- **Exact uninstall:** the block is removed by markers and the result must have a known md5 (the file as it was before the block); if not, the file is restored from the backup
  (only if the backup has a known md5); otherwise nothing is changed and an error is returned. The installer removes `/jci/gui/apps/syshealth`.
- Test: `make apps_test` (`tests/test_apps_menu.sh`, runs on the stock file when `SYSAPP_ORG` or the mzd-tweaks 1.0.1 copy is present).

## 4. Risks that need a real car

- The `src/apps/syshealth/syshealth.js` relative URL (same convention as the stock `src/apps/<app>/js` files), XHR from the GUI page to loopback,
  and whether a `position:fixed` overlay is above the native layer.
- Knob/key codes (taken from mzd-tweaks) and the Back key behaviour while the overlay is open; touch must work via click.
- The Applications list may be rebuilt after `StatusMenu` messages; the wrapper re-adds the row, but behaviour is only verified by reading the code.
