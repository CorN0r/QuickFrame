param(
    [switch] $VerifyCaptureUi,
    [switch] $ClipboardRestricted,
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._-]*\.exe$')]
    [string] $OutputName = 'QuickFrame.exe',
    [ValidatePattern('^(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})$')]
    [string] $Version
)

$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw 'Install Visual Studio Build Tools with Desktop development with C++ and a Windows SDK.'
}

$outputDir = Join-Path $PSScriptRoot 'dist'
$executable = 'dist\' + $OutputName
$objectDir = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force -Path $outputDir,$objectDir | Out-Null
[xml]$manifest = Get-Content -LiteralPath 'src\QuickFrame.manifest' -Raw
if (!$Version) { $Version = ([version]$manifest.assembly.assemblyIdentity.version).ToString(3) }
$parts = $Version.Split('.')
if ($parts | Where-Object { [int]$_ -gt [uint16]::MaxValue }) {
    throw 'QuickFrame version components must fit in the Windows version resource.'
}
$manifest.assembly.assemblyIdentity.SetAttribute('version', "$Version.0")
$manifest.Save((Join-Path $objectDir 'QuickFrame.build.manifest'))
@(
    ('#define QF_VERSION_WIDE L"' + $Version + '"')
    ('#define QF_VERSION_RESOURCE "' + $Version + '\0"')
    ('#define QF_VERSION_TUPLE ' + ($parts -join ',') + ',0')
) | Set-Content -LiteralPath (Join-Path $objectDir 'QuickFrameVersion.h') -Encoding Ascii

$sources = @(Get-ChildItem -LiteralPath 'src' -Filter '*.cpp' | ForEach-Object { '"' + $_.FullName + '"' })
$libraries = 'user32.lib gdi32.lib gdiplus.lib msimg32.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib comdlg32.lib comctl32.lib imm32.lib windowscodecs.lib dwmapi.lib uxtheme.lib runtimeobject.lib uiautomationcore.lib advapi32.lib winspool.lib winhttp.lib crypt32.lib uuid.lib'
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
$batch = Join-Path $objectDir 'compile.cmd'
$resource = Join-Path $objectDir 'QuickFrame.res'
$compile = 'cl /nologo /std:c++20 /utf-8 /W4 /O2 /Oi /MT /EHsc /GL /Ibuild /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 '
@(
    '@echo off'
    ('call "' + $vcvars + '" >nul || exit /b 1')
    ('rc /nologo /i src /i build /fo "' + $resource + '" src\QuickFrame.rc || exit /b 1')
    ($compile + '/Fo"build\\" /Fe"' + $executable + '" ' + ($sources -join ' ') + ' "' + $resource + '" /link /SUBSYSTEM:WINDOWS /INCREMENTAL:NO /OPT:REF,ICF /LTCG /MANIFEST:NO /OUT:"' + $executable + '" ' + $libraries + ' || exit /b 1')
    if ($VerifyCaptureUi) {
        $objects = Get-ChildItem -LiteralPath 'src' -Filter '*.cpp' | ForEach-Object { '"build\' + $_.BaseName + '.obj"' }
        $compile + '/Fo"build\capture-ui-test.obj" /Fe"build\CaptureUiTest.exe" tests\capture-ui.cpp ' + ($objects -join ' ') + ' "' + $resource + '" /link /SUBSYSTEM:CONSOLE /INCREMENTAL:NO /LTCG /MANIFEST:NO ' + $libraries + ' || exit /b 1'
    }
    'exit /b %errorlevel%'
) | Set-Content -LiteralPath $batch -Encoding Ascii
& cmd.exe /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "QuickFrame build failed ($LASTEXITCODE)." }
Get-Item -LiteralPath $executable | Select-Object FullName, Length
if ($VerifyCaptureUi) {
    $profile = Join-Path $PSScriptRoot ('.probe\capture-ui-' + [Guid]::NewGuid().ToString('N'))
    $preview = Join-Path $PSScriptRoot 'docs\QuickFrame-toolbar.png'
    $start = [Diagnostics.ProcessStartInfo]::new((Join-Path $objectDir 'CaptureUiTest.exe'))
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.ArgumentList.Add($profile)
    $start.ArgumentList.Add($preview)
    if ($ClipboardRestricted) { $start.ArgumentList.Add('--clipboard-restricted') }
    $test = [Diagnostics.Process]::Start($start)
    $stdout = $test.StandardOutput.ReadToEndAsync()
    $stderr = $test.StandardError.ReadToEndAsync()
    if (!$test.WaitForExit(20000)) {
        $test.Kill()
        throw 'Capture UI check timed out.'
    }
    if ($test.ExitCode -ne 0) { throw "Capture UI check failed ($($test.ExitCode)). $($stderr.GetAwaiter().GetResult().Trim())" }
    $stdout.GetAwaiter().GetResult().Trim()
}

