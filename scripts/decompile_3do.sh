#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
GHIDRA_SRC="${GHIDRA_HOME:-/mnt/guru/Modern/FEDA/.tooling/ghidra/ghidra_12.2_PUBLIC}"
export JAVA_HOME="${GHIDRA_JAVA_HOME:-/mnt/guru/Modern/FEDA/.tooling/jdk25/jdk-25.0.5.1+2}"
export PATH="$JAVA_HOME/bin:$PATH"
PY="$ROOT/.venv/bin/python"

if [[ ! -x "$GHIDRA_SRC/support/analyzeHeadless" ]]; then
    echo "Ghidra analyzeHeadless not found at $GHIDRA_SRC/support/analyzeHeadless" >&2
    exit 1
fi

# If the shared Ghidra tree lacks +x on its native decompiler binaries, build a tiny
# workspace-local hardlink overlay in build/ghidra/ (same filesystem, zero extra space)
# with executable copies of only the native binaries so Java resolves real paths inside build/ghidra.
GHIDRA_HOME="$GHIDRA_SRC"
if [[ ! -x "$GHIDRA_SRC/Ghidra/Features/Decompiler/os/linux_x86_64/decompile" ]]; then
    GHIDRA_HOME="$ROOT/build/ghidra"
    if [[ ! -x "$GHIDRA_HOME/Ghidra/Features/Decompiler/os/linux_x86_64/decompile" ]]; then
        rm -rf "$GHIDRA_HOME"
        cp -al "$GHIDRA_SRC" "$GHIDRA_HOME"
        rm -rf "$GHIDRA_HOME/Ghidra/Features/Decompiler/os/linux_x86_64" \
               "$GHIDRA_HOME/GPL/DemanglerGnu/os/linux_x86_64"
        mkdir -p "$GHIDRA_HOME/Ghidra/Features/Decompiler/os/linux_x86_64" \
                 "$GHIDRA_HOME/GPL/DemanglerGnu/os/linux_x86_64"
        cp "$GHIDRA_SRC/Ghidra/Features/Decompiler/os/linux_x86_64/"* \
           "$GHIDRA_HOME/Ghidra/Features/Decompiler/os/linux_x86_64/"
        chmod +x "$GHIDRA_HOME/Ghidra/Features/Decompiler/os/linux_x86_64/"*
        cp "$GHIDRA_SRC/GPL/DemanglerGnu/os/linux_x86_64/"* \
           "$GHIDRA_HOME/GPL/DemanglerGnu/os/linux_x86_64/"
        chmod +x "$GHIDRA_HOME/GPL/DemanglerGnu/os/linux_x86_64/"*
    fi
fi

# Generate fresh symbol tables for p and p1e first.
cd "$ROOT"
"$PY" tools/symbols.py extracted/p -o tools/p.sym
"$PY" tools/twin.py --sym tools/p1e.sym

decompile_one() {
    local name="$1"
    local bin="$2"
    local sym="${3:-}"
    local meta="$ROOT/build/decomp-c/$name/meta.json"
    local proj="$ROOT/build/ghidra-proj"
    local out="$ROOT/build/decomp-c/$name"

    mkdir -p "$proj" "$out"
    if [[ -n "$sym" ]]; then
        "$PY" tools/ghidra/export_3do_meta.py "$bin" --name "$name" --sym "$sym" -o "$meta"
    else
        "$PY" tools/ghidra/export_3do_meta.py "$bin" --name "$name" -o "$meta"
    fi

    rm -rf "$proj/${name}.rep" "$proj/${name}.gpr"
    "$GHIDRA_HOME/support/analyzeHeadless" "$proj" "$name" \
        -import "$bin" \
        -loader BinaryLoader \
        -loader-baseAddr 0x0 \
        -processor ARM:BE:32:v4 \
        -cspec default \
        -scriptPath "$ROOT/tools/ghidra" \
        -postScript Decompile3do.java "$meta" "$out" \
        -deleteProject
}

TARGETS=("$@")
if [[ ${#TARGETS[@]} -eq 0 ]]; then
    TARGETS=(launchme p p1e CinepakSubroutine SpeechSubroutine)
fi

for t in "${TARGETS[@]}"; do
    case "$t" in
        launchme)          decompile_one launchme extracted/launchme ;;
        p)                 decompile_one p extracted/p tools/p.sym ;;
        p1e)               decompile_one p1e extracted/p1e tools/p1e.sym ;;
        CinepakSubroutine) decompile_one CinepakSubroutine extracted/Perfect/Film/CinepakSubroutine ;;
        SpeechSubroutine)  decompile_one SpeechSubroutine extracted/Perfect/DOASys/SpeechSubroutine ;;
        *) echo "Unknown target: $t" >&2; exit 1 ;;
    esac
done
