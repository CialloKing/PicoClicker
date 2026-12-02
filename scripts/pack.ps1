param(
    [string] $VerificationReport,
    [switch] $IncludeExperimental,
    [switch] $IncludeLegacy
)

$ErrorActionPreference = 'Stop'
function Get-HexField([string] $dump, [string] $field) {
    if ($dump -notmatch "(?m)^\s*${field}: 0x([0-9A-F]+)\s*$") {
        throw "Missing PE field $field"
    }
    [Convert]::ToUInt64($Matches[1], 16)
}

$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$reader = (Get-Command llvm-readobj -CommandType Application).Source
$machines = @{
    x86 = 'IMAGE_FILE_MACHINE_I386'
    x64 = 'IMAGE_FILE_MACHINE_AMD64'
}
$targets = @(
    @{ Name = 'x86'; Suffix = ''; MaxSize = 9KB }
    @{ Name = 'x64'; Suffix = ''; MaxSize = 13KB }
    @{ Name = 'x86'; Suffix = '-Lite'; MaxSize = 6KB }
    @{ Name = 'x64'; Suffix = '-Lite'; MaxSize = 7.5KB }
)
if ($IncludeExperimental) {
    $targets += @(
        @{ Name = 'x86'; Suffix = '-Experimental'; MaxSize = 6KB }
        @{ Name = 'x64'; Suffix = '-Experimental'; MaxSize = 7.5KB }
    )
}
$requiredFields = @(
    'IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE'
    'IMAGE_DLL_CHARACTERISTICS_NX_COMPAT'
    'IMAGE_DLL_CHARACTERISTICS_GUARD_CF'
    'CF_INSTRUMENTED'
    'CF_FUNCTION_TABLE_PRESENT'
    'SecurityCookie: 0x[1-9A-F]'
    'BaseRelocationTableSize: 0x[1-9A-F]'
)

