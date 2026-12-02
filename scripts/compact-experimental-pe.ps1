param(
    [Parameter(Mandatory = $true)]
    [string] $Executable,
    [Parameter(Mandatory = $true)]
    [string] $OutputFile,
    [switch] $NoStackCookie,
    [switch] $AllowWritableConstants
)

$ErrorActionPreference = 'Stop'
$source = (Get-Item -LiteralPath $Executable).FullName
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputFile)
if ($source -ieq $destination) {
    throw 'The experimental PE needs a separate output file.'
}

function Write-U32([byte[]] $buffer, [int] $offset, [uint32] $value) {
    [BitConverter]::GetBytes($value).CopyTo($buffer, $offset)
}

function Get-Sections([byte[]] $image, [int] $table, [int] $count) {
    for ($index = 0; $index -lt $count; $index++) {
        $header = $table + 40 * $index
        [pscustomobject]@{
            Header = $header
            Name = [Text.Encoding]::ASCII.GetString($image, $header, 8).TrimEnd([char]0)
            Size = [BitConverter]::ToUInt32($image, $header + 8)
            Rva = [BitConverter]::ToUInt32($image, $header + 12)
            RawSize = [BitConverter]::ToUInt32($image, $header + 16)
            Offset = [BitConverter]::ToUInt32($image, $header + 20)
        }
    }
}

function Get-ImportName([byte[]] $image, [int] $field, [long] $rva, [int] $hintSize, $readOnly, [long] $iatEnd) {
    if ($rva -lt $iatEnd -or $rva + $hintSize -ge $readOnly.Rva + $readOnly.Size) { return }
    $offset = [int]($readOnly.Offset + $rva - $readOnly.Rva)
    $start = $offset + $hintSize
    $limit = $readOnly.Offset + $readOnly.Size
    $nul = [Array]::IndexOf($image, [byte]0, $start, $limit - $start)
    if ($nul -le $start) { return }
    [pscustomobject]@{ Field = $field; Start = $rva; End = $rva + $nul - $offset + 1 }
}

function Get-ImportNames([byte[]] $image, [int] $directories, $readOnly, [int] $width) {
    $importRva = [BitConverter]::ToUInt32($image, $directories + 8)
    $importSize = [BitConverter]::ToUInt32($image, $directories + 12)
    $iat = [BitConverter]::ToUInt32($image, $directories + 96)
    $iatSize = [BitConverter]::ToUInt32($image, $directories + 100)
    $iatEnd = $iat + $iatSize
    if ($importSize -ne 60 -or $importRva -lt $readOnly.Rva -or $importRva + $importSize -gt $iat -or
        !$iatSize -or $iatSize % $width -or $iatEnd -gt $readOnly.Rva + $readOnly.Size) { return }

    # The hand-built descriptors share their IAT with the loader's lookup table.
    $bias = [long]$readOnly.Offset - $readOnly.Rva
    $names = [Collections.Generic.List[object]]::new()
    for ($dll = 0; $dll -lt 2; $dll++) {
        $descriptor = $bias + $importRva + 20 * $dll
        if ([BitConverter]::ToUInt64($image, $descriptor) -or
            [BitConverter]::ToUInt32($image, $descriptor + 8) -or
            [BitConverter]::ToUInt32($image, $descriptor + 16) -ne $iat) { return }
        $dllName = Get-ImportName $image ($descriptor + 12) ([BitConverter]::ToUInt32($image, $descriptor + 12)) 0 $readOnly $iatEnd
        if (!$dllName) { return }
        $names.Add($dllName)
        do {
            if ($iat -ge $iatEnd) { return }
            $slot = $bias + $iat
            $iat += $width
            $nameRva = if ($width -eq 8) { [BitConverter]::ToUInt64($image, $slot) } else { [BitConverter]::ToUInt32($image, $slot) }
            if (!$nameRva) { break }
            if ($nameRva -gt [int]::MaxValue) { return }
            $name = Get-ImportName $image $slot $nameRva 2 $readOnly $iatEnd
            if (!$name) { return }
            $names.Add($name)
        } while ($true)
    }
    $descriptor = $bias + $importRva + 40
    if ($iat -ne $iatEnd -or ($image[$descriptor..($descriptor + 19)] -ne 0)) { return }
    $names | Sort-Object Start
}

