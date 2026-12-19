#!/bin/sh
# Chay toan bo test. Exit != 0 neu co test nao fail.
HERE=$(cd "$(dirname "$0")" && pwd)
RC=0
echo "== build_index =="; python3 -I "$HERE/test_build_index.py" || RC=1
echo "== settings_row =="; sh "$HERE/test_settings_row.sh" || RC=1
echo "== installer syntax (run.sh + lib/*.sh + packages/nav/{lib/*.sh,optimizer/optimizer.sh}) =="
for f in "$HERE/../installer/run.sh" "$HERE"/../installer/lib/*.sh "$HERE"/../installer/packages/*/lib/*.sh "$HERE/../installer/packages/nav/optimizer/optimizer.sh"; do
    sh -n "$f" || RC=1
    ! command -v dash >/dev/null 2>&1 || dash -n "$f" || RC=1
done
[ -s "$HERE/../installer/lib/checksums.txt" ] || { echo "installer/lib/checksums.txt missing (make checksums)"; RC=1; }
echo "== installer ==";    sh "$HERE/test_installer.sh" || RC=1
echo "== apps_menu ==";   sh "$HERE/test_apps_menu.sh" || RC=1
exit $RC
