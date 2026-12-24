#!/usr/bin/env bash
# Runs the tests with ThreadSanitizer and with a Qt that is built with it, see docs/development/building.rst.
#
# Without such a Qt the reports are useless: ThreadSanitizer doesn't know the locks and the events of Qt then, and
# reports everything that is sent from one thread to another.
#
# Usage: scripts/thread_check.sh <build folder> <folder of that Qt> [<regular expression for the tests>]
# It needs xvfb. JOBS sets how many tests run at once, 2 by default. All tests need about 30 minutes with 3 cores.
set -euo pipefail

if [[ $# -lt 2 || ! -d $1 || ! -d $2/lib ]]; then
    echo "Usage: $0 <build folder> <folder of Qt with ThreadSanitizer> [<regular expression for the tests>]" >&2
    exit 2
fi
build=$1
qt=$2
log=$build/thread_check.log
suppressions=$(cd "$(dirname "$0")/../tests" && pwd)/tsan.supp

if ! nm -D "$qt/lib/libQt6Core.so.6" | grep __tsan_ > /dev/null; then
    echo "[ERROR] The Qt in $qt is not built with ThreadSanitizer" >&2
    exit 2
fi

# The plugins and QML modules that aren't built with it are the ones of the system. qtpaths6 has to be asked before the
# library path is set, with the other Qt it would answer with the folders of that one
system_plugins=$(qtpaths6 --query QT_INSTALL_PLUGINS)
system_qml=$(qtpaths6 --query QT_INSTALL_QML)
export LD_LIBRARY_PATH=$qt/lib
export QT_PLUGIN_PATH=$qt/plugins:$system_plugins
export QML_IMPORT_PATH=$qt/qml:$system_qml
# Qt Test ends a function after 5 minutes, that is not enough on a busy computer
export QTEST_FUNCTION_TIMEOUT=1800000
export TSAN_OPTIONS="ignore_noninstrumented_modules=1:history_size=4:exitcode=66:suppressions=$suppressions"

result=0
xvfb-run -a -s "-screen 0 1920x1200x24" ctest --test-dir "$build" -j "${JOBS:-2}" --timeout 1800 --output-on-failure \
    --no-tests=error ${3:+-R "$3"} > "$log" 2>&1 || result=$?

grep -E '\*\*\*|tests passed|^FAIL!|^No tests were found' "$log" || true
echo "What was reported, and how often:"
grep '^SUMMARY: ThreadSanitizer' "$log" | sed 's/^SUMMARY: ThreadSanitizer: //; s/ (BuildId.*//' | sort | uniq -c | sort -rn || true
echo "Everything is in $log"
exit "$result"