function Get-ImportTailLayout($names, [int] $first, $text, $readOnly, [int] $textSize) {
    $cut = $names[$first].Start
    if ($first -gt 0) {
        $cut = [Math]::Max($cut, ($names[0..($first - 1)].End | Measure-Object -Maximum).Maximum)
    }
    $size = $cut - $readOnly.Rva
    $rawSize = [int]([Math]::Ceiling($size / 512.0) * 512)
    [pscustomobject]@{
        Cut = $cut
        Size = $size
        RawSize = $rawSize
        FileSize = [Math]::Min($text.RawSize + $size, $rawSize + $textSize)
    }
}

function Move-ImportNameTail([byte[]] $image, [int] $optional, [int] $directories, [int] $headers, $sections, $readOnly) {
    $reloc = $directories + 40
    $relocRva = [BitConverter]::ToUInt32($image, $reloc)
    $relocSize = [BitConverter]::ToUInt32($image, $reloc + 4)
    $text = $sections[0]
    $table = $text.Header
    $headerEnd = $sections[-1].Header + 40
    $headerUsed = $headerEnd
    if (!$relocSize) { return 0 }
    if ($relocRva -lt $headers) {
        if ($relocRva -eq $headerEnd) {
            $headerUsed += $relocSize
        } elseif ($relocRva + $relocSize -gt $optional - 24) {
            return 0
        }
    } elseif ($relocRva -lt $text.Rva -or $relocRva + $relocSize -gt $text.Rva + $text.Size) {
        return 0
    }
    $width = if ([BitConverter]::ToUInt16($image, $optional) -eq 0x20b) { 8 } else { 4 }
    $names = @(Get-ImportNames $image $directories $readOnly $width)
    if ($names.Count -lt 2 -or $headerUsed -ge $headers -or ($image[$headerUsed..($headers - 1)] -ne 0)) { return 0 }

    $bias = [long]$readOnly.Offset - $readOnly.Rva
    $end = ($names.End | Measure-Object -Maximum).Maximum
    $limit = $readOnly.Rva + $readOnly.Size
    if ($end -gt $limit -or $limit - $end -gt 3 -or
        ($end -lt $limit -and ($image[($bias + $end)..($bias + $limit - 1)] -ne 0))) { return 0 }

    $minimumTable = $table
    $minimumDirectories = [BitConverter]::ToUInt32($image, $directories - 4)
    while ($minimumDirectories -gt 13 -and [BitConverter]::ToUInt64($image, $minimumTable - 8) -eq 0) {
        $minimumTable -= 8
        $minimumDirectories--
    }

    $first = $names.Count - 1
    $capacity = $headers - $headerUsed + $table - $minimumTable
    for (; $first -gt 0; $first--) {
        $start = $names[$first].Start
        # Preserve the Hint/Name word alignment, including a shared preceding terminator.
        if ($end - $start + ($start -band 1) -gt $capacity) { break }
    }
    $first++
    if ($first -ge $names.Count) { return 0 }
    $start = $names[$first].Start
    $layout = Get-ImportTailLayout $names $first $text $readOnly $text.Size

    # If .text has padding left after relocations, it can hold the names just
    # before the header batch, including the entire name table if it fits.
    $codeFirst = $first
    $candidateEnd = 0
    for ($index = $first - 1; $index -ge 0; $index--) {
        $candidateStart = $names[$index].Start
        $candidateEnd = [Math]::Max($candidateEnd, $names[$index].End)
        $candidateOffset = $text.Size + (($candidateStart -bxor $text.Size) -band 1)
        $candidateSize = $candidateOffset + $candidateEnd - $candidateStart
        if ($candidateSize -gt $text.RawSize) { break }
        $candidate = Get-ImportTailLayout $names $index $text $readOnly $candidateSize
        if ($candidate.FileSize -lt $layout.FileSize) {
            $layout = $candidate
            $codeFirst = $index
            $codeEnd = $candidateEnd
            $codeOffset = $candidateOffset
            $codeSize = $candidateSize
        }
    }
    if ($layout.FileSize -ge [Math]::Min($text.RawSize + $readOnly.Size, $readOnly.RawSize + $text.Size)) { return 0 }

    $covered = $names[$codeFirst].Start
    foreach ($name in $names[$codeFirst..($names.Count - 1)]) {
        if ($name.Start -gt $covered -and ($image[($bias + $covered)..($bias + $name.Start - 1)] -ne 0)) { return 0 }
        $covered = [Math]::Max($covered, $name.End)
    }
    for ($entry = $directories; $entry -lt $minimumTable; $entry += 8) {
        $rva = [BitConverter]::ToUInt32($image, $entry)
        $length = [BitConverter]::ToUInt32($image, $entry + 4)
        if ($length -and $rva -lt $limit -and $rva + $length -gt $layout.Cut) { return 0 }
    }
    $relocOffset = if ($relocRva -lt $headers) { $relocRva } else { $text.Offset + $relocRva - $text.Rva }
    for ($block = $relocOffset; $block -lt $relocOffset + $relocSize; $block += $blockSize) {
        $page = [BitConverter]::ToUInt32($image, $block)
        $blockSize = [BitConverter]::ToUInt32($image, $block + 4)
        if ($blockSize -lt 8 -or $blockSize % 4 -or $block + $blockSize -gt $relocOffset + $relocSize) { return 0 }
        for ($index = $block + 8; $index -lt $block + $blockSize; $index += 2) {
            $fixup = [BitConverter]::ToUInt16($image, $index)
            $rva = $page + ($fixup -band 0xfff)
            if (($fixup -shr 12) -and $rva + $width -gt $layout.Cut -and $rva -lt $limit) { return 0 }
        }
    }

    $shift = 0
    $target = $headerUsed + ($start -band 1)
    while ($target + $end - $start -gt $headers) {
        $shift += 8
        $target -= 8
    }
    if ($shift) {
        [Array]::Copy($image, $table, $image, $table - $shift, $headerUsed - $table)
        [Array]::Clear($image, $headerUsed - $shift, $headers - $headerUsed + $shift)
        foreach ($section in $sections) { $section.Header -= $shift }
        $optionalSize = [BitConverter]::ToUInt16($image, $optional - 4)
        [BitConverter]::GetBytes([uint16]($optionalSize - $shift)).CopyTo($image, $optional - 4)
        $count = [BitConverter]::ToUInt32($image, $directories - 4)
        Write-U32 $image ($directories - 4) ($count - $shift / 8)
        if ($relocRva -eq $headerEnd) { Write-U32 $image $reloc ($relocRva - $shift) }
    }
    [Array]::Copy($image, $bias + $start, $image, $target, $end - $start)
    foreach ($name in $names[$first..($names.Count - 1)]) {
        Write-U32 $image $name.Field ($target + $name.Start - $start)
    }
    if ($codeFirst -lt $first) {
        $codeStart = $names[$codeFirst].Start
        [Array]::Copy($image, $bias + $codeStart, $image, $text.Offset + $codeOffset, $codeEnd - $codeStart)
        foreach ($name in $names[$codeFirst..($first - 1)]) {
            Write-U32 $image $name.Field ($text.Rva + $codeOffset + $name.Start - $codeStart)
        }
        $text.Size = $codeSize
    }
    [Array]::Clear($image, $bias + $layout.Cut, $readOnly.RawSize - $layout.Size)
    $saved = $readOnly.RawSize - $layout.RawSize
    $readOnly.Size = $layout.Size
    $readOnly.RawSize = $layout.RawSize
    $saved
}

