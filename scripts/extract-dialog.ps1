param(
    [Parameter(Mandatory = $true)]
    [string] $Resource,
    [Parameter(Mandatory = $true)]
    [string] $OutputFile,
    [switch] $EncodeWords,
    [switch] $PackControlStyles
)

$ErrorActionPreference = 'Stop'
[byte[]] $bytes = [IO.File]::ReadAllBytes($Resource)
# RC emits one empty 32-byte record before the dialog record.
if ($bytes.Length -lt 64 -or [BitConverter]::ToUInt32($bytes, 0) -ne 0 -or
    [BitConverter]::ToUInt32($bytes, 4) -ne 32) {
    throw 'Expected the empty header of a Win32 .res file.'
}

$size = [BitConverter]::ToUInt32($bytes, 32)
$start = 32 + [BitConverter]::ToUInt32($bytes, 36)
$end = $start + $size
if ($size -lt 18 -or $size % 2 -or $start -ne 64 -or $end -gt $bytes.Length -or $bytes.Length - $end -gt 3 -or
    [BitConverter]::ToUInt16($bytes, 40) -ne 0xffff -or [BitConverter]::ToUInt16($bytes, 42) -ne 5 -or
    [BitConverter]::ToUInt16($bytes, 44) -ne 0xffff) {
    throw 'Expected one dialog with a numeric resource ID.'
}

if (!$EncodeWords) {
    if ($PackControlStyles) {
        throw 'Control styles require word encoding.'
    }
    # Strip the resource record without changing the template's layout or strings.
    [byte[]] $template = [byte[]]::new($size)
    [Array]::Copy($bytes, $start, $template, 0, $size)
    [IO.File]::WriteAllBytes($OutputFile, $template)
    return
}

$labels = [ordered]@{ '.Ltitle' = 'PicoClicker'; '.Lstart' = 'Start' }
$templateText = [Text.Encoding]::Unicode.GetString($bytes, $start, $size)
$terminators = [Collections.Generic.HashSet[int]]::new()
foreach ($literal in $labels.Values) {
    $position = $templateText.IndexOf($literal + [char]0, [StringComparison]::Ordinal)
    if ($position -ge 0) {
        # Keep the NUL byte of each shared ANSI string in the encoded stream.
        [void]$terminators.Add($start + 2 * ($position + $literal.Length))
    }
}

# XP also reserves 248 for three zero words. Shared string terminators stay literal.
$firstEscape = if ($PackControlStyles) { 248 } else { 253 }
$encoded = [Collections.Generic.List[byte]]::new()
$literalPositions = [Collections.Generic.List[int]]::new()
$literals = [Collections.Generic.HashSet[int]]::new()
$tokens = 0
$wordsStart = $start
$wordsEnd = $end
if ($PackControlStyles) {
    # XP copies the leading style DWORD and leaves the extended style and
    # trailing zero words untouched in the zero-initialized output buffer.
    if ([BitConverter]::ToUInt32($bytes, $start + 4) -ne 0) {
        throw 'The compact XP dialog requires a zero extended style.'
    }
    $encoded.AddRange([byte[]]$bytes[$start..($start + 3)])
    $wordsStart += 8
    while ($wordsEnd -gt $wordsStart -and !$terminators.Contains($wordsEnd - 2) -and
        [BitConverter]::ToUInt16($bytes, $wordsEnd - 2) -eq 0) {
        $wordsEnd -= 2
    }
}
for ($offset = $wordsStart; $offset -lt $wordsEnd; $offset += 2) {
    $tokens++
    $word = [BitConverter]::ToUInt16($bytes, $offset)
    if ($PackControlStyles -and $word -in 0x5000, 0x5081, 0x5002, 0x5003 -and
        $offset + 4 -lt $wordsEnd -and [BitConverter]::ToUInt32($bytes, $offset + 2) -eq 0 -and
        !$terminators.Contains($offset + 2) -and !$terminators.Contains($offset + 4)) {
        # Use the otherwise idle style slot for the Tab-stop interval edit.
        $encoded.Add(249 + ($word -band 3))
        $offset += 4
    } elseif ($PackControlStyles -and $word -eq 0 -and $offset + 4 -lt $wordsEnd -and
        [BitConverter]::ToUInt32($bytes, $offset + 2) -eq 0 -and
        !$terminators.Contains($offset) -and !$terminators.Contains($offset + 2) -and
        !$terminators.Contains($offset + 4)) {
        $encoded.Add(248)
        $offset += 4
    } elseif ($word -eq 0 -and $offset + 2 -lt $wordsEnd -and [BitConverter]::ToUInt16($bytes, $offset + 2) -eq 0 -and
        !$terminators.Contains($offset) -and !$terminators.Contains($offset + 2)) {
        $encoded.Add(253)
        $offset += 2
    } elseif ($word -eq 0xffff) {
        $encoded.Add(255)
    } elseif ($word -ge $firstEscape) {
        $literalPositions.Add($encoded.Count)
        [void]$literals.Add($word)
        $encoded.Add(254)
        $encoded.Add($bytes[$offset])
        $encoded.Add($bytes[$offset + 1])
    } else {
        $encoded.Add($bytes[$offset])
    }
}

$dialogLiteral = -1
if ($PackControlStyles -and $literals.Count -eq 1) {
    # One uncommon word can live in the decoder immediate instead of the stream.
    # Keep the generic literal escape when a changed RC template needs more words.
    $dialogLiteral = @($literals)[0]
    for ($index = $literalPositions.Count - 1; $index -ge 0; $index--) {
        $encoded.RemoveRange($literalPositions[$index] + 1, 2)
    }
}
$assembly = [Collections.Generic.List[string]]::new()
$assembly.Add(".set .Ldialog_words, $($size / 2)")
$assembly.Add(".set .Ldialog_literal, $dialogLiteral")
# XP counts tokens, so multiword tokens need no extra runtime decrements.
$decodeCount = if ($PackControlStyles) { $tokens } else { ($wordsEnd - $wordsStart) / 2 }
$assembly.Add(".set .Ldecode_count, $decodeCount")
# Use real labels so the assembler can resolve differences within the stream.
# Emit a copy if the encoded template has no exact NUL-terminated ANSI match.
$encoding = [Text.Encoding]::GetEncoding(28591).GetString($encoded.ToArray())
$positions = @{}
$copies = [Collections.Generic.List[string]]::new()
foreach ($entry in $labels.GetEnumerator()) {
    $literal = $entry.Value
    $position = $encoding.IndexOf($literal + [char]0, [StringComparison]::Ordinal)
    if ($position -ge 0) {
        $positions[$position] = $entry.Key
    } else {
        $copies.Add(('{0}: .asciz "{1}"' -f $entry.Key, $literal))
    }
}
$offset = 0
foreach ($position in (@($positions.Keys) + $encoded.Count | Sort-Object)) {
    while ($offset -lt $position) {
        $count = [Math]::Min(16, $position - $offset)
        $assembly.Add('.byte ' + ($encoded.GetRange($offset, $count) -join ', '))
        $offset += $count
    }
    if ($offset -lt $encoded.Count) {
        $assembly.Add($positions[$position] + ':')
    }
}
$assembly.AddRange($copies)
[IO.File]::WriteAllLines($OutputFile, $assembly, [Text.Encoding]::ASCII)
