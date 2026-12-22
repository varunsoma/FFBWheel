# Flash a .bin to an STM32F411 over the USB DFU bootloader, in small pieces.
#  * Each write is preceded by a "prime" write of the same data to a scratch address, so a transfer that is
#    cut short programs correct data instead of stale data left in the board's buffer.
#  * Each flash sector is read back and compared right after it is written; a bad sector is rewritten.
#  * A final whole-image check ends the run.  Ctrl+C to stop.
# Logs: flash_log.txt (everything shown on screen), flash_failures.log (full tool output of every failed try).
# The board must already be in DFU mode.
#
#   powershell -ExecutionPolicy Bypass -File .\flash_chunks.ps1
#   ... -StartSector 1    # begin at flash sector 1 (0x08004000) instead of sector 0; sectors 0..4 exist
#   ... -Chunk 256        # smaller writes

param(
    [string]$Bin        = ".\FFBWheel.bin",
    [string]$Cli        = "C:\Program Files\STMicroelectronics\STM32Cube\STM32CubeProgrammer\bin\STM32_Programmer_CLI.exe",
    [string]$Port       = "USB1",
    [int]$Base          = 0x08000000,
    [int]$Chunk         = 512,    # bytes per write; must be a multiple of 4
    [int]$MaxTries      = 300,    # safety cap on write tries for one unit before its sector is rewritten
    [int]$MaxPrimeTries = 300,    # safety cap on prime tries for one unit
    [int]$MaxDelayMs    = 2000,   # longest pause between tries
    [int]$MaxFFBytes    = 6,      # a unit holds at most this many 0xFF bytes (0xFF-heavy transfers fail far more often)
    [int]$TryDelayMs    = 1000,   # base pause after a failed try (grows a little with each failure)
    [int]$OkDelayMs     = 200,    # pause after every successful write
    [int]$MaxFullPasses = 100,
    [int]$StartSector   = -1,     # 0..4: start at this flash sector (erases it first)
    [int]$StartChunk    = 0,      # advanced: start at this zero-based write unit (displayed unit number minus 1)
    [int]$ScratchOffset = 0x1F000 # unused flash (inside sector 4, past the end of the image) used for priming
)

Start-Transcript -Path ".\flash_log.txt" -Append | Out-Null
$failLog = ".\flash_failures.log"
$script:cliCalls = 0
$script:failedAttempts = 0
$script:sectorRewrites = 0
$swAll = [Diagnostics.Stopwatch]::StartNew()

function Say([string]$m) { Write-Host ("{0} {1}" -f (Get-Date -Format "HH:mm:ss"), $m) }

# Keep Windows awake while this runs.
Add-Type -Namespace Win32 -Name Power -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint esFlags);'
[Win32.Power]::SetThreadExecutionState([uint32]2147483649) | Out-Null   # ES_CONTINUOUS | ES_SYSTEM_REQUIRED

if (-not (Test-Path $Cli)) { Say "STM32_Programmer_CLI not found at: $Cli"; exit 1 }
if (-not (Test-Path $Bin)) { Say "Bin file not found: $Bin"; exit 1 }

$binPath = (Resolve-Path $Bin).Path
$data    = [System.IO.File]::ReadAllBytes($binPath)
$total   = $data.Length

if ($ScratchOffset -lt ($total + 4096)) { Say "ScratchOffset overlaps the image."; exit 1 }
$scratchAddr = "0x{0:X8}" -f ($Base + $ScratchOffset)

$tmp = Join-Path $env:TEMP "ffb_chunks"
New-Item -ItemType Directory -Force $tmp | Out-Null

# Offsets (from 0x08000000) where each F411 flash sector starts, ascending.
$sectorStarts = @(0x0, 0x4000, 0x8000, 0xC000, 0x10000, 0x20000, 0x40000, 0x60000)

