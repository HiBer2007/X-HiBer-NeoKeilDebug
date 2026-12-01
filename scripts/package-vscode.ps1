param(
    [string]$Configuration = "Release",
    [switch]$SkipBackend
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$ext = Join-Path $root "vscode-extension"
$exe = Join-Path $root "build\neokeil-debug.exe"

if (-not $SkipBackend) {
    if (-not (Test-Path $exe)) {
        Write-Host "[1/3] building backend..."
        cmake -S $root -B (Join-Path $root "build") -G Ninja `
              -DCMAKE_C_COMPILER=H:/mingw64/bin/gcc.exe `
              -DCMAKE_CXX_COMPILER=H:/mingw64/bin/g++.exe `
              -DCMAKE_BUILD_TYPE=$Configuration
        cmake --build (Join-Path $root "build")
    }
}

Write-Host "[2/3] staging extension assets..."
$media = Join-Path $ext "media"
$bin = Join-Path $ext "bin"
New-Item -ItemType Directory -Force -Path $media, $bin, (Join-Path $root "dist") | Out-Null
Copy-Item (Join-Path $root "src\web\*") $media -Force
Copy-Item $exe (Join-Path $bin "neokeil-debug.exe") -Force
Copy-Item (Join-Path $root "LICENSE") (Join-Path $ext "LICENSE") -Force

$version = (Get-Content (Join-Path $ext "package.json") | ConvertFrom-Json).version
$vsix = Join-Path $root ("dist\xh-neokeil-debug-{0}.vsix" -f $version)
Write-Host "[3/3] packaging vsix $version..."
Push-Location $ext
try {
    npx --yes @vscode/vsce package --no-dependencies --allow-missing-repository -o $vsix
} finally {
    Pop-Location
}

Get-Item $vsix | Select-Object FullName, @{n='MB';e={[math]::Round($_.Length/1MB,2)}}
