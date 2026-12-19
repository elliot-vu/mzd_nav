#!/bin/sh
# Template package code. Sourced ONLY when the package is opened (PKG_ID / PKG_DIR are set first); define functions only.
# Functions per declared action: pkg_<id>_install, pkg_<id>_uninstall, pkg_<id>_logs; optional pkg_<id>_preflight
# (runs before install/uninstall). The installer "SDK" is available: log, progress, ui_stage/ui_add, fail, message,
# install_file, sums_verify, svc_* ... A package must verify its own payload (the home scan hashes only conf + this file).
# Optional own code: put modules in <package>/lib/*.sh (+ lib/checksums.txt) and define pkg_<id>_load, which calls
# pkg_check_dir "$PKG_DIR/lib" <files...> || return 1 and then sources them (see packages/nav/package.sh). The payload
# dir is $APP = $PKG_DIR/app (set before pkg_<id>_load; install_file/sums_verify read it with $APP/checksums.txt).
# NOTE: any package that edits /jci/sm/sm.conf or sm_WCP.conf MUST wrap ALL its edits in smconf_preflight (before any
# change) / smconf_begin (before the first edit) / smconf_commit (after the last edit) from lib/smconf.sh, so the optional
# Service Optimizer layer is lifted and rebuilt around them (commit is a no-op when the optimizer is off).
# NOTE: rename `_template` to your id in the function names below (the folder name and `id=` must match).
pkg__template_install() { log "example install"; progress 100 "Done"; }
pkg__template_uninstall() { log "example uninstall"; progress 100 "Done"; }
pkg__template_logs() { log "example logs"; progress 100 "Done"; }