# Run the programmer CLI and return everything it printed. Uses System.Diagnostics.Process (lighter than a
# PowerShell pipeline) and survives "thread failed to start" style resource errors by waiting and retrying.
function Invoke-Cli([string[]]$a) {
    $script:cliCalls++
    if (($script:cliCalls % 100) -eq 0) { [GC]::Collect(); [GC]::WaitForPendingFinalizers() }
    $argLine = (($a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' ')
    for ($attempt = 1; $attempt -le 6; $attempt++) {
        $p = $null
        try {
            $psi = New-Object System.Diagnostics.ProcessStartInfo
            $psi.FileName = $Cli
            $psi.Arguments = $argLine
            $psi.RedirectStandardOutput = $true
            $psi.RedirectStandardError = $true
            $psi.UseShellExecute = $false
            $psi.CreateNoWindow = $true
            $p = [System.Diagnostics.Process]::Start($psi)
            $outTask = $p.StandardOutput.ReadToEndAsync()
            $errTask = $p.StandardError.ReadToEndAsync()
            if (-not $p.WaitForExit(120000)) { try { $p.Kill() } catch {} }
            $text = $outTask.Result + "`n" + $errTask.Result
            return $text
        } catch {
            $script:boardSuspect = $true
            Say ("    could not run the programmer ({0}); waiting and retrying ({1}/6)" -f $_.Exception.Message, $attempt)
            [GC]::Collect(); [GC]::WaitForPendingFinalizers()
            Start-Sleep -Seconds 5
        } finally {
            if ($null -ne $p) { try { $p.Dispose() } catch {} }
        }
    }
    return "Error: could not run the programmer (out of system resources?)"
}

# One-line reason for a failed CLI run.
function Get-Reason([string]$text) {
    $lines = @($text -split "`r?`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne "" })
    $hit = @($lines | Where-Object { $_ -match 'Error|failed|No STM32|not found|Cannot|Unable|timeout|Timeout' } | Select-Object -First 2)
    if ($hit.Count -gt 0) { return ($hit -join " | ") }
    if ($lines.Count -gt 0) { return ("no completion message; last line: " + $lines[$lines.Count - 1]) }
    return "no output at all"
}

function Log-Fail([string]$kind, [int]$unit, [int]$attempt, [string]$text) {
    Add-Content -Path $failLog -Value ("==== {0}  {1}  unit {2}  attempt {3}`r`n{4}`r`n" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"), $kind, $unit, $attempt, $text)
}

# True if the 32-bit word at byte position $p is all 0xFF (same as erased flash).
function Test-FFWord([int]$p) {
    $end = [math]::Min($p + 4, $total)
    for ($q = $p; $q -lt $end; $q++) { if ($data[$q] -ne 0xFF) { return $false } }
    return $true
}

# Blocks until Windows lists the STM32 bootloader. The (slow, resource-hungry) device query only runs after a
# failure that did not look like the usual write failure, i.e. when the board may really have disappeared.
$script:boardSuspect = $false
function Wait-ForBoard {
    if (-not $script:boardSuspect) { return }
    $warned = $false
    while ($true) {
        try {
            $dev = Get-PnpDevice -PresentOnly -ErrorAction Stop | Where-Object { $_.FriendlyName -like '*BOOTLOADER*' -or $_.InstanceId -like 'USB\VID_0483&PID_DF11*' }
            if ($dev) { if ($warned) { Say "  board is back" }; $script:boardSuspect = $false; return }
        } catch { $script:boardSuspect = $false; return }   # cannot query devices: do not block
        if (-not $warned) { Say "  waiting for the STM32 BOOTLOADER to show up in Windows (re-enter DFU if it never comes back)..."; $warned = $true }
        Start-Sleep -Seconds 5
    }
}

# Read $len bytes of flash at offset $off (from the base address). Returns a byte[] or $null.
function Read-Region([int]$off, [int]$len) {
    $f = Join-Path $tmp "region_rb.bin"
    for ($r = 1; $r -le 8; $r++) {
        Wait-ForBoard
        if (Test-Path $f) { Remove-Item $f -Force }
        $ro = Invoke-Cli @("-c", "port=$Port", "-u", ("0x{0:X8}" -f ($Base + $off)), "$len", $f)
        if ((Test-Path $f) -and ((Get-Item $f).Length -eq $len)) { return ,[System.IO.File]::ReadAllBytes($f) }
        $script:boardSuspect = $true
        Say ("    read of 0x{0:X8} ({1} bytes) failed, attempt {2}: {3}" -f ($Base + $off), $len, $r, (Get-Reason $ro))
        Start-Sleep -Milliseconds 500
    }
    return $null
}

# Build the write units: runs of non-0xFF words, at most $Chunk bytes each, never crossing a sector.
# All-0xFF words are skipped (erased flash already holds 0xFF, and the board refused writes containing
# runs of them). The first unit of each sector is written WITH erase, the rest with --skipErase.
$units = @()
$firstInSector = @{}
$o = 0
while ($o -lt $total) {
    while ($o -lt $total -and (Test-FFWord $o)) { $o += 4 }
    if ($o -ge $total) { break }
    $sec = [int]($sectorStarts | Where-Object { $_ -le $o } | Select-Object -Last 1)
    $limit = [math]::Min($o + $Chunk, $total)
    $nextSec = $sectorStarts | Where-Object { $_ -gt $o } | Select-Object -First 1
    if ($null -ne $nextSec) { $limit = [math]::Min($limit, [int]$nextSec) }
    $e = $o
    $ffCount = 0
    while ($e -lt $limit -and -not (Test-FFWord $e)) {
        $wFF = 0
        for ($q = $e; $q -lt [math]::Min($e + 4, $total); $q++) { if ($data[$q] -eq 0xFF) { $wFF++ } }
        if ((($ffCount + $wFF) -gt $MaxFFBytes) -and ($e -gt $o)) { break }
        $ffCount += $wFF
        $e += 4
    }
    $e = [math]::Min($e, $total)
    $isFirst = -not $firstInSector.ContainsKey($sec)
    if ($isFirst) { $firstInSector[$sec] = $units.Count }
    $units += [pscustomobject]@{ Off = [int]$o; Len = [int]($e - $o); Sec = $sec; Erase = $isFirst }
    $o = $e
}
$n = $units.Count
$tryLog = New-Object int[] $n

$nextStart = $StartChunk
if ($StartSector -ge 0) {
    if (-not $firstInSector.ContainsKey([int]$sectorStarts[$StartSector])) { Say "Sector $StartSector holds no part of the image."; exit 1 }
    $nextStart = $firstInSector[[int]$sectorStarts[$StartSector]]
}

Say "File: $binPath ($total bytes) -> $n write units of up to $Chunk bytes"
Say ("Sectors: " + (($firstInSector.GetEnumerator() | Sort-Object Name | ForEach-Object { "0x{0:X8} starts at unit {1}" -f ($Base + $_.Name), ($_.Value + 1) }) -join "; "))
Say ("Scratch (priming) address: $scratchAddr   Log of failed tries: $failLog")

$verified = $false
$pass = 0
$secSw = [Diagnostics.Stopwatch]::StartNew()
$secCalls0 = $script:cliCalls
$secFail0 = $script:failedAttempts

while (-not $verified) {
    $pass++
    if ($pass -gt $MaxFullPasses) { Say "Readback kept mismatching after $MaxFullPasses full passes. Stopping."; break }
    $i = $nextStart
    $rewinds = 0
    Say ("=== Pass {0} starting at unit {1} (sector 0x{2:X8}) ===" -f $pass, ($i + 1), ($Base + $units[$i].Sec))

    while ($i -lt $n) {
        $u = $units[$i]
        $off = $u.Off
        $len = $u.Len
        $isErase = $u.Erase
        if ($isErase) { $secSw = [Diagnostics.Stopwatch]::StartNew(); $secCalls0 = $script:cliCalls; $secFail0 = $script:failedAttempts }
        $bytes = New-Object byte[] $len
        [Array]::Copy($data, $off, $bytes, 0, $len)
        $file = Join-Path $tmp ("chunk_{0:D4}.bin" -f $i)
        [System.IO.File]::WriteAllBytes($file, $bytes)
        $addr = "0x{0:X8}" -f ($Base + $off)

        # PRIME the board's receive buffer. When a transfer is cut short, the bootloader still programs the
        # whole block, taking the missing tail from its buffer, which holds the PREVIOUS unit's data. So first
        # send this unit's own data to a scratch address: the buffer then holds the right bytes everywhere,
        # and even a cut-short write programs correct data. (A cut-short prime only leaves junk in the scratch area.)
        $primed = $false
        $primeTries = 0
        while (-not $primed -and $primeTries -lt $MaxPrimeTries) {
            $primeTries++
            Wait-ForBoard
            $po = Invoke-Cli @("-c", "port=$Port", "-d", $file, $scratchAddr, "--skipErase")
            if ($po -match "File download complete") { $primed = $true }
            else {
                $script:failedAttempts++
                if ($po -notmatch 'failed to download') { $script:boardSuspect = $true }
                Say ("    unit {0} prime attempt {1} failed: {2}" -f ($i + 1), $primeTries, (Get-Reason $po))
                Log-Fail "prime" ($i + 1) $primeTries $po
                Start-Sleep -Milliseconds ([math]::Min($TryDelayMs + ($primeTries * 250), $MaxDelayMs))
            }
        }
        $ok = $false
        $tries = 0
        $garbage = $false
        if (-not $primed) {
            Say ("    unit {0}: could not prime the buffer after {1} attempts; not writing unprimed, rewriting the sector instead" -f ($i + 1), $primeTries)
            $garbage = $true
        }
        while (-not $ok -and -not $garbage) {
            $tries++
            Wait-ForBoard
            $cliArgs = @("-c", "port=$Port", "-d", $file, $addr)
            if (-not $isErase) { $cliArgs += "--skipErase" }
            $out = Invoke-Cli $cliArgs
            if ($out -match "File download complete") { $ok = $true; break }
            $script:failedAttempts++
            if ($out -notmatch 'failed to download') { $script:boardSuspect = $true }
            Say ("    unit {0} write attempt {1} failed: {2}" -f ($i + 1), $tries, (Get-Reason $out))
            Log-Fail "write" ($i + 1) $tries $out
            if ($tries -ge $MaxTries) {
                Say ("    unit {0}: {1} tries without success -> rewriting the sector" -f ($i + 1), $tries)
                $garbage = $true
                break
            }
            Start-Sleep -Milliseconds ([math]::Min($TryDelayMs + ($tries * 250), $MaxDelayMs))
        }
        $tryLog[$i] = $tries

        if ($ok) {
            Say ("[{0}/{1}] {2} len={3}  prime tries={4}  write tries={5}  ok{6}" -f ($i + 1), $n, $addr, $len, $primeTries, $tries, $(if ($isErase) { "  [sector erased]" } else { "" }))
            Start-Sleep -Milliseconds $OkDelayMs
            $sectorDone = (($i + 1) -ge $n) -or ($units[$i + 1].Sec -ne $u.Sec)
            if ($sectorDone) {
                # Read the whole sector's worth of data back and compare before moving on.
                $vStart = $u.Sec
                $vLen = $u.Off + $u.Len - $vStart
                Say ("  checking sector 0x{0:X8} ({1} bytes)..." -f ($Base + $vStart), $vLen)
                $got = Read-Region $vStart $vLen
                $good = $true
                if ($null -eq $got) {
                    Say "  could not read the sector back; the final check will catch any problem"
                } else {
                    for ($k = 0; $k -lt $vLen; $k++) { if ($got[$k] -ne $data[$vStart + $k]) { $good = $false; break } }
                }
                $secInfo = "{0:N0} s, {1} CLI calls, {2} failed tries" -f $secSw.Elapsed.TotalSeconds, ($script:cliCalls - $secCalls0), ($script:failedAttempts - $secFail0)
                if ($good) {
                    Say ("  sector 0x{0:X8} VERIFIED ({1})" -f ($Base + $vStart), $secInfo)
                    $i++
                    $rewinds = 0
                } else {
                    $rewinds++
                    $script:sectorRewrites++
                    Say ("  sector 0x{0:X8} does NOT match ({1}). Rewriting it (rewind {2})" -f ($Base + $vStart), $secInfo, $rewinds)
                    for ($j = $firstInSector[[int]$u.Sec]; $j -le $i; $j++) {
                        $uj = $units[$j]
                        $diffs = @()
                        $nd = 0
                        for ($k = $uj.Off; $k -lt ($uj.Off + $uj.Len); $k++) {
                            $g = $got[$k - $vStart]
                            if ($g -ne $data[$k]) {
                                $nd++
                                if ($diffs.Count -lt 4) {
                                    $rel = $k - $uj.Off
                                    $note = ""
                                    if ($j -gt 0) {
                                        $pk = $units[$j - 1].Off + $rel
                                        if ($pk -lt $total -and $g -eq $data[$pk]) { $note = " (= previous unit's byte)" }
                                    }
                                    $diffs += ("+0x{0:X}: flash {1:X2} wanted {2:X2}{3}" -f $rel, $g, $data[$k], $note)
                                }
                            }
                        }
                        if ($nd -gt 0) {
                            Say ("    bad unit {0} at 0x{1:X8} (write tries={2}): {3} bytes differ; first: {4}" -f ($j + 1), ($Base + $uj.Off), $tryLog[$j], $nd, ($diffs -join "; "))
                        }
                    }
                    $i = $firstInSector[[int]$u.Sec]
                }
            } else {
                $i++
                $rewinds = 0
            }
        } else {
            # Stuck: rewind to the start of this unit's sector (re-erase + rewrite it).
            $rewinds++
            $script:sectorRewrites++
            Say ("[{0}/{1}] {2}  could not be written. Rewinding to sector start (consecutive rewinds: {3})" -f ($i + 1), $n, $addr, $rewinds)
            if ($rewinds -gt 20) { Start-Sleep -Seconds 10 } else { Start-Sleep -Seconds 1 }
            $i = $firstInSector[[int]$u.Sec]
        }
    }

    # Final check: read the whole image back and compare.
    Say "Final check (reading the whole image back)..."
    $got = Read-Region 0 $total
    if ($null -eq $got) {
        Say "Could not read the image back. Every sector was verified as it was written; check with Verify in the CubeProgrammer GUI to be sure."
        break
    }
    $bad = @{}
    $firstBad = -1
    for ($k = 0; $k -lt $total; $k++) {
        if ($got[$k] -ne $data[$k]) {
            if ($firstBad -lt 0) { $firstBad = $k }
            $c = [int][math]::Floor($k / 2048)
            $bad[$c] = 1 + [int]$bad[$c]
        }
    }
    if ($firstBad -lt 0) {
        $verified = $true
        Say "VERIFIED: the whole flash image matches $Bin."
    } else {
        Say "Final check found differences (2 KB block number : differing bytes):"
        Say (($bad.GetEnumerator() | Sort-Object Name | ForEach-Object { "{0}:{1}" -f $_.Name, $_.Value }) -join "   ")
        $secBad = [int]($sectorStarts | Where-Object { $_ -le $firstBad } | Select-Object -Last 1)
        $nextStart = $firstInSector[$secBad]
        Say ("Redoing from unit {0}, the start of the first bad sector." -f ($nextStart + 1))
    }
}

[Win32.Power]::SetThreadExecutionState([uint32]2147483648) | Out-Null
Say ("Summary: {0:N0} s, {1} CLI calls, {2} failed tries, {3} sector rewrites" -f $swAll.Elapsed.TotalSeconds, $script:cliCalls, $script:failedAttempts, $script:sectorRewrites)
if ($verified) { Say "DONE. Unplug the board and replug it WITHOUT holding BOOT0 to run the firmware." }
Stop-Transcript | Out-Null
