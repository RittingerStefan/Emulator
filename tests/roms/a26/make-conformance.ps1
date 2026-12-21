# Builds conformance.a26 from the listing in conformance.txt (Windows PowerShell 5.1+).
#
# Every listing line "AAAA  bb bb ...  instruction ; comment" places its bytes at $AAAA (the
# cartridge is $F000-$FFFF). The instruction text is checked against the bytes by the 6502
# tests (tests/systems/atari2600/A26SystemTests.cpp), not here.

$ErrorActionPreference = 'Stop'
$listing = Join-Path $PSScriptRoot 'conformance.txt'
$output = Join-Path $PSScriptRoot 'conformance.a26'

$rom = New-Object byte[] 4096
for ($i = 0; $i -lt $rom.Length; $i++) { $rom[$i] = 0xFF }
$used = New-Object bool[] 4096
$errors = @()

foreach ($line in Get-Content $listing) {
    if ($line -notmatch '^([0-9A-F]{4})  (.*)$') { continue }
    $address = [Convert]::ToInt32($Matches[1], 16)
    $tokens = $Matches[2].Trim() -split '\s+'
    $bytes = @()
    foreach ($t in $tokens) {
        if ($t -notmatch '^[0-9A-F]{2}$') { break }
        $bytes += [Convert]::ToByte($t, 16)
    }
    for ($b = 0; $b -lt $bytes.Count; $b++) {
        $a = $address + $b
        if ($a -lt 0xF000 -or $a -gt 0xFFFF) { $errors += "${line}: outside the cartridge"; break }
        if ($used[$a - 0xF000]) { $errors += ('{0}: ${1:X4} is already used' -f $line, $a) }
        $used[$a - 0xF000] = $true
        $rom[$a - 0xF000] = $bytes[$b]
    }
}

if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Error $_ -ErrorAction Continue }
    exit 1
}
[System.IO.File]::WriteAllBytes($output, $rom)
Write-Output "wrote $output ($($rom.Length) bytes)"