function Move-XpImportDescriptors([byte[]] $image, [int] $optional, [int] $directories, [int] $headers, $text, $readOnly) {
    $start = $readOnly.Rva
    $end = $start + $readOnly.Size
    $import = $directories + 8
    $iat = $directories + 96
    $iatRva = [BitConverter]::ToUInt32($image, $iat)
    $iatSize = [BitConverter]::ToUInt32($image, $iat + 4)
    $descriptorSize = 20
    $liveSize = 2 * $descriptorSize
    $fullSize = $liveSize + $descriptorSize
    $offset = $readOnly.Offset
    if ([BitConverter]::ToUInt32($image, $import) -ne $start -or
        [BitConverter]::ToUInt32($image, $import + 4) -ne $fullSize -or
        $iatRva -lt $start + $fullSize -or !$iatSize -or $iatSize % 4 -or $iatRva + $iatSize -gt $end -or
        ($image[($offset + $liveSize)..($offset + $fullSize - 1)] -ne 0)) { return 0 }
    if ($text.RawSize + $readOnly.Size -ge $readOnly.RawSize + $text.Size) { return 0 }

    # Only the import and IAT directories may refer to data that will slide within .rdata.
    for ($index = 0; $index -lt 13; $index++) {
        if ($index -in 1, 12) { continue }
        $field = $directories + 8 * $index
        $rva = [BitConverter]::ToUInt32($image, $field)
        $size = [BitConverter]::ToUInt32($image, $field + 4)
        if ($size -and $rva -lt $end -and $rva + $size -gt $start) { return 0 }
    }

    $fields = [Collections.Generic.List[int]]::new()
    for ($index = 0; $index -lt $liveSize; $index += $descriptorSize) {
        $descriptor = $offset + $index
        if ([BitConverter]::ToUInt64($image, $descriptor) -or [BitConverter]::ToUInt32($image, $descriptor + 8)) { return 0 }
        $fields.Add($descriptor + 12)
        $fields.Add($descriptor + 16)
    }
    $iatOffset = $offset + $iatRva - $start
    for ($field = $iatOffset; $field -lt $iatOffset + $iatSize; $field += 4) { $fields.Add($field) }
    $fixups = [Collections.Generic.List[int]]::new()
    $reloc = $directories + 40
    $relocRva = [BitConverter]::ToUInt32($image, $reloc)
    $relocSize = [BitConverter]::ToUInt32($image, $reloc + 4)
    if ($relocRva -lt $headers -and $relocRva + $relocSize -le $headers) {
        $relocOffset = $relocRva
    } elseif ($relocRva -ge $text.Rva -and $relocRva + $relocSize -le $text.Rva + $text.Size) {
        $relocOffset = $text.Offset + $relocRva - $text.Rva
    } else {
        return 0
    }
    for ($block = $relocOffset; $block -lt $relocOffset + $relocSize; $block += $blockSize) {
        $page = [BitConverter]::ToUInt32($image, $block)
        $blockSize = [BitConverter]::ToUInt32($image, $block + 4)
        if ($blockSize -lt 8 -or $blockSize % 4 -or $block + $blockSize -gt $relocOffset + $relocSize) { return 0 }
        for ($index = $block + 8; $index -lt $block + $blockSize; $index += 2) {
            $fixup = [BitConverter]::ToUInt16($image, $index)
            if (!($fixup -shr 12)) { continue }
            $rva = $page + ($fixup -band 0xfff)
            if (($fixup -shr 12) -ne 3 -or $rva -lt $text.Rva -or $rva + 4 -gt $text.Rva + $text.Size) { return 0 }
            $fixups.Add($text.Offset + $rva - $text.Rva)
        }
    }

    $base = [BitConverter]::ToUInt32($image, $optional + 28)
    $updates = @{}
    foreach ($field in ($fields.ToArray() + $fixups.ToArray())) {
        $value = [BitConverter]::ToUInt32($image, $field)
        $rva = if ($field -lt $offset) { [long]$value - $base } else { $value }
        if ($rva -lt $start -or $rva -ge $end) { continue }
        if ($rva -lt $start + $fullSize) { return 0 }
        $updates[$field] = $value - $fullSize
    }

    foreach ($field in $updates.Keys) { Write-U32 $image $field $updates[$field] }
    $descriptors = $image[$offset..($offset + $liveSize - 1)]
    $length = $readOnly.Size - $fullSize
    [Array]::Copy($image, $offset + $fullSize, $image, $offset, $length)
    # After all names move out of .rdata, the final IAT terminator can also
    # be the first descriptor's zero OriginalFirstThunk.
    if ($iatSize -ge 4 -and $length -ge 4 -and
        $start + $length -eq $iatRva - $fullSize + $iatSize -and
        ![BitConverter]::ToUInt32($image, $offset + $length - 4)) {
        $length -= 4
    }
    [Array]::Copy($descriptors, 0, $image, $offset + $length, $liveSize)
    # The loader zero-fills the null descriptor and trailing zero bytes in the last thunk RVA.
    $size = $length + $liveSize
    while ($size -gt $length -and !$image[$offset + $size - 1]) { $size-- }
    [Array]::Clear($image, $offset + $size, $readOnly.RawSize - $size)
    Write-U32 $image $import ($start + $length)
    Write-U32 $image $iat ($iatRva - $fullSize)
    $rawSize = [int]([Math]::Ceiling($size / 512.0) * 512)
    $saved = $readOnly.RawSize - $rawSize
    $readOnly.Size = $size
    $readOnly.RawSize = $rawSize
    $saved
}

