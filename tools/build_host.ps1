param([int]$Jobs = 12)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "pc_env.ps1")

$sdkSrc = Join-Path $script:RepoRoot "sdk"
$hostBuild = Join-Path $sdkSrc "out\host"
$hostOut = Join-Path $sdkSrc "out\win-amd64"
New-Item -ItemType Directory -Force -Path $hostBuild, $hostOut | Out-Null

if (-not (Test-Path (Join-Path $hostBuild "CMakeCache.txt"))) {
    & cmake -S $sdkSrc -B $hostBuild -G Ninja -DCMAKE_BUILD_TYPE=Release @script:RexCmakeCompilers -DREXGLUE_ENABLE_TRACY=OFF
    if ($LASTEXITCODE -ne 0) { throw "Host SDK CMake configure failed ($LASTEXITCODE)" }
}
& cmake --build $hostBuild --target rexglue -j $Jobs
if ($LASTEXITCODE -ne 0) { throw "Host SDK rexglue build failed ($LASTEXITCODE)" }

$exeOut = Join-Path $hostOut "rexglue.exe"
if (-not (Test-Path -LiteralPath $exeOut)) {
    $builtExe = Get-ChildItem -LiteralPath $hostBuild -Recurse -Filter "rexglue.exe" | Select-Object -First 1
    if (-not $builtExe) { throw "rexglue.exe not found under $hostBuild or $hostOut" }
    Copy-Item -LiteralPath $builtExe.FullName -Destination $exeOut -Force
}
Write-Host "Built: $exeOut"
