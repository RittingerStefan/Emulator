# Builds conformance.nes from the listing in conformance.txt (Windows PowerShell 5.1+).
#
# Every listing line "AAAA  bb bb bb  MNEMONIC operand" places its bytes at $AAAA (PRG ROM is
# $C000-$FFFF). For instructions the script also checks the hand assembly: opcode against
# mnemonic + addressing mode, operand bytes against the written operand, branch offsets
# against their targets, and that each address follows from the previous line's size.

$ErrorActionPreference = 'Stop'
$listing = Join-Path $PSScriptRoot 'conformance.txt'
$output = Join-Path $PSScriptRoot 'conformance.nes'

$opcodes = @{
    'ADC zp' = 0x65; 'AND imm' = 0x29; 'BCC rel' = 0x90; 'BIT abs' = 0x2C; 'BIT zp' = 0x24
    'BNE rel' = 0xD0; 'BPL rel' = 0x10; 'BVC rel' = 0x50; 'CLD imp' = 0xD8; 'CPX imm' = 0xE0
    'DEC abs' = 0xCE; 'DEX imp' = 0xCA; 'DEY imp' = 0x88; 'INC abs' = 0xEE; 'INC zp' = 0xE6
    'INX imp' = 0xE8; 'JMP abs' = 0x4C; 'LDA abs' = 0xAD; 'LDA absx' = 0xBD; 'LDA imm' = 0xA9
    'LDA zp' = 0xA5; 'LDX imm' = 0xA2; 'LDY imm' = 0xA0; 'LSR acc' = 0x4A; 'PHA imp' = 0x48
    'PLA imp' = 0x68; 'ROL zp' = 0x26; 'RTI imp' = 0x40; 'SEI imp' = 0x78; 'STA abs' = 0x8D
    'STA absx' = 0x9D; 'STA zp' = 0x85; 'STA zpx' = 0x95; 'STX abs' = 0x8E; 'STY abs' = 0x8C
    'TAX imp' = 0xAA; 'TXA imp' = 0x8A; 'TXS imp' = 0x9A; 'TYA imp' = 0x98
}
$branches = 'BCC', 'BCS', 'BEQ', 'BMI', 'BNE', 'BPL', 'BVC', 'BVS'

$prg = New-Object byte[] 16384
$expected = -1
$errors = @()

foreach ($line in Get-Content $listing) {
    if ($line -notmatch '^([0-9A-F]{4})  (.*)$') { continue }
    $address = [Convert]::ToInt32($Matches[1], 16)
    $tokens = $Matches[2].Trim() -split '\s+'
    $bytes = @()
    $i = 0
    while ($i -lt $tokens.Count -and $tokens[$i] -match '^[0-9A-F]{2}$') {
        $bytes += [Convert]::ToByte($tokens[$i], 16)
        $i++
    }
    if ($address -lt 0xC000 -or $address + $bytes.Count -gt 0x10000) { $errors += "${line}: outside PRG ROM"; continue }
    if ($expected -ge 0 -and $address -ne $expected -and ($address -lt $expected -or $address - $expected -lt 16)) {
        $errors += ('{0}: expected address {1:X4}' -f $line, $expected)
    }
    $expected = $address + $bytes.Count
    for ($b = 0; $b -lt $bytes.Count; $b++) { $prg[$address - 0xC000 + $b] = $bytes[$b] }

    # Instruction lines: columns 16-35 hold "MNEMONIC operand", comments start at column 36.
    if ($bytes.Count -gt 3 -or $line.Length -le 16) { continue }
    $instruction = $line.Substring(16, [Math]::Min(20, $line.Length - 16)).Trim() -split '\s+'
    if ($instruction[0] -cnotmatch '^[A-Z]{3}$') { continue }
    $mnemonic = $instruction[0]
    $operand = if ($instruction.Count -gt 1) { $instruction[1] } else { '' }
    $value = $null
    if ($mnemonic -in $branches) { $mode = 'rel'; $value = [Convert]::ToInt32($operand.Substring(1), 16) }
    elseif ($operand -ceq 'A') { $mode = 'acc' }
    elseif ($operand -eq '') { $mode = 'imp' }
    elseif ($operand -match '^#\$([0-9A-F]{2})$') { $mode = 'imm'; $value = [Convert]::ToInt32($Matches[1], 16) }
    elseif ($operand -match '^\$([0-9A-F]{2}),X$') { $mode = 'zpx'; $value = [Convert]::ToInt32($Matches[1], 16) }
    elseif ($operand -match '^\$([0-9A-F]{2})$') { $mode = 'zp'; $value = [Convert]::ToInt32($Matches[1], 16) }
    elseif ($operand -match '^\$([0-9A-F]{4}),X$') { $mode = 'absx'; $value = [Convert]::ToInt32($Matches[1], 16) }
    elseif ($operand -match '^\$([0-9A-F]{4})$') { $mode = 'abs'; $value = [Convert]::ToInt32($Matches[1], 16) }
    else { $errors += "${line}: cannot parse operand '$operand'"; continue }

    $key = "$mnemonic $mode"
    if (-not $opcodes.ContainsKey($key)) { $errors += "${line}: '$key' is not in the opcode table"; continue }
    $size = switch ($mode) { 'imp' { 1 } 'acc' { 1 } 'abs' { 3 } 'absx' { 3 } default { 2 } }
    if ($bytes.Count -ne $size) { $errors += "${line}: $key takes $size bytes"; continue }
    if ($bytes[0] -ne $opcodes[$key]) { $errors += ('{0}: opcode should be {1:X2}' -f $line, $opcodes[$key]) }
    if ($mode -eq 'rel') {
        $offset = $value - ($address + 2)
        if ($offset -lt -128 -or $offset -gt 127) { $errors += "${line}: branch out of range" }
        elseif ($bytes[1] -ne ($offset -band 0xFF)) { $errors += ('{0}: offset should be {1:X2}' -f $line, ($offset -band 0xFF)) }
    } elseif ($size -eq 2 -and $bytes[1] -ne $value) {
        $errors += "${line}: operand byte does not match"
    } elseif ($size -eq 3 -and ($bytes[1] + 256 * $bytes[2]) -ne $value) {
        $errors += "${line}: operand bytes do not match"
    }
}

if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Error $_ -ErrorAction Continue }
    exit 1
}

$header = [byte[]](0x4E, 0x45, 0x53, 0x1A, 0x01, 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0)
[System.IO.File]::WriteAllBytes($output, [byte[]]($header + $prg))
Write-Output "wrote $output ($($header.Count + $prg.Count) bytes)"
