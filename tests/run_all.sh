#!/bin/sh
# Chay toan bo test. Exit != 0 neu co test nao fail.
HERE=$(cd "$(dirname "$0")" && pwd)
RC=0
echo "== build_index =="; python3 -I "$HERE/test_build_index.py" || RC=1
echo "== settings_row =="; sh "$HERE/test_settings_row.sh" || RC=1
echo "== installer ==";    sh "$HERE/test_installer.sh" || RC=1
echo "== apps_menu ==";   sh "$HERE/test_apps_menu.sh" || RC=1
exit $RC
