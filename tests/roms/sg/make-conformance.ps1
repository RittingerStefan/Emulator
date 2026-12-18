# Builds conformance.sg from the listing in conformance.txt (Windows PowerShell 5.1+).
#
# Every listing line "AAAA  bb bb ...  instruction ; comment" places its bytes at $AAAA in an
# 8 KiB image. The hand assembly itself (opcodes, operands, jump targets) is checked by
# emu_tests ("Z80: the conformance listings match their bytes"), using the Z80 disassembler.
# Addresses must increase and must not overlap.

$ErrorActionPreference = 'Stop'
$listing = Join-Path $PSScriptRoot 'conformance.txt'
$output = Join-Path $PSScriptRoot 'conformance.sg'

$rom = New-Object byte[] 8192
$next = 0
$errors = @()
foreach ($line in Get-Content $listing) {
    if ($line -notmatch '^([0-9A-F]{4})  (.*)$') { continue }
    $address = [Convert]::ToInt32($Matches[1], 16)
    $bytes = @()
    foreach ($token in ($Matches[2].Trim() -split '\s+')) {
        if ($token -cnotmatch '^[0-9A-F]{2}$') { break }
        $bytes += [Convert]::ToByte($token, 16)
    }
    if ($address -lt $next) { $errors += ('{0}: overlaps the previous line (next free address {1:X4})' -f $line, $next) }
    if ($address + $bytes.Count -gt $rom.Count) { $errors += "${line}: does not fit in 8 KiB" }
    for ($i = 0; $i -lt $bytes.Count; $i++) { $rom[$address + $i] = $bytes[$i] }
    $next = $address + $bytes.Count
}
if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Error $_ -ErrorAction Continue }
    exit 1
}
[System.IO.File]::WriteAllBytes($output, $rom)
Write-Output "wrote $output ($($rom.Count) bytes)"
