<#
.SYNOPSIS
  Compares the code fingerprints Atlas logged from the running (Steam) game with the same byte ranges of the
  GOG Fallout4.exe that FERS analysed. READ-ONLY: it reads both files and writes nothing.

.DESCRIPTION
  1. In AtlasDiagnostics.ini set bCompareCode=1, start the game once (the main menu is enough), quit.
  2. Run:  .\Compare-AtlasCode.ps1 -GogExe "C:\...\GOG\Fallout 4\Fallout4.exe" -Log "...\AtlasDiagnostics.log"
  The script takes each "Code fingerprint" line from the log, hashes exactly the logged range (RVA range) of the
  GOG file, and prints MATCH or DIFFER. On DIFFER it shows the first differing byte, using the raw bytes Atlas
  logged. MATCH means the Steam code at that RVA is byte-identical to the GOG code FERS decompiled.

.NOTES
  Expected GOG Fallout4.exe 1.10.163.0 SHA-256 (RL-0019):
  5B2A58004F1856E51235132AB304B20C1434017067703E4282E8B0D5BC539623
#>
param(
    [Parameter(Mandatory = $true)][string]$GogExe,
    [Parameter(Mandatory = $true)][string]$Log
)
$ErrorActionPreference = 'Stop'
$ExpectedGog = '5B2A58004F1856E51235132AB304B20C1434017067703E4282E8B0D5BC539623'

$sha = [System.Security.Cryptography.SHA256]::Create()
$exe = [IO.File]::ReadAllBytes($GogExe)
$exeHash = -join ($sha.ComputeHash($exe) | ForEach-Object { $_.ToString('X2') })
Write-Host "GOG exe SHA-256: $exeHash"
if ($exeHash -ne $ExpectedGog) { Write-Warning "This is not the GOG 1.10.163.0 executable FERS analysed; results are not comparable." }

# PE section table: RVA -> file offset.
$pe = [BitConverter]::ToInt32($exe, 0x3C)
$count = [BitConverter]::ToUInt16($exe, $pe + 6)
$table = $pe + 24 + [BitConverter]::ToUInt16($exe, $pe + 20)
$sections = for ($i = 0; $i -lt $count; $i++) {
    $s = $table + 40 * $i
    [pscustomobject]@{
        Name = [Text.Encoding]::ASCII.GetString($exe, $s, 8).Trim([char]0)
        Va   = [BitConverter]::ToUInt32($exe, $s + 12)
        Raw  = [BitConverter]::ToUInt32($exe, $s + 20)
        Size = [BitConverter]::ToUInt32($exe, $s + 16)
    }
}
function Get-GogBytes([uint32]$begin, [uint32]$end) {
    foreach ($s in $sections) {
        if ($begin -ge $s.Va -and $end -le $s.Va + $s.Size) {
            $offset = [int]($s.Raw + ($begin - $s.Va))
            return ,$exe[$offset..($offset + [int]($end - $begin) - 1)]
        }
    }
    return $null
}
function Get-Field([string]$line, [string]$key) {
    foreach ($part in ($line -split ' \| ')) {
        if ($part.StartsWith("${key}: ")) { return $part.Substring($key.Length + 2) }
    }
    return $null
}
function HexToUInt([string]$text) { return [Convert]::ToUInt32($text.Replace('0x', ''), 16) }

$lines = Get-Content -LiteralPath $Log
$steamBytes = @{}   # RVA -> byte list (as logged, first 4 KB)
foreach ($line in $lines) {
    if ($line -notmatch 'Code fingerprint bytes \|') { continue }
    $rva = Get-Field $line 'RVA'
    if (-not $steamBytes.ContainsKey($rva)) { $steamBytes[$rva] = New-Object System.Collections.Generic.List[byte] }
    foreach ($h in ((Get-Field $line 'Bytes') -split ' ')) { $steamBytes[$rva].Add([Convert]::ToByte($h, 16)) }
}

$results = foreach ($line in $lines) {
    if ($line -notmatch 'Code fingerprint \| RVA:') { continue }
    $rva = Get-Field $line 'RVA'
    $name = Get-Field $line 'Name'
    $problem = Get-Field $line 'Problem'
    if ($problem) { [pscustomobject]@{ RVA = $rva; Result = 'NOT READ'; Detail = $problem; Name = $name }; continue }
    $range = (Get-Field $line 'Range') -split '-'
    $begin = HexToUInt $range[0]; $end = HexToUInt $range[1]
    $gog = Get-GogBytes $begin $end
    if ($null -eq $gog) { [pscustomobject]@{ RVA = $rva; Result = 'NOT IN GOG FILE'; Detail = 'range outside the file sections'; Name = $name }; continue }
    $gogHash = -join ($sha.ComputeHash([byte[]]$gog) | ForEach-Object { $_.ToString('X2') })
    if ($gogHash -eq (Get-Field $line 'SHA-256')) {
        [pscustomobject]@{ RVA = $rva; Result = 'MATCH'; Detail = "$($end - $begin) bytes, $(Get-Field $line 'Source')"; Name = $name }
        continue
    }
    $detail = 'hashes differ'
    if ($steamBytes.ContainsKey($rva)) {
        $steam = $steamBytes[$rva]
        $n = [Math]::Min($steam.Count, $gog.Length)
        $diffs = 0; $first = -1
        for ($i = 0; $i -lt $n; $i++) { if ($steam[$i] -ne $gog[$i]) { $diffs++; if ($first -lt 0) { $first = $i } } }
        if ($first -ge 0) {
            $detail = ('{0} of the first {1} bytes differ; first at 0x{2:X8}: Steam {3:X2}, GOG {4:X2}' -f $diffs, $n, ($begin + $first), $steam[$first], $gog[$first])
        } else {
            $detail = "the first $n bytes are equal; the difference is after the logged 4 KB"
        }
    }
    [pscustomobject]@{ RVA = $rva; Result = 'DIFFER'; Detail = $detail; Name = $name }
}

if (-not $results) { Write-Warning "No 'Code fingerprint' lines in the log. Was bCompareCode=1 set, and is this the log of that run?"; return }
$results | Format-Table -AutoSize -Wrap
$m = @($results | Where-Object Result -eq 'MATCH').Count
Write-Host "$m of $(@($results).Count) functions are byte-identical between the running game and the GOG file."
Write-Host 'A DIFFER can also mean another mod has patched that function in memory; check which DLLs are installed.'