function Move-XpPeHeader([byte[]] $image, [int] $pe, [int] $headers, $text, $data) {
    $optional = $pe + 24
    $directories = $optional + 96
    $headerEnd = $data.Header + 40
    $dataOffset = [BitConverter]::ToUInt32($image, $data.Header + 20)
    $bias = [long]$dataOffset - $data.Rva
    $iat = [BitConverter]::ToUInt32($image, $directories + 96)
    $iatSize = [BitConverter]::ToUInt32($image, $directories + 100)
    $import = [BitConverter]::ToUInt32($image, $directories + 8)
    $reloc = [BitConverter]::ToUInt32($image, $directories + 40)
    $relocSize = [BitConverter]::ToUInt32($image, $directories + 44)
    $descriptor = $bias + $import
    $tail = $bias + $iat + $iatSize
    if ([BitConverter]::ToUInt16($image, $optional) -ne 0x10b -or
        [BitConverter]::ToUInt32($image, $optional + 32) -ne 4096 -or $text.Rva -ne 4096 -or
        $text.Header -ge $data.Header -or $dataOffset + $data.Size -ne $image.Length -or
        $iat -lt $data.Rva -or $iatSize -lt 8 -or $iatSize % 4 -or $tail -ne $descriptor + 4 -or
        !$relocSize -or $reloc + $relocSize -gt $pe -or
        [BitConverter]::ToUInt32($image, $directories + 12) -ne 60 -or
        $image.Length -le $tail -or $image.Length -gt $descriptor + 40) { return }

    # Only these three data directories have addresses in this XP image.
    $directoryCount = [BitConverter]::ToUInt32($image, $directories - 4)
    for ($index = 0; $index -lt $directoryCount; $index++) {
        if ($index -notin 1, 5, 12 -and [BitConverter]::ToUInt64($image, $directories + 8 * $index)) { return }
    }

    # e_lfanew overlaps BaseOfData at PE offset 12 or BaseOfCode at offset 16.
    # Both fields are informational. The RVA layout stays unchanged.
    $newPe = 12
    # Page-aligned images zero-fill the rest of the header page. The two live
    # descriptors occupy disk bytes, and the null one begins at SizeOfHeaders.
    $newDescriptor = $headers - 40
    $fields = @(($descriptor + 12), ($descriptor + 32))
    for ($slot = $bias + $iat; $slot -lt $tail; $slot += 4) { $fields += $slot }
    $names = @(foreach ($field in $fields) {
        $rva = [BitConverter]::ToUInt32($image, $field)
        if (!$rva -or ($rva -ge $text.Rva -and $rva -lt $text.Rva + $text.Size)) { continue }
        if ($rva -lt $headerEnd -or $rva -ge $headers) { return }
        $string = $rva + 2 * [int]($field -lt $descriptor)
        if ($string -ge $headers) { return }
        $end = [Array]::IndexOf($image, [byte]0, $string, $headers - $string)
        if ($end -le $string) { return }
        [pscustomobject]@{ Field = $field; Start = $rva; End = $end + 1 }
    }) | Sort-Object Start
    if (!$names) { return }

    # Keep overlapping name hints intact. A small prefix can move to the
    # bytes freed by the descriptors if the rest fits after the new headers.
    $first = $names[0].Start
    $last = ($names.End | Measure-Object -Maximum).Maximum
    $nameStart = $headerEnd - ($pe - $newPe) + $relocSize
    if ($nameStart -ge $newDescriptor) { return }
    $dosName = $null
    if ($nameStart + ($first -band 1) + $last - $first -gt $newDescriptor -and $names.Count -gt 1) {
        $name = $names[0]
        $next = $names[1].Start
        if ($name.Field -lt $descriptor -and $name.End - $name.Start -le 14 -and
            $nameStart + 4 + ($next -band 1) + $last - $next -le $newDescriptor) {
            # At offset 16, the DOS prefix after MZ can hold a short Hint/Name record.
            $newPe = 16
            $nameStart += 4
            $dosName = $name
            $names = $names[1..($names.Count - 1)]
            $first = $next
        }
    }
    $shift = $pe - $newPe
    $newReloc = $nameStart - $relocSize
    $split = $first
    $prefixEnd = $first
    foreach ($name in $names) {
        $split = $name.Start
        if ($nameStart + ($split -band 1) + $last - $split -le $newDescriptor) { break }
        $prefixEnd = [Math]::Max($prefixEnd, $name.End)
    }
    $headerTarget = $nameStart + ($split -band 1)
    if ($headerTarget + $last - $split -gt $newDescriptor) { return }
    $length = $tail + $prefixEnd - $first
    if ($length -ge $image.Length) { return }

    [byte[]] $candidate = [byte[]]::new($length)
    [Array]::Copy($image, $headers, $candidate, $headers, $tail - $headers)
    [Array]::Copy($image, $pe, $candidate, $newPe, $headerEnd - $pe)
    [Array]::Copy($image, $reloc, $candidate, $newReloc, $relocSize)
    [Array]::Copy($image, $descriptor, $candidate, $newDescriptor, $image.Length - $descriptor)
    [Array]::Copy($image, $split, $candidate, $headerTarget, $last - $split)
    [Array]::Copy($image, $first, $candidate, $tail, $prefixEnd - $first)
    if ($dosName) {
        [Array]::Copy($image, $dosName.Start + 2, $candidate, 4, $dosName.End - $dosName.Start - 2)
        Write-U32 $candidate $dosName.Field 2
    }
    foreach ($name in $names) {
        $field = if ($name.Field -ge $descriptor) { $newDescriptor + $name.Field - $descriptor } else { $name.Field }
        $rva = if ($name.Start -lt $split) { $tail - $bias + $name.Start - $first } else { $headerTarget + $name.Start - $split }
        Write-U32 $candidate $field $rva
    }
    $candidate[0] = 0x4d
    $candidate[1] = 0x5a
    if ($length -eq $tail) {
        # The writable section's virtual extent covers the final IAT zeros,
        # including the high bytes of the last name RVA and the null thunk.
        while ($length -gt $tail - 8 -and !$candidate[$length - 1]) { $length-- }
        if ($length -lt $candidate.Length) { [Array]::Resize([ref]$candidate, $length) }
    }
    Write-U32 $candidate 0x3c $newPe
    Write-U32 $candidate ($directories + 8 - $shift) $newDescriptor
    Write-U32 $candidate ($directories + 40 - $shift) $newReloc
    Write-U32 $candidate ($data.Header + 16 - $shift) ($length - $dataOffset)
    Write-U32 $candidate ($optional + 8 - $shift) ($length - $dataOffset)
    ,$candidate
}