$staging = [IO.Directory]::CreateDirectory((Join-Path ([IO.Path]::GetTempPath()) "PicoClicker-pack-$([Guid]::NewGuid().ToString('N'))"))
try {
    $builds = foreach ($target in $targets) {
        $folder = Join-Path $root "build/release-$($target.Name)"
        $inputFile = Join-Path $folder "PicoClicker$($target.Suffix).exe"
        $experimental = $target.Suffix -eq '-Experimental'
        $metadata = @(Get-Content -LiteralPath (Join-Path $folder 'release-info.txt'))
        if ($metadata.Count -ne 2 -or $metadata[0] -notmatch '^\d+\.\d+\.\d+$' -or !$metadata[1]) {
            throw "Invalid release metadata in $folder"
        }
        $stagedPath = Join-Path $staging.FullName "PicoClicker$($target.Suffix)-$($target.Name).exe"
        Copy-Item -LiteralPath $inputFile -Destination $stagedPath
        if (!$experimental) {
            & (Join-Path $PSScriptRoot 'compact-pe.ps1') -Executable $stagedPath -UseCodePadding:($target.Suffix -eq '-Lite') | Out-Null
        }
        $executable = Get-Item -LiteralPath $stagedPath
        if ($executable.Length -gt $target.MaxSize) {
            throw "$($executable.FullName) is $($executable.Length) bytes. Budget is $($target.MaxSize) bytes."
        }

        $inspectedImage = $executable.FullName
        if ($experimental) {
            # LLVM's reader expects the relocation RVA to be inside a section. Verify
            # the staged bytes by reproducing them from the linked image that LLVM reads.
            $inspectedImage = Join-Path $folder 'PicoClicker-Experimental-linked.exe'
            $repacked = Join-Path $staging.FullName "repacked-$($target.Name).exe"
            & (Join-Path $PSScriptRoot 'compact-experimental-pe.ps1') -Executable $inspectedImage -OutputFile $repacked | Out-Null
            if ((Get-FileHash -LiteralPath $repacked).Hash -ne (Get-FileHash -LiteralPath $stagedPath).Hash) {
                throw "$($executable.Name) differs from the linked image after packing. Rebuild the experimental target."
            }
        }
        $pe = (& $reader --file-headers --coff-imports --coff-load-config --coff-resources $inspectedImage) -join [Environment]::NewLine
        if ($LASTEXITCODE -ne 0 -or $pe -notmatch "Machine: $($machines[$target.Name])\b") {
            throw "Unexpected PE architecture in $($executable.FullName)"
        }
        $imports = @([regex]::Matches($pe, '(?im)^[ \t]+Name:[ \t]+([\w.-]+\.dll)[ \t\r]*$') |
            ForEach-Object { $_.Groups[1].Value } | Sort-Object)
        if (($imports -join ',') -ine 'KERNEL32.dll,USER32.dll') {
            throw "Unexpected imports in $($target.Name) build ($($imports -join ', '))"
        }
        $compactLite = $target.Suffix -eq '-Lite' -and $metadata[1] -like 'clang-cl * + LLD'
        if (($experimental -or $compactLite) -and [regex]::Matches($pe, '(?m)^\s*ImportLookupTableRVA: 0x0\s*$').Count -ne 2) {
            throw "$($executable.Name) does not use the shared import table."
        }
        if ($compactLite) {
            # The assembly addresses the loader-initialized cookie relative to FirstThunk.
            $width = if ($target.Name -eq 'x64') { 8 } else { 4 }
            $iat = (Get-HexField $pe ImageBase) + (Get-HexField $pe IATRVA)
            if ((Get-HexField $pe SecurityCookie) + $width -ne $iat) {
                throw "$($executable.Name) needs its stack cookie immediately before the IAT."
            }
        }
        foreach ($field in $requiredFields) {
            if ($pe -notmatch $field) {
                throw "Missing PE protection field in $($target.Name) build ($field)"
            }
        }
        if ($target.Name -eq 'x64' -and $pe -notmatch 'ExceptionTableSize: 0x[1-9A-F]') {
            throw 'x64 unwind data is missing.'
        }
        if ($experimental -or ($target.Name -eq 'x64' -and $pe -match 'LoadConfigTableSize: 0xC0\b')) {
            # EH continuation, XFG, CastGuard and GuardMemcpy need fields beyond the CFG prefix.
            $flags = [regex]::Match($pe, 'GuardFlags \[ \(0x([0-9A-Fa-f]+)\)')
            if (!$flags.Success -or ([Convert]::ToUInt32($flags.Groups[1].Value, 16) -band 0x03C00000)) {
                throw "$($executable.Name) needs the full load config for its guard flags."
            }
            $mapSuffix = if ($experimental) { '-Experimental-linked' } else { $target.Suffix }
            $map = Join-Path $folder "PicoClicker$mapSuffix.map"
            if ($experimental) {
                $loadConfigSize = if ($target.Name -eq 'x64') { '98' } else { '5C' }
                if ($pe -notmatch "LoadConfigTableSize: 0x$loadConfigSize\b" -or
                    ([Convert]::ToUInt32($flags.Groups[1].Value, 16) -band 0x10000)) {
                    throw "$($executable.Name) has inconsistent experimental load config flags or size."
                }
                foreach ($count in 'guard_iat_count', 'guard_longjmp_count') {
                    if (!(Select-String -LiteralPath $map -Pattern "^\s*0000:00000000\s+_+$count\s+0+\s+<absolute>\s*$" -Quiet)) {
                        throw "$($executable.Name) needs a load config field for $count."
                    }
                }
            }
            $tailSlots = '\b__(guard_(memcpy_fptr|xfg_\w+_fptr)|castguard_check_failure_os_handled_fptr)\b'
            if (Select-String -LiteralPath $map -Pattern $tailSlots -Quiet) {
                throw "$($executable.Name) links guard slots outside its compact load config."
            }
        }
        if ($experimental) {
            if ($pe -match 'Symbol: GetDlgItemInt\b') {
                throw "$($executable.Name) unexpectedly imports the XP Legacy interval parser."
            }
            if ($pe -notmatch 'Symbol: CreateDialogIndirectParamA\b' -or
                $pe -notmatch 'ResourceTableRVA: 0x0\b' -or $pe -notmatch 'ResourceTableSize: 0x0\b') {
                throw "$($executable.Name) needs an embedded dialog template and an empty resource directory."
            }
        } elseif ($pe -notmatch 'Type: DIALOG \(ID 5\)' -or $pe -notmatch 'Type: MANIFEST \(ID 24\)') {
            throw "Missing dialog or manifest resource in $($executable.Name)."
        }

        [pscustomobject]@{
            Name = $target.Name
            Suffix = $target.Suffix
            File = $executable
            Version = $metadata[0]
            Toolchain = $metadata[1]
        }
    }

    $version = $builds[0].Version
    if ($builds | Where-Object Version -ne $version) {
        throw 'All builds must use the same version.'
    }
    $sourceCommit = git -C $root rev-parse --verify HEAD
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not resolve the source commit.'
    }
    $report = if ($VerificationReport) {
        [IO.File]::ReadAllText((Resolve-Path -LiteralPath $VerificationReport).Path).Trim()
    }

    $destination = Join-Path $root "dist/v$version"
    [void](New-Item -Path $destination -ItemType Directory -Force)
    $notes = @(
        "# PicoClicker v$version"
        ''
        "源码提交 $sourceCommit"
        ''
        '| 版本 | 架构 | 文件 | 字节数 | 工具链 |'
        '| --- | --- | --- | ---: | --- |'
    )

    $checksums = foreach ($build in $builds) {
        $name = "PicoClicker$($build.Suffix)-$version-$($build.Name).exe"
        $edition = switch ($build.Suffix) {
            '-Experimental' { '实验性极简版' }
            '-Lite' { '极限精简版' }
            default { '普通版' }
        }
        $path = Join-Path $destination $name
        Copy-Item -LiteralPath $build.File.FullName -Destination $path -Force
        $notes += "| $edition | $($build.Name) | $name | $($build.File.Length) | $($build.Toolchain) |"
        "$((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant())  $name"
    }
    if ($IncludeLegacy) {
        $legacyFolder = Join-Path $root 'build/release-xp-x86'
        $legacyMetadata = @(Get-Content -LiteralPath (Join-Path $legacyFolder 'release-info.txt'))
        if ($legacyMetadata.Count -ne 2 -or $legacyMetadata[0] -ne $version -or !$legacyMetadata[1]) {
            throw "Invalid XP build metadata in $legacyFolder"
        }

        $legacyTargets = @(
            @{ Input = 'PicoClicker-Legacy.exe'; Name = 'PicoClicker-Legacy'; Edition = 'XP Lite'; Maximum = 6KB; Manifest = $true }
            @{ Input = 'PicoClicker-XP-Legacy.exe'; Name = 'PicoClicker-XP-Legacy'; Edition = 'XP Legacy'; Maximum = 3KB; Manifest = $false; Compact = $true }
        )
        $legacySizes = @{}
        foreach ($target in $legacyTargets) {
            $inputFile = Join-Path $legacyFolder $target.Input
            $executable = Get-Item -LiteralPath $inputFile
            if ($executable.Length -gt $target.Maximum) {
                throw "$($executable.FullName) is $($executable.Length) bytes. XP budget is $($target.Maximum) bytes."
            }
            $inspectedImage = $inputFile
            if ($target.Compact) {
                $inspectedImage = Join-Path $legacyFolder 'PicoClicker-XP-Legacy-linked.exe'
                $repacked = Join-Path $staging.FullName 'repacked-xp-legacy.exe'
                & (Join-Path $PSScriptRoot 'compact-experimental-pe.ps1') -Executable $inspectedImage `
                    -OutputFile $repacked -AllowWritableConstants -NoStackCookie | Out-Null
                if ((Get-FileHash -LiteralPath $repacked).Hash -ne (Get-FileHash -LiteralPath $inputFile).Hash) {
                    throw "$($executable.Name) differs from the linked XP Legacy image after packing. Rebuild the target."
                }
            }
            $pe = (& $reader --file-headers --coff-imports --coff-load-config --coff-resources $inspectedImage) -join [Environment]::NewLine
            if ($LASTEXITCODE -ne 0 -or $pe -notmatch 'Machine: IMAGE_FILE_MACHINE_I386\b' -or
                $pe -notmatch 'MajorSubsystemVersion: 5\s+MinorSubsystemVersion: 1' -or
                $pe -notmatch 'IMAGE_SUBSYSTEM_WINDOWS_GUI' -or
                $pe -match 'Symbol: CreateWaitableTimerExW\b|Symbol: SetProcessDpiAwarenessContext\b' -or
                $pe -notmatch 'BaseRelocationTableSize: 0x[1-9A-F]') {
                throw "$($executable.Name) does not match the Windows XP x86 PE configuration."
            }
            $imports = @([regex]::Matches($pe, '(?im)^[ \t]+Name:[ \t]+([\w.-]+\.dll)[ \t\r]*$') |
                ForEach-Object { $_.Groups[1].Value } | Sort-Object)
            if (($imports -join ',') -ine 'KERNEL32.dll,USER32.dll' -or
                (!$target.Compact -and $pe -notmatch 'Symbol: CreateWaitableTimerW\b') -or
                ($target.Compact -and ($pe -notmatch 'Symbol: SetTimer\b' -or
                    $pe -notmatch 'Symbol: GetDlgItemInt\b' -or
                    $pe -match 'Symbol: CreateWaitableTimerW\b|Symbol: SetWaitableTimer\b|Symbol: CancelWaitableTimer\b|Symbol: MsgWaitForMultipleObjectsEx\b|Symbol: PeekMessageA\b' -or
                    $pe -notmatch 'Symbol: DialogBoxIndirectParamA\b' -or
                    $pe -notmatch 'Symbol: KillTimer\b' -or $pe -notmatch 'Symbol: EndDialog\b' -or
                    $pe -notmatch 'ResourceTableRVA: 0x0\b' -or $pe -notmatch 'ResourceTableSize: 0x0\b')) -or
                (!$target.Compact -and $pe -notmatch 'Type: DIALOG \(ID 5\)') -or
                ($target.Manifest -and $pe -notmatch 'Type: MANIFEST \(ID 24\)') -or
                (!$target.Manifest -and $pe -match 'Type: MANIFEST \(ID 24\)')) {
                throw "$($executable.Name) has unexpected imports or resources."
            }
            if ($target.Compact) {
                if ([regex]::Matches($pe, '(?m)^\s*ImportLookupTableRVA: 0x0\s*$').Count -ne 2 -or
                    (Get-HexField $pe LoadConfigTableSize) -ne 0) {
                    throw "$($executable.Name) has an unexpected compact import table or Load Config."
                }
            }
            if (!$target.Compact) {
                $resourceText = [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($inputFile))
                if (!$resourceText.Contains('MS Shell Dlg')) {
                    throw "$($executable.Name) does not use the XP system dialog font."
                }
            }

            $path = Join-Path $destination "$($target.Name)-$version-x86.exe"
            Copy-Item -LiteralPath $inputFile -Destination $path -Force
            $legacySizes[$target.Name] = $executable.Length
            $notes += "| $($target.Edition) | x86 | $([IO.Path]::GetFileName($path)) | $($executable.Length) | $($legacyMetadata[1]) |"
            $checksums += "$((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant())  $([IO.Path]::GetFileName($path))"
        }
        if ($legacySizes['PicoClicker-XP-Legacy'] -ge $legacySizes['PicoClicker-Legacy']) {
            throw 'The XP Legacy build must be smaller than the XP Lite build.'
        }
    }
    $notes += @('', '普通版、Lite 和现代 Experimental 均直接导入 Kernel32.dll 和 User32.dll，并保留 ASLR、DEP、CFG 和栈保护。')
    if ($IncludeExperimental) {
        $notes += @('', 'Experimental 启动时不主动请求提升权限。需要向高权限窗口发送点击时，可以手动以管理员身份运行。')
        $notes += @('', '现代 PicoClicker-Experimental 构建采用实验性 PE 布局。需要兼容常规 PE 工具或其他 Windows 版本时，请选用普通版或 Lite。')
    }
    if ($IncludeLegacy) {
        $notes += @('', 'XP 两个版本使用 Windows 5.01 子系统和 XP 可用的系统 API。XP Legacy 以普通 WM_TIMER 处理连点，实际间隔受系统定时器分辨率和消息队列调度影响。XP Legacy 使用紧凑实验性 PE 布局、英文界面且不含应用清单资源。为减小体积，XP Legacy 不启用 CFG 和栈 Cookie，也不含 Load Config。XP SP3 x86 虚拟机或实体机运行测试尚未完成。')
    }
    if ($report) {
        $notes += @('', $report)
    }
    [IO.File]::WriteAllLines((Join-Path $destination 'RELEASE_NOTES.md'), [string[]]$notes)
    [IO.File]::WriteAllLines((Join-Path $destination 'SHA256SUMS.txt'), [string[]]$checksums)
    Get-ChildItem -LiteralPath $destination -File | Select-Object Name, Length
} finally {
    foreach ($stagedFile in $staging.GetFiles()) {
        $stagedFile.Delete()
    }
    $staging.Delete()
}
