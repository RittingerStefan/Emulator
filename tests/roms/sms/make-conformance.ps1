# Builds conformance.sms and ../gg/conformance.gg from the listing in conformance.txt
# (Windows PowerShell 5.1+).
#
# Every listing line "AAAA  bb bb ...  instruction ; comment" places its bytes at $AAAA in a
# 32 KiB image. The hand assembly itself (opcodes, operands, jump targets) is checked by
# emu_tests ("Z80: the conformance listings match their bytes"), using the Z80 disassembler.
# Addresses must increase and must not overlap.

$ErrorActionPreference = 'Stop'
$listing = Join-Path $PSScriptRoot 'conformance.txt'

$rom = New-Object byte[] 32768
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
    if ($address + $bytes.Count -gt 0x7FF0) { $errors += "${line}: runs into the header" }
    for ($i = 0; $i -lt $bytes.Count; $i++) { $rom[$address + $i] = $bytes[$i] }
    $next = $address + $bytes.Count
}
if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Error $_ -ErrorAction Continue }
    exit 1
}

# Header: "TMR SEGA", 2 reserved bytes, checksum, product code, version, region / size.
$magic = [System.Text.Encoding]::ASCII.GetBytes('TMR SEGA')
for ($i = 0; $i -lt 8; $i++) { $rom[0x7FF0 + $i] = $magic[$i] }
$sum = 0
for ($i = 0; $i -lt 0x7FF0; $i++) { $sum = ($sum + $rom[$i]) -band 0xFFFF }
$rom[0x7FFA] = $sum -band 0xFF
$rom[0x7FFB] = $sum -shr 8

foreach ($target in @(@{ File = 'conformance.sms'; Dir = $PSScriptRoot; Region = 0x4C },
                      @{ File = 'conformance.gg'; Dir = (Join-Path $PSScriptRoot '..\gg'); Region = 0x6C })) {
    $rom[0x7FFF] = $target.Region
    $path = Join-Path $target.Dir $target.File
    [System.IO.File]::WriteAllBytes($path, $rom)
    Write-Output "wrote $path ($($rom.Count) bytes)"
}
