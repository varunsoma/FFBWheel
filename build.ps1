<#
.SYNOPSIS
  Builds the FFBWheel firmware with the Arm GNU Toolchain - no STM32CubeIDE, no make needed.

.DESCRIPTION
  Works in Windows PowerShell 5.1 and PowerShell 7+. Only needs arm-none-eabi-gcc.
  Output goes to build/<Config>/ : FFBWheel.elf, FFBWheel.bin, FFBWheel.hex, FFBWheel.map

.EXAMPLE
  .\build.ps1                 # Release build (-Os), same settings as the CubeIDE Release config
  .\build.ps1 -Config Debug   # Debug build (-O0 -g3)
  .\build.ps1 -Clean          # delete build/ first, then build
#>
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Config = 'Release',
    [switch]$Clean
)

$ErrorActionPreference = 'Continue'
Set-Location -LiteralPath $PSScriptRoot

# ── find the toolchain ────────────────────────────────────────────────────────
function Find-Gcc {
    $cmd = Get-Command arm-none-eabi-gcc -ErrorAction SilentlyContinue
    if ($cmd) { return (Split-Path -Parent $cmd.Source) }
    $patterns = @(
        'C:\Program Files\Arm\GNU Toolchain*\bin',
        'C:\Program Files (x86)\Arm\GNU Toolchain*\bin',
        'C:\Program Files (x86)\GNU Arm Embedded Toolchain\*\bin',
        'C:\Program Files (x86)\GNU Tools Arm Embedded\*\bin',
        'C:\ST\STM32CubeCLT*\GNU-tools-for-STM32\bin',
        'C:\ST\STM32CubeIDE*\STM32CubeIDE\plugins\com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32*\tools\bin',
        'C:\arm-gnu-toolchain*\bin'
    )
    foreach ($p in $patterns) {
        $hit = Get-ChildItem -Path $p -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
        if ($hit -and (Test-Path (Join-Path $hit.FullName 'arm-none-eabi-gcc.exe'))) { return $hit.FullName }
    }
    return $null
}
$bin = Find-Gcc
if (-not $bin) {
    Write-Host 'arm-none-eabi-gcc not found.' -ForegroundColor Red
    Write-Host 'Install the Arm GNU Toolchain, then open a NEW terminal / restart VS Code:'
    Write-Host '    winget install -e --id Arm.GnuArmEmbeddedToolchain'
    Write-Host '  or download it from https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads'
    Write-Host '  (tick "Add path to environment variable" in the installer).'
    exit 1
}
$exe = ''
if ($env:OS -eq 'Windows_NT') { $exe = '.exe' }
$gcc     = Join-Path $bin ("arm-none-eabi-gcc$exe")
$objcopy = Join-Path $bin ("arm-none-eabi-objcopy$exe")
$size    = Join-Path $bin ("arm-none-eabi-size$exe")
Write-Host ("Toolchain: " + (& $gcc --version | Select-Object -First 1))

# ── project description ───────────────────────────────────────────────────────
$outDir = Join-Path 'build' $Config
$objDir = Join-Path $outDir 'obj'
if ($Clean -and (Test-Path 'build')) { Remove-Item -Recurse -Force 'build' }
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

$includes = @(
    'Core/Inc',
    'Drivers/STM32F4xx_HAL_Driver/Inc',
    'Drivers/STM32F4xx_HAL_Driver/Inc/Legacy',
    'Drivers/CMSIS/Device/ST/STM32F4xx/Include',
    'Drivers/CMSIS/Include',
    'USB_DEVICE/App',
    'USB_DEVICE/Target',
    'Middlewares/ST/STM32_USB_Device_Library/Core/Inc',
    'Middlewares/ST/STM32_USB_Device_Library/Class/CustomHID/Inc',
    'Middlewares/ST/STM32_USB_Device_Library/Class/CDC/Inc'
)
$sourceDirs = @(
    'Core/Src',
    'USB_DEVICE/App',
    'USB_DEVICE/Target',
    'Middlewares/ST/STM32_USB_Device_Library/Core/Src',
    'Middlewares/ST/STM32_USB_Device_Library/Class/CustomHID/Src',
    'Middlewares/ST/STM32_USB_Device_Library/Class/CDC/Src',
    'Drivers/STM32F4xx_HAL_Driver/Src'
)
$startup = 'Core/Startup/startup_stm32f411ceux.s'
$linker  = 'STM32F411CEUX_FLASH.ld'

