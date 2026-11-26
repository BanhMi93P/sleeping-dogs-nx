param([int]$Jobs = 12)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "pc_env.ps1")

$src = Join-Path $script:RepoRoot "sdk\thirdparty\glslang"
$bld = Join-Path $script:RepoRoot "out\glslang"
New-Item -ItemType Directory -Force -Path $bld | Out-Null

if (-not (Test-Path (Join-Path $bld "CMakeCache.txt"))) {
    & cmake -S $src -B $bld -G Ninja -DCMAKE_BUILD_TYPE=Release @script:RexCmakeCompilers `
        -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DENABLE_GLSLANG_BINARIES=ON -DENABLE_HLSL=OFF `
        -DGLSLANG_ENABLE_INSTALL=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    if ($LASTEXITCODE -ne 0) { throw "glslang CMake configure failed ($LASTEXITCODE)" }
}
& cmake --build $bld --target glslangValidator -j $Jobs
if ($LASTEXITCODE -ne 0) { throw "glslangValidator build failed ($LASTEXITCODE)" }
Write-Host "Built: $(Join-Path $bld 'StandAlone\glslangValidator.exe')"
