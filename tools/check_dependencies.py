#!/usr/bin/env python3
"""Check that pmNFO.exe has no unexpected non-system DLL dependencies."""

import subprocess
import sys
from pathlib import Path

ALLOWED_DLLS = {
    "kernel32.dll",
    "user32.dll",
    "gdi32.dll",
    "shell32.dll",
    "ole32.dll",
    "shlwapi.dll",
    "d2d1.dll",
    "dwrite.dll",
    "dwmapi.dll",
    "winmm.dll",
    "winhttp.dll",
    "windowscodecs.dll",
    "msvcrt.dll",
    "ntdll.dll",
    "advapi32.dll",
    "comctl32.dll",
    "comdlg32.dll",
    "winspool.drv",
    "d3d11.dll",
    "dxgi.dll",
    "win32u.dll",
    "rpcrt4.dll",
    "ucrtbase.dll",
    "setupapi.dll",
    "version.dll",
    "cfgmgr32.dll",
    "bcrypt.dll",
    "cryptbase.dll",
    "sechost.dll",
    "imm32.dll",
}


def main() -> int:
    exe = Path("build/pmNFO.exe")
    if not exe.is_file():
        print(f"ERROR: {exe} not found", file=sys.stderr)
        return 1
    result = subprocess.run(
        ["x86_64-w64-mingw32-objdump", "-p", str(exe)],
        capture_output=True,
        text=True,
        check=True,
    )
    dlls = []
    for line in result.stdout.splitlines():
        stripped = line.strip()
        if stripped.startswith("DLL Name: "):
            dlls.append(stripped[len("DLL Name: "):].lower())
    unexpected = [dll for dll in dlls if dll not in ALLOWED_DLLS]
    if unexpected:
        print("ERROR: unexpected DLL dependencies:", file=sys.stderr)
        for dll in unexpected:
            print(f"  {dll}", file=sys.stderr)
        return 1
    print("OK: only expected system DLLs are referenced")
    for dll in sorted(dlls):
        print(f"  {dll}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
