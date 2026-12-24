param(
    [ValidatePattern('^v(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})(-[0-9A-Za-z]+([.-][0-9A-Za-z]+)*)?$')]
    [string] $Tag
)

$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

if ($Tag) {
    $releaseVersion = $Tag.Substring(1)
    $binaryVersion = ($releaseVersion -split '-', 2)[0]
} else {
    [xml]$manifest = Get-Content -LiteralPath 'src\QuickFrame.manifest' -Raw
    $binaryVersion = ([version]$manifest.assembly.assemblyIdentity.version).ToString(3)
    $releaseVersion = $binaryVersion
}

$exeName = "QuickFrame-$releaseVersion.exe"
& .\build.ps1 -Version $binaryVersion -OutputName $exeName
$executable = Join-Path $PSScriptRoot ('dist\' + $exeName)
$work = Join-Path $PSScriptRoot ('.probe\release-' + [guid]::NewGuid().ToString('N'))
$stage = Join-Path $work 'package'
$expanded = Join-Path $work 'expanded'
New-Item -ItemType Directory -Path $stage,$expanded -Force | Out-Null
Copy-Item -LiteralPath $executable -Destination (Join-Path $stage 'QuickFrame.exe')
Copy-Item -LiteralPath 'CHANGELOG.md','LICENSE' -Destination $stage

$readme = (Get-Content -Raw -LiteralPath 'README.md') -split '(?m)^## 构建与验证', 2
$guide = ($readme[0] -replace '(?m)^# QuickFrame\r?$', "# QuickFrame $releaseVersion") -replace '(?m)^!\[[^\r\n]*\r?\n', ''
($guide.TrimEnd() + "`n`n## 许可证`n`nQuickFrame 采用 [MIT 许可证](LICENSE)。版本变更见 [更新日志](CHANGELOG.md)。") |
    Set-Content -LiteralPath (Join-Path $stage 'README.md') -Encoding utf8

$entries = @('QuickFrame.exe','README.md','CHANGELOG.md','LICENSE')
$zipName = "QuickFrame-$releaseVersion-windows-x64.zip"
$zip = Join-Path $work $zipName
Compress-Archive -LiteralPath ($entries | ForEach-Object { Join-Path $stage $_ }) -DestinationPath $zip -CompressionLevel Optimal
Expand-Archive -LiteralPath $zip -DestinationPath $expanded
if (Compare-Object $entries (Get-ChildItem -LiteralPath $expanded -Name)) { throw 'Unexpected files in portable archive.' }
foreach ($entry in $entries) {
    if ((Get-FileHash -LiteralPath (Join-Path $stage $entry)).Hash -ne
        (Get-FileHash -LiteralPath (Join-Path $expanded $entry)).Hash) {
        throw "Portable archive entry differs from the staged file: $entry"
    }
}

$packed = Join-Path $expanded 'QuickFrame.exe'
$reader = [IO.BinaryReader]::new([IO.File]::OpenRead($packed))
try {
    if ($reader.ReadUInt16() -ne 0x5a4d) { throw 'The archive does not contain a Windows executable.' }
    $reader.BaseStream.Position = 0x3c
    $reader.BaseStream.Position = $reader.ReadUInt32()
    if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
        throw 'The archive does not contain an x64 Windows executable.'
    }
} finally { $reader.Dispose() }

$info = (Get-Item -LiteralPath $packed).VersionInfo
$cli = (& $packed --version | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or $cli -ne "QuickFrame $binaryVersion" -or
    $info.FileVersion -ne $binaryVersion -or $info.ProductVersion -ne $binaryVersion) {
    throw "Portable executable version does not match $binaryVersion. CLI reported '$cli'."
}
& .\tests\smoke.ps1 -Executable $packed -ResultPath (Join-Path $work 'smoke-result.json') -Headless
if ($LASTEXITCODE -ne 0) { throw 'Portable executable smoke tests failed.' }

$out = Join-Path $PSScriptRoot 'dist\release'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$digest = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Copy-Item -LiteralPath $zip -Destination (Join-Path $out $zipName) -Force
"$digest  $zipName`n" | Set-Content -LiteralPath (Join-Path $out "$zipName.sha256") -Encoding ascii -NoNewline
Get-Item -LiteralPath (Join-Path $out $zipName),(Join-Path $out "$zipName.sha256")
