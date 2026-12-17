# Local dev build: configures (first time) and builds Release with the Visual Studio generator.
param([string]$Version = "0.0.0", [string]$Generator = "Visual Studio 18 2026")
$ErrorActionPreference = "Stop"
if (-not (Test-Path build/CMakeCache.txt)) {
    cmake -S . -B build -G $Generator -A x64 "-DVC_VERSION=$Version"
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
cmake --build build --config Release --parallel
exit $LASTEXITCODE