$cpu = @('-mcpu=cortex-m4', '-mthumb', '-mfpu=fpv4-sp-d16', '-mfloat-abi=hard')
$defs = @('-DUSE_HAL_DRIVER', '-DSTM32F411xE')
if ($Config -eq 'Debug') { $opt = @('-O0', '-g3'); $defs += '-DDEBUG' } else { $opt = @('-Os', '-g0') }
$cflags = $cpu + $defs + $opt + @('-std=gnu11', '-ffunction-sections', '-fdata-sections', '-Wall', '-fstack-usage', '-MMD') +
          ($includes | ForEach-Object { "-I$_" })
$sflags = $cpu + $opt + @('-x', 'assembler-with-cpp', '-MMD')
$ldflags = $cpu + @("-T$linker", '--specs=nosys.specs', '--specs=nano.specs', '-u', '_printf_float',
                    "-Wl,-Map=$outDir/FFBWheel.map", '-Wl,--gc-sections', '-static',
                    '-Wl,--start-group', '-lc', '-lm', '-Wl,--end-group')

$sources = @()
foreach ($d in $sourceDirs) {
    $sources += Get-ChildItem -Path $d -Filter '*.c' | Where-Object { $_.Name -notlike '*_template*' } |
                ForEach-Object { ($d + '/' + $_.Name) }
}
$sources += $startup

# ── compile (only what changed) ───────────────────────────────────────────────
function Test-UpToDate([string]$obj, [string]$dep) {
    if (-not (Test-Path $obj)) { return $false }
    $objTime = (Get-Item $obj).LastWriteTimeUtc
    if (-not (Test-Path $dep)) { return $false }
    $text = (Get-Content -Raw $dep) -replace '\\\r?\n', ' '
    $files = ($text -split '\s+') | Where-Object { $_ -ne '' -and -not $_.EndsWith(':') }
    foreach ($f in $files) {
        $path = $f -replace '\\ ', ' '
        if ((Test-Path $path) -and ((Get-Item $path).LastWriteTimeUtc -gt $objTime)) { return $false }
    }
    return $true
}

$objects = @()
$failed  = $false
$built   = 0
foreach ($src in $sources) {
    $name = ($src -replace '[\\/]', '_')
    $obj  = Join-Path $objDir ($name + '.o')
    $dep  = Join-Path $objDir ($name + '.d')
    $objects += $obj
    if (Test-UpToDate $obj $dep) { continue }
    Write-Host "  CC  $src"
    if ($src.EndsWith('.s')) { $args = $sflags + @('-c', $src, '-o', $obj, '-MF', $dep) }
    else                     { $args = $cflags + @('-c', $src, '-o', $obj, '-MF', $dep) }
    $out = & $gcc @args 2>&1 | ForEach-Object { $_.ToString() }
    if ($LASTEXITCODE -ne 0) { $failed = $true; $out | ForEach-Object { Write-Host $_ }; break }
    if ($out) { $out | ForEach-Object { Write-Host $_ } }   # warnings
    $built++
}
if ($failed) { Write-Host 'BUILD FAILED' -ForegroundColor Red; exit 1 }

# ── link ──────────────────────────────────────────────────────────────────────
$elf = Join-Path $outDir 'FFBWheel.elf'
$newest = $objects | ForEach-Object { (Get-Item $_).LastWriteTimeUtc } | Sort-Object -Descending | Select-Object -First 1
if ($built -gt 0 -or -not (Test-Path $elf) -or $newest -gt (Get-Item $elf).LastWriteTimeUtc) {
    Write-Host "  LD  $elf"
    $out = & $gcc @($objects + $ldflags + @('-o', $elf)) 2>&1 | ForEach-Object { $_.ToString() }
    if ($LASTEXITCODE -ne 0) { $out | ForEach-Object { Write-Host $_ }; Write-Host 'LINK FAILED' -ForegroundColor Red; exit 1 }
    if ($out) { $out | ForEach-Object { Write-Host $_ } }
    & $objcopy -O binary $elf (Join-Path $outDir 'FFBWheel.bin')
    & $objcopy -O ihex   $elf (Join-Path $outDir 'FFBWheel.hex')
}
& $size $elf
$binFile = Get-Item (Join-Path $outDir 'FFBWheel.bin')
Write-Host ("OK: {0}  ({1} bytes)" -f $binFile.FullName, $binFile.Length) -ForegroundColor Green
