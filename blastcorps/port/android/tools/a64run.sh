#!/bin/bash
# The aarch64 bc_headless (android.mk headless-a64) under qemu-aarch64, as a drop-in for the Windows
# bc_headless.exe in tools/tracecmp.py: arguments that are Windows paths (\\wsl.localhost\..., C:\...) are
# turned back into WSL paths.  QEMU: qemu-aarch64-static (default ~/bcandroid/qemu, a local test tool:
# never in the repository); A64_EXE: the executable (default ~/bcandroid/build/headless/bc_headless).
QEMU=${QEMU:-$HOME/bcandroid/qemu/usr/bin/qemu-aarch64-static}
EXE=${A64_EXE:-$HOME/bcandroid/build/headless/bc_headless}
args=()
for a in "$@"; do
  case "$a" in
    \\\\*|[A-Za-z]:\\*) args+=("$(wslpath -u "$a")") ;;
    *) args+=("$a") ;;
  esac
done
exec "$QEMU" "$EXE" "${args[@]}"
