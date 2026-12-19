#!/bin/sh
# Package "hud": thin wrappers over the existing install/uninstall/Save Logs flows (lib/install.sh, uninstall.sh,
# savelogs.sh). Sourced only when the package is opened; defines functions only.
pkg_hud_preflight() { preflight_common; }
pkg_hud_install() { run_install; }
pkg_hud_uninstall() { run_uninstall; }
pkg_hud_logs() { run_logs; }
