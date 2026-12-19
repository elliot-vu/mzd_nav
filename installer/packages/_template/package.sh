#!/bin/sh
# Template package code. Sourced ONLY when the package is opened (PKG_ID / PKG_DIR are set first); define functions only.
# Functions per declared action: pkg_<id>_install, pkg_<id>_uninstall, pkg_<id>_logs; optional pkg_<id>_preflight
# (runs before install/uninstall). The installer "SDK" is available: log, progress, ui_stage/ui_add, fail, message,
# install_file, sums_verify, svc_* ... A package must verify its own payload (the home scan hashes only conf + this file).
# Optional own code: put modules in <package>/lib/*.sh (+ lib/checksums.txt) and define pkg_<id>_load, which calls
# pkg_check_dir "$PKG_DIR/lib" <files...> || return 1 and then sources them (see packages/nav/package.sh). The payload
# dir is $APP = $PKG_DIR/app (set before pkg_<id>_load; install_file/sums_verify read it with $APP/checksums.txt).
# NOTE (sm.conf): a package that edits /jci/sm/sm.conf or sm_WCP.conf by rewriting lines (marker lines/services) wraps ALL its
# edits in smconf_preflight (before any change) / smconf_begin (before the first edit) / smconf_commit (after the last edit)
# from lib/smconf.sh: any registered "layer" (a feature keeping a whole-file snapshot of the confs, e.g. the Service Optimizer)
# is suspended and resumed around them; with no layer registered these are no-ops. A package that keeps such a snapshot
# itself must register a layer instead: layer.sh (+ its files, "# LAYER_FILES: ..." on line 2) defining layer_<id>_state /
# _suspend / _resume / _undo, installed with smconf_register <id> "$PKG_DIR" (see lib/smconf.sh and packages/optimizer).
# NOTE: rename `_template` to your id in the function names below (the folder name and `id=` must match).
pkg__template_install() { log "example install"; progress 100 "Done"; }
pkg__template_uninstall() { log "example uninstall"; progress 100 "Done"; }
# Save Logs also runs from the home page's "Save Logs" (all packages): then LOGS_ALL=1 and the function runs in a SUBSHELL
# (fail = this package only fails). In that mode do NOT set UI_STATE=done, wait for Exit, call run_end or exit: just return;
# progress 0..100 is rescaled by the framework; an optional one-line note for the summary goes to "$LOGS_NOTE_FILE".
# Save into "$MYDIR/logs/<something>/", verify sizes, and never delete on-car logs without the user's confirmation (ask_yes_no).
pkg__template_logs() { log "example logs"; progress 100 "Done"; }
