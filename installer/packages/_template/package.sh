#!/bin/sh
# Template package code. Sourced ONLY when the package is opened (PKG_ID / PKG_DIR are set first); define functions only.
# Functions per declared action: pkg_<id>_install, pkg_<id>_uninstall, pkg_<id>_logs; optional pkg_<id>_preflight
# (runs before install/uninstall). The installer "SDK" is available: log, progress, ui_stage/ui_add, fail, message,
# install_file, sums_verify, svc_* ... A package must verify its own payload (the home scan hashes only conf + this file).
# NOTE: rename `_template` to your id in the function names below (the folder name and `id=` must match).
pkg__template_install() { log "example install"; progress 100 "Done"; }
pkg__template_uninstall() { log "example uninstall"; progress 100 "Done"; }
pkg__template_logs() { log "example logs"; progress 100 "Done"; }
