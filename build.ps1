# Builds RTSSDesktopOSD.exe with CMake + Ninja, using MinGW-w64 g++ (e.g. w64devkit or MSYS2) or MSVC.
# The compiler, CMake and Ninja are taken from PATH. If they are not on it, pass -Toolchain (or set
# the RTSSOSD_TOOLCHAIN environment variable) to the folder that holds them, e.g. w64devkit's bin.
param(
    [ValidateSet('Release', 'Debug')] [string] $Config = 'Release',
    [string] $Toolchain = $env:RTSSOSD_TOOLCHAIN
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root "build\$Config"

if ($Toolchain) {
    if (-not (Test-Path -LiteralPath $Toolchain)) { throw "Toolchain folder not found: $Toolchain" }
    $env:PATH = "$Toolchain;$env:PATH"
}
$hint = 'Put it on PATH, or pass -Toolchain <folder> (or set RTSSOSD_TOOLCHAIN) to the folder that holds it.'
if (-not (Get-Command g++ -ErrorAction SilentlyContinue) -and -not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw "No C++ compiler found. Install MinGW-w64 g++ (w64devkit, MSYS2) or Visual Studio Build Tools. $hint"
}
foreach ($tool in 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool not found. $hint" }
}

cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$exe = Join-Path $build 'RTSSDesktopOSD.exe'
"Built: $exe ($([math]::Round((Get-Item $exe).Length / 1KB)) KB)"