$temporary = "$destination.$([Guid]::NewGuid().ToString('N')).tmp"
try {
    [IO.File]::Copy($source, $temporary)
    & (Join-Path $PSScriptRoot 'compact-pe.ps1') -Executable $temporary -AllowResourceGrowth `
        -AllowWritableConstants:$AllowWritableConstants | Out-Null
    [byte[]] $image = [IO.File]::ReadAllBytes($temporary)
    $pe = 64
    $optional = $pe + 24
    $table = $optional + [BitConverter]::ToUInt16($image, $pe + 20)
    $directories = $table - 16 * 8
    $headers = [BitConverter]::ToUInt32($image, $optional + 60)
    $sectionCount = [BitConverter]::ToUInt16($image, $pe + 6)
    if ($sectionCount -ne 3 -or $headers -ne 512 -or
        [BitConverter]::ToUInt32($image, $directories - 4) -ne 16 -or
        [BitConverter]::ToUInt32($image, $optional + 36) -ne 512 -or $table + 40 * $sectionCount -gt $headers) {
        throw 'Expected a compact three-section experimental PE.'
    }

    $sections = @(Get-Sections $image $table $sectionCount)
    if (($sections.Name -join ',') -cnotin '.text,.rdata,.data', '.text,.data,.rsrc') {
        throw 'Unexpected sections in the compact experimental PE.'
    }
    $text = $sections[0]
    $data = $sections | Where-Object Name -ceq '.data'
    $readOnly = $sections | Where-Object Name -cin '.rdata', '.rsrc'
    if ($data.RawSize -or !$text.Size -or $text.Size -gt $text.RawSize -or
        !$readOnly.Size -or $readOnly.Size -gt $readOnly.RawSize -or
        $text.Offset -ne $headers -or $readOnly.Offset -ne $text.Offset + $text.RawSize -or
        $readOnly.Offset + $readOnly.RawSize -ne $image.Length) {
        throw 'Unexpected on-disk layout in the compact experimental PE.'
    }
    # Cookie-enabled images address preceding text relative to FirstThunk.
    $isPE32 = [BitConverter]::ToUInt16($image, $optional) -eq 0x10b
    $config = [BitConverter]::ToUInt32($image, $directories + 80)
    $iat = [BitConverter]::ToUInt32($image, $directories + 96)
    $cookieField = if ($isPE32) { 60 } else { 88 }
    $pointerSize = if ($isPE32) { 4 } else { 8 }
    if ($iat -ge $readOnly.Rva + $readOnly.Size -or
        (!$NoStackCookie -and ($config -lt $readOnly.Rva -or
            $config + $cookieField + $pointerSize -gt $readOnly.Rva + $readOnly.Size -or
            $iat - $pointerSize -lt $readOnly.Rva))) {
        throw 'Missing the experimental load config or IAT.'
    }
    if (!$NoStackCookie) {
        $cookieOffset = $readOnly.Offset + $config - $readOnly.Rva + $cookieField
        if ($isPE32) {
            $cookie = [BitConverter]::ToUInt32($image, $cookieOffset)
            $imageBase = [BitConverter]::ToUInt32($image, $optional + 28)
        } else {
            $cookie = [BitConverter]::ToUInt64($image, $cookieOffset)
            $imageBase = [BitConverter]::ToUInt64($image, $optional + 24)
        }
        if ($cookie -ne $imageBase + $iat - $pointerSize) {
            throw 'Expected the experimental stack cookie immediately before the IAT.'
        }
    }

    $writableExtent = 0
    if ($isPE32 -and $NoStackCookie -and $AllowWritableConstants -and $readOnly.Name -ceq '.rdata' -and
        $data.Header -gt $readOnly.Header -and $data.Size -gt 0 -and $data.Offset -eq 0 -and
        [BitConverter]::ToUInt32($image, $readOnly.Header + 36) -eq [uint32]3221225536 -and
        [BitConverter]::ToUInt32($image, $data.Header + 36) -eq [uint32]3221225536) {
        $sectionAlignment = [BitConverter]::ToUInt32($image, $optional + 32)
        if ($data.Rva - $readOnly.Rva -eq [Math]::Ceiling($readOnly.Size / $sectionAlignment) * $sectionAlignment) {
            # The same RW mapping can zero-fill the old .data pages without moving their RVAs.
            # Keep the on-disk extent separate so import-name packing still sees the real tail.
            $writableExtent = $data.Rva + $data.Size - $readOnly.Rva
            [Array]::Clear($image, $data.Header, 40)
            $sectionCount--
            [BitConverter]::GetBytes([uint16]$sectionCount).CopyTo($image, $pe + 6)
        }
    }
    $sectionTableSize = 40 * $sectionCount

    # Moving the relocations can free space for import names even when it saves
    # no bytes by itself. Score each placement after packing the import names.
    $reloc = $directories + 5 * 8
    $relocRva = [BitConverter]::ToUInt32($image, $reloc)
    $relocSize = [BitConverter]::ToUInt32($image, $reloc + 4)
    $copyStart = [int]([Math]::Ceiling($text.Size / 4.0) * 4)
    $codeEnd = $copyStart + $relocSize
    $dosReserved = 28
    $dosStubStart = 48
    $placements = @('keep')
    if ($relocSize -and $relocRva -gt $readOnly.Rva -and
        $relocRva + $relocSize -eq $readOnly.Rva + $readOnly.Size) {
        $readOnlyEnd = $relocRva - $readOnly.Rva
        $readOnlyRawSize = [int]([Math]::Ceiling($readOnlyEnd / 512.0) * 512)
        if ($codeEnd -le $text.RawSize) {
            $placements += 'code'
        }
        # The XP stub has no DOS relocations and starts at 0x30. Its reserved
        # header words can hold PE relocations without changing the DOS code.
        if ($writableExtent -and $relocSize -le $dosStubStart - $dosReserved -and
            [BitConverter]::ToUInt16($image, 6) -eq 0 -and
            [BitConverter]::ToUInt16($image, 8) -eq $dosStubStart / 16 -and
            !($image[$dosReserved..($dosStubStart - 1)] -ne 0)) {
            $placements += 'dos'
        }

        $directoryCount = 16
        $newTable = $table
        # Drop only as many empty trailing directories as needed. Keep the IAT directory.
        while ($newTable + $sectionTableSize + $relocSize -gt $headers -and $directoryCount -gt 13 -and
            [BitConverter]::ToUInt64($image, $newTable - 8) -eq 0) {
            $newTable -= 8
            $directoryCount--
        }
        if ($newTable + $sectionTableSize + $relocSize -le $headers) {
            $placements += 'headers'
        }

        if ($placements.Count -gt 1) {
            for ($index = 0; $index -lt 16; $index++) {
                if ($index -eq 5) { continue }
                $start = [BitConverter]::ToUInt32($image, $directories + 8 * $index)
                $size = [BitConverter]::ToUInt32($image, $directories + 8 * $index + 4)
                if ($size -and $start -lt $relocRva + $relocSize -and $start + $size -gt $relocRva) {
                    throw 'Another data directory overlaps the base relocation table.'
                }
            }
        }
    }

    $original = $image
    $bestSize = [int]::MaxValue
    foreach ($placement in $placements) {
        [byte[]] $image = $original.Clone()
        $sections = @(Get-Sections $image $table $sectionCount)
        $text = $sections[0]
        $readOnly = $sections | Where-Object Name -cin '.rdata', '.rsrc'
        $initialized = [BitConverter]::ToUInt32($image, $optional + 8)
        if ($placement -cne 'keep') {
            $sourceOffset = $readOnly.Offset + $readOnlyEnd
            if ($placement -ceq 'headers') {
                $headerEnd = $newTable + $sectionTableSize
                [Array]::Copy($image, $table, $image, $newTable, $sectionTableSize)
                [Array]::Clear($image, $headerEnd, $headers - $headerEnd)
                foreach ($section in $sections) {
                    $section.Header -= $table - $newTable
                }
                [BitConverter]::GetBytes([uint16]($newTable - $optional)).CopyTo($image, $pe + 20)
                Write-U32 $image ($directories - 4) $directoryCount
                $destinationOffset = $destinationRva = $headerEnd
            } elseif ($placement -ceq 'dos') {
                $destinationOffset = $destinationRva = $dosReserved
            } else {
                $destinationOffset = $text.Offset + $copyStart
                $destinationRva = $text.Rva + $copyStart
                $text.Size = $codeEnd
            }
            [Array]::Copy($image, $sourceOffset, $image, $destinationOffset, $relocSize)
            [Array]::Clear($image, $sourceOffset, $readOnly.RawSize - $readOnlyEnd)
            Write-U32 $image $reloc $destinationRva
            $readOnly.Size = $readOnlyEnd
            $initialized -= $readOnly.RawSize - $readOnlyRawSize
            $readOnly.RawSize = $readOnlyRawSize
        }

        if ($readOnly.Name -ceq '.rdata') {
            $initialized -= Move-ImportNameTail $image $optional $directories $headers $sections $readOnly
        }
        if ($writableExtent -and $placement -cne 'keep') {
            $initialized -= Move-XpImportDescriptors $image $optional $directories $headers $text $readOnly
        }
        $size = [Math]::Min($text.RawSize + $readOnly.Size, $readOnly.RawSize + $text.Size)
        if ($size -lt $bestSize) {
            $bestSize = $size
            $bestImage = $image
            $bestText = $text
            $bestReadOnly = $readOnly
            $bestInitialized = $initialized
        }
    }
    $image = $bestImage
    $text = $bestText
    $readOnly = $bestReadOnly
    $initialized = $bestInitialized

    # Keep the RVAs and permissions. Put the section with more padding last so only
    # its raw size may end between file-alignment boundaries.
    $first, $last = @($text, $readOnly) | Sort-Object { $_.RawSize - $_.Size }, Offset
    $padding = $last.RawSize - $last.Size
    $lastOffset = $headers + $first.RawSize
    [byte[]] $output = [byte[]]::new($lastOffset + $last.Size)
    [Array]::Copy($image, $output, $headers)
    [Array]::Copy($image, $first.Offset, $output, $headers, $first.RawSize)
    [Array]::Copy($image, $last.Offset, $output, $lastOffset, $last.Size)
    Write-U32 $output ($first.Header + 20) $headers
    Write-U32 $output ($last.Header + 20) $lastOffset
    Write-U32 $output ($first.Header + 16) $first.RawSize
    Write-U32 $output ($last.Header + 16) $last.Size
    Write-U32 $output ($text.Header + 8) $text.Size
    Write-U32 $output ($readOnly.Header + 8) ([Math]::Max($readOnly.Size, $writableExtent))
    if ($last.Name -ceq '.text') {
        Write-U32 $output ($optional + 4) ($text.RawSize - $padding)
    } else {
        $initialized -= $padding
    }
    Write-U32 $output ($optional + 8) $initialized
    if ($writableExtent -and $last.Name -ceq '.rdata') {
        $candidate = Move-XpPeHeader $output $pe $headers $text $readOnly
        if ($candidate) { $output = $candidate }
    }
    [IO.File]::WriteAllBytes($temporary, $output)
    if ([IO.File]::Exists($destination)) {
        [IO.File]::Replace($temporary, $destination, [NullString]::Value)
    } else {
        [IO.File]::Move($temporary, $destination)
    }
    Write-Output ("{0} {1} -> {2} bytes" -f [IO.Path]::GetFileName($destination), $image.Length, $output.Length)
} finally {
    [IO.File]::Delete($temporary)
}
