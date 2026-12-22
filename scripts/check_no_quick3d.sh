#!/usr/bin/env bash
# Fails if a build or a package would bring Qt Quick 3D or Qt Shader Tools with it.
#
# Releases are built with -DNAVIT_ENABLE_QUICK3D=OFF: both modules are offered under GPLv3 or a commercial licence,
# and Navit is GPLv2 only. This script checks the result, not the option:
#   - no file of either library is in the folder,
#   - no program or library in it needs one of them (objdump reads the NEEDED entries of ELF files and the DLL names
#     of PE files),
#   - no QML module in it depends on the QML module QtQuick3D.
#
# Usage: scripts/check_no_quick3d.sh <build or package folder>
set -euo pipefail

if [[ $# -ne 1 || ! -d $1 ]]; then
    echo "Usage: $0 <build or package folder>" >&2
    exit 2
fi
if ! command -v objdump > /dev/null; then
    echo "[ERROR] objdump is needed to read the libraries that the programs need" >&2
    exit 2
fi

folder=$1
# Qt6Quick3D.dll, libQt6Quick3DRuntimeRender.so.6, libQt6ShaderTools.so.6.9.1, the QML module qml/QtQuick3D, ...
pattern='Quick3D|ShaderTools'
found=0

# Files and folders of the libraries
while IFS= read -r -d '' path; do
    echo "[ERROR] $path is part of Qt Quick 3D or Qt Shader Tools"
    found=1
done < <(find "$folder" -regextype posix-extended -iregex ".*/[^/]*(${pattern})[^/]*" -not -path '*/CMakeFiles/*' -print0)

# Programs and libraries that need them
checked=0
while IFS= read -r -d '' file; do
    # Only ELF and PE files: objdump would also read object files and static libraries, which need nothing
    magic=$(head -c 4 "$file" | od -An -c | tr -d ' ')
    [[ $magic == '177ELF' || $magic == MZ* ]] || continue
    checked=$((checked + 1))
    needed=$(objdump -p "$file" 2> /dev/null | sed -nE 's/^[[:space:]]*(NEEDED|DLL Name:)[[:space:]]+//p' || true)
    while IFS= read -r library; do
        [[ -n $library ]] || continue
        echo "[ERROR] $file needs $library"
        found=1
    done < <(grep -E "$pattern" <<< "$needed" || true)
done < <(find "$folder" -type f \( -name '*.so' -o -name '*.so.*' -o -name '*.dll' -o -name '*.exe' -o -perm -u+x \) \
    -not -path '*/CMakeFiles/*' -print0)

# QML modules that import QtQuick3D
while IFS= read -r -d '' qmldir; do
    if grep -qE '^(depends|import)[[:space:]]+QtQuick3D' "$qmldir"; then
        echo "[ERROR] $qmldir depends on QtQuick3D"
        found=1
    fi
done < <(find "$folder" -type f -name qmldir -print0)

if [[ $checked -eq 0 ]]; then
    echo "[ERROR] No program or library was found in $folder" >&2
    exit 2
fi
if [[ $found -ne 0 ]]; then
    exit 1
fi
echo "No Qt Quick 3D or Qt Shader Tools in $folder ($checked programs and libraries checked)"
