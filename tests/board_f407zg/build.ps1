param(
    [string]$Toolchain = "C:\Users\HiBer2007\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin"
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $here "build"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$gcc = Join-Path $Toolchain "arm-none-eabi-gcc.exe"
$gxx = Join-Path $Toolchain "arm-none-eabi-g++.exe"
$objcopy = Join-Path $Toolchain "arm-none-eabi-objcopy.exe"
$size = Join-Path $Toolchain "arm-none-eabi-size.exe"
foreach ($t in $gcc, $gxx, $objcopy, $size) {
    if (-not (Test-Path $t)) { throw "toolchain missing: $t" }
}

$common = @(
    "-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard",
    "-O0", "-g3", "-ffunction-sections", "-fdata-sections"
)

Write-Host "[1/3] compile"
& $gxx @common "-std=c++20" "-fno-exceptions" "-fno-rtti" "-Wall" "-Wextra" "-nostdlib" `
    "-c" (Join-Path $here "main.cpp") "-o" (Join-Path $out "main.o")
& $gcc @common "-c" (Join-Path $here "startup.s") "-o" (Join-Path $out "startup.o")

Write-Host "[2/3] link"
& $gxx @common "-nostdlib" "-nostartfiles" "-Wl,--gc-sections" `
    "-T" (Join-Path $here "link.ld") `
    (Join-Path $out "main.o") (Join-Path $out "startup.o") `
    "-o" (Join-Path $out "f407zg_test.elf") `
    "-Wl,-Map=$(Join-Path $out 'f407zg_test.map')"

Write-Host "[3/3] artifacts"
& $objcopy -O binary (Join-Path $out "f407zg_test.elf") (Join-Path $out "f407zg_test.bin")
& $objcopy -O ihex (Join-Path $out "f407zg_test.elf") (Join-Path $out "f407zg_test.hex")
& $size (Join-Path $out "f407zg_test.elf")
Get-ChildItem $out -Filter "f407zg_test.*" | Select-Object Name, @{n='KB';e={[math]::Round($_.Length/1KB,1)}}
