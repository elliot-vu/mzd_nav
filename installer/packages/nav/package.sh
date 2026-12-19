#!/bin/sh
# Package "nav": Mazda HUD (CarPlay HUD + speed limit + lane guide). Sourced only when the package is opened;
# defines functions only. Its own code lives in lib/ (modules) and optimizer/ (CMU Service Optimizer) next to this
# file; payload in app/. pkg_nav_load runs BEFORE any of it is sourced: every module must match its checksums.txt
# (missing/mismatch -> the package is refused with a reason and NOTHING is changed).
NAV_MODULES="paths preflight cphud btle_shim services legacy gui data install uninstall savelogs"
NAV_OPT_PARTS="recipe smedit.awk optimizer.sh"
pkg_nav_load() {
    _nl=""; for _nm in $NAV_MODULES; do _nl="$_nl $_nm.sh"; done
    # shellcheck disable=SC2086
    pkg_check_dir "$PKG_DIR/lib" $_nl || return 1
    # shellcheck disable=SC2086
    pkg_check_dir "$PKG_DIR/optimizer" $NAV_OPT_PARTS || return 1
    OPTDIR="$PKG_DIR/optimizer"
    for _nm in $NAV_MODULES; do . "$PKG_DIR/lib/$_nm.sh"; done
    . "$PKG_DIR/optimizer/optimizer.sh"
    return 0
}
pkg_nav_preflight() { preflight_common; }
pkg_nav_install() { run_install; }
pkg_nav_uninstall() { run_uninstall; }
pkg_nav_logs() { run_logs; }
