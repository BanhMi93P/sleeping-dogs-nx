# PowerShell host build environment for Sleeping_Dogs-nx (PowerShell only, zero writes to C:, space-free W: drive).
$ErrorActionPreference = "Stop"

$script:WorkRoot = "G:\!Project\!port\Sleeping Dogs"
$script:TempDirReal = Join-Path $script:WorkRoot "temp"
New-Item -ItemType Directory -Force -Path $script:TempDirReal | Out-Null

# Map session-local DOS drive W: -> WorkRoot so GCC LTO lto-wrapper never sees spaces in TEMP or build paths.
if (-not (Test-Path -LiteralPath "W:\")) {
    if (-not ("SdDosDrive" -as [type])) {
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SdDosDrive {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool DefineDosDeviceW(uint dwFlags, string lpDeviceName, string lpTargetPath);
}
"@
    }
    if (-not [SdDosDrive]::DefineDosDeviceW(0, "W:", $script:WorkRoot)) {
        throw "Failed to map W: to $script:WorkRoot (Win32 error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
    }
}

$script:TempDir = "W:\temp"
New-Item -ItemType Directory -Force -Path $script:TempDir, "W:\temp\pip", "W:\temp\pycache", "W:\temp\ccache", "W:\temp\sccache", "W:\temp\vcpkg" | Out-Null
$env:TEMP = $script:TempDir
$env:TMP = $script:TempDir
$env:PIP_CACHE_DIR = "W:\temp\pip"
$env:PYTHONPYCACHEPREFIX = "W:\temp\pycache"
$env:PYTHONDONTWRITEBYTECODE = "1"
$env:CCACHE_DIR = "W:\temp\ccache"
$env:SCCACHE_DIR = "W:\temp\sccache"
$env:VCPKG_DEFAULT_BINARY_CACHE = "W:\temp\vcpkg"

$vsDll = "D:\Visual Studio\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
if (-not (Get-Command Enter-VsDevShell -ErrorAction SilentlyContinue)) {
    Import-Module $vsDll
}
Enter-VsDevShell -VsInstallPath "D:\Visual Studio" -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null

$cmakeBin = "D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$ninjaBin = "D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
$llvmBin = "C:\Program Files\LLVM\bin"
$pyBin = Join-Path $env:LOCALAPPDATA "Programs\Python\Python311"
$env:PATH = "$pyBin;$cmakeBin;$ninjaBin;$llvmBin;$env:PATH"

$script:RepoRoot = "W:\Sleeping_Dogs-nx"
$script:PyExe = (Join-Path $pyBin "python.exe") -replace '\\', '/'
$env:REXGLUE_DUMP_IMAGE = "W:\Sleeping_Dogs-nx\out\renut_image.bin"

$script:RexCmakeCompilers = @(
    "-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe",
    "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe",
    "-DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc",
    "-DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc",
    "-DCMAKE_LINKER_TYPE=LLD",
    "-DCMAKE_RC_COMPILER=C:/Program Files/LLVM/bin/llvm-rc.exe",
    "-DCMAKE_AR=C:/Program Files/LLVM/bin/llvm-ar.exe",
    "-DCMAKE_C_FLAGS=-march=x86-64-v2",
    "-DCMAKE_CXX_FLAGS=-march=x86-64-v2",
    "-DPYTHON_EXECUTABLE=$($script:PyExe)",
    "-DPython3_EXECUTABLE=$($script:PyExe)"
)
