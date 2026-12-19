#!/bin/sh
# LAYER_FILES: layer.sh optimizer.sh recipe smedit.awk
# Layer entry point of the Service Optimizer (protocol: installer/lib/smconf.sh). Sourced by the framework with
# LAYER_DIR = the verified directory it lives in (on the car: /data_persist/installer-layers/optimizer).
. "$LAYER_DIR/optimizer.sh"
layer_optimizer_state() { opt_state; }
layer_optimizer_suspend() { opt_suspend; }
layer_optimizer_resume() { opt_resume; }
layer_optimizer_undo() { opt_undo; }
layer_optimizer_reconcile() { opt_reconcile "$@"; }
