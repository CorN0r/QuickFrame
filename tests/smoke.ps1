param([string] $Executable, [string] $ResultPath, [switch] $Headless)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (-not $Executable) { $Executable = Join-Path $project 'dist\QuickFrame.exe' }
if (-not $ResultPath) { $ResultPath = Join-Path $project 'docs\QuickFrame-verification.json' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$profileDir = Join-Path $project ('.probe\smoke-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $profileDir -Force | Out-Null

Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class QuickFrameTestWindows {
    private delegate bool WindowCallback(IntPtr window, IntPtr value);
    [DllImport("user32.dll")] private static extern bool EnumWindows(WindowCallback callback, IntPtr value);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr window, StringBuilder text, int count);

    public static int Count(uint process, string className) {
        int count = 0;
        EnumWindows(delegate(IntPtr window, IntPtr ignored) {
            uint pid;
            GetWindowThreadProcessId(window, out pid);
            if (pid != process || !IsWindowVisible(window)) return true;
            var name = new StringBuilder(128);
            GetClassName(window, name, name.Capacity);
            if (name.ToString() == className) count++;
            return true;
        }, IntPtr.Zero);
        return count;
    }
}
'@

function Start-QuickFrame {
    param([string[]] $Words, [switch] $Wait, [switch] $AllowFailure)
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $Executable
    $info.WorkingDirectory = $profileDir
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    foreach ($word in @('--data', $profileDir) + $Words) { $info.ArgumentList.Add($word) }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($info)
    if (!$Wait) { return $process }
    if (!$process.WaitForExit(12000)) {
        $process.Kill()
        throw "Timed out on $($Words -join ' ')"
    }
    $timer.Stop()
    if ($process.ExitCode -ne 0 -and !$AllowFailure) {
        throw "Exit $($process.ExitCode) for $($Words -join ' ')"
    }
    [pscustomobject] @{ Exit = $process.ExitCode; Ms = [math]::Round($timer.Elapsed.TotalMilliseconds, 2) }
}

function Image-Size([string] $Path) {
    $image = [Drawing.Image]::FromFile($Path)
    try { [ordered] @{ width = $image.Width; height = $image.Height; bytes = (Get-Item -LiteralPath $Path).Length } }
    finally { $image.Dispose() }
}

function Write-CodeImage([string[]] $Grid, [string] $Path, [int] $Scale, [int] $Height) {
    $bitmap = [Drawing.Bitmap]::new(($Grid[0].Length + 8) * $Scale, ($Grid.Length + 8) * $Scale + $Height)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.Clear([Drawing.Color]::White)
        for ($y = 0; $y -lt $Grid.Length; $y++) {
            for ($x = 0; $x -lt $Grid[$y].Length; $x++) {
                if ($Grid[$y][$x] -eq '1') {
                    $graphics.FillRectangle([Drawing.Brushes]::Black, ($x + 4) * $Scale, ($y + 4) * $Scale, $Scale, $Scale + $Height)
                }
            }
        }
        $bitmap.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $bitmap.Dispose()
    }
}

function Check([string] $Name, [scriptblock] $Probe) {
    try { $results.Add([ordered] @{ check = $Name; passed = $true; details = (& $Probe) }) }
    catch { $results.Add([ordered] @{ check = $Name; passed = $false; reason = $_.Exception.Message }) }
}

$results = [Collections.Generic.List[object]]::new()
$owned = $null
$idle = $null
try {
    $qrImage = Join-Path $profileDir 'qr.png'
    $grid = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'QR-v1-M.txt')
    Write-CodeImage $grid $qrImage 8 0

    $barcodeImage = Join-Path $profileDir 'ean.png'
    # GS1 EAN-13 example 4006381333931, including its check digit.
    $eanGrid = '101' + '0001101' + '0100111' + '0101111' + '0111101' + '0001001' + '0110011' + '01010' +
        '1000010' + '1000010' + '1000010' + '1110100' + '1000010' + '1100110' + '101'
    Write-CodeImage @($eanGrid) $barcodeImage 4 80

    Check 'QR payload recognition' {
        $file = Join-Path $profileDir 'qr-result.txt'
        $call = Start-QuickFrame -Words @('--once','barcode-decode',$qrImage,'--result',$file) -Wait
        $actual = Get-Content -LiteralPath $file -Raw
        if ($actual -cne 'QUICKFRAME-2113') { throw "Unexpected QR payload $actual" }
        [ordered] @{ payload = $actual; process_ms = $call.Ms }
    }
    Check 'EAN-13 payload and check digit' {
        $file = Join-Path $profileDir 'ean-result.txt'
        $call = Start-QuickFrame -Words @('--once','barcode-decode',$barcodeImage,'--result',$file) -Wait
        $actual = Get-Content -LiteralPath $file -Raw
        if ($actual -cne '4006381333931') { throw "Unexpected EAN payload $actual" }
        [ordered] @{ payload = $actual; process_ms = $call.Ms }
    }
    if ($Headless) {
        if ($results | Where-Object { -not $_.passed }) { exit 1 }
        return
    }

    $sample = Join-Path $profileDir 'test-card.png'
    $bitmap = [Drawing.Bitmap]::new(580, 110)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $font = [Drawing.Font]::new('Segoe UI', 35,[Drawing.FontStyle]::Bold)
    try {
        $graphics.Clear([Drawing.Color]::White)
        $graphics.DrawString('QUICKFRAME 2113', $font, [Drawing.Brushes]::Black, 16, 23)
        $bitmap.Save($sample, [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $font.Dispose()
        $graphics.Dispose()
        $bitmap.Dispose()
    }
    Check 'Cold capture to PNG and repeat selection' {
        $file = Join-Path $profileDir 'region.png'
        $repeat = Join-Path $profileDir 'repeated.jpg'
        $one = Start-QuickFrame -Words @('--once','snip','--area','20','30','180','110','-o',$file) -Wait
        $two = Start-QuickFrame -Words @('--once','snip','--last','-o',$repeat) -Wait
        $oneImage = Image-Size $file
        $twoImage = Image-Size $repeat
        if ($oneImage.width -ne 180 -or $oneImage.height -ne 110 -or $twoImage.width -ne 180 -or $twoImage.height -ne 110) {
            throw 'The encoded dimensions do not match the requested region.'
        }
        [ordered] @{ png = $oneImage; jpg = $twoImage; cold_process_ms = $one.Ms; repeated_process_ms = $two.Ms }
    }
    Check 'Rounded corners and outline preserve PNG alpha' {
        $path = Join-Path $profileDir 'rounded.png'
        $null = Start-QuickFrame -Words @('--once','snip','--area','20','30','180','110','--radius','20','--border','-o',$path) -Wait
        $bitmap = [Drawing.Bitmap]::new($path)
        try {
            $corner = $bitmap.GetPixel(0,0).A
            $center = $bitmap.GetPixel(90,55).A
            if ($corner -ne 0 -or $center -ne 255) { throw "Unexpected alpha values $corner and $center" }
            [ordered] @{ corner_alpha = $corner; center_alpha = $center; width = $bitmap.Width; height = $bitmap.Height }
        } finally { $bitmap.Dispose() }
    }
    Check 'On-device text recognition' {
        $file = Join-Path $profileDir 'ocr.txt'
        $call = Start-QuickFrame -Words @('--once','ocr',$sample,'--result',$file) -Wait
        $actual = Get-Content -LiteralPath $file -Raw
        if ($actual -notmatch '(?i)QUICKFRAME\s+2113') { throw "Unexpected OCR text $actual" }
        [ordered] @{ text = $actual; process_ms = $call.Ms }
    }

    $owned = Start-QuickFrame -Words @('--no-hotkeys')
    Start-Sleep -Milliseconds 650
    if ($owned.HasExited) { throw 'The resident app exited before measuring it.' }
    $owned.Refresh()
    $idle = [ordered] @{ working_set_bytes = $owned.WorkingSet64; private_bytes = $owned.PrivateMemorySize64 }

    Check 'Resident capture and timing' {
        $file = Join-Path $profileDir 'resident-region.png'
        $times = @(for ($i = 0; $i -lt 10; $i++) {
            (Start-QuickFrame -Words @('snip','--area','20','30','640','360','-o',$file,'--block','5') -Wait).Ms
        })
        $path = Join-Path $profileDir 'resident-screen.png'
        $screen = Start-QuickFrame -Words @('snip','--full','-o',$path,'--block','5') -Wait
        $small = Image-Size $file
        if ($small.width -ne 640 -or $small.height -ne 360) { throw 'Resident region has wrong dimensions.' }
        $ordered = @($times | Sort-Object)
        [ordered] @{
            region = $small; p50_ms = [math]::Round(($ordered[4] + $ordered[5]) / 2, 2)
            p90_ms = $ordered[8]; samples_ms = $times; full_screen = (Image-Size $path); full_process_ms = $screen.Ms
        }
    }
    Check 'Image pin, color pin, visibility, groups, and restart' {
        $null = Start-QuickFrame -Words @('paste','--files',$sample,'--pos','60','100','--block','5') -Wait
        $null = Start-QuickFrame -Words @('paste','--plain','#315ABC','--pos','680','100','--block','5') -Wait
        $two = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Pin')
        $null = Start-QuickFrame -Words @('hide-images','--block','5') -Wait
        $hidden = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Pin')
        $null = Start-QuickFrame -Words @('show-images','--block','5') -Wait
        $restored = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Pin')
        $null = Start-QuickFrame -Words @('create-group','Smoke group','--block','5') -Wait
        $otherGroup = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Pin')
        $null = Start-QuickFrame -Words @('switch-group-prev','--block','5') -Wait
        $oldGroup = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Pin')
        $null = Start-QuickFrame -Words @('exit','--block','5') -Wait
        if (!$owned.WaitForExit(8000)) { throw 'QuickFrame did not stop.' }
        $script:owned = Start-QuickFrame -Words @('--no-hotkeys')
        Start-Sleep -Milliseconds 650
        $reopened = [QuickFrameTestWindows]::Count($script:owned.Id,'QuickFrame.Pin')
        if ($two -ne 2 -or $hidden -ne 0 -or $restored -ne 2 -or $otherGroup -ne 0 -or $oldGroup -ne 2 -or $reopened -ne 2) {
            throw "Unexpected window counts $two/$hidden/$restored/$otherGroup/$oldGroup/$reopened"
        }
        [ordered] @{ visible = $two; after_hide = $hidden; after_show = $restored;
            another_group = $otherGroup; previous_group = $oldGroup; after_restart = $reopened }
    }
    Check 'Invalid geometry and output fail predictably' {
        $a = Start-QuickFrame -Words @('--once','snip','--area','20','30','-180','110','-o','bad.png') -Wait -AllowFailure
        $b = Start-QuickFrame -Words @('snip','--area','20','30','180','110','-o','bad.unsupported','--block','5') -Wait -AllowFailure
        if ($a.Exit -eq 0 -or $b.Exit -eq 0) { throw 'A malformed request was incorrectly accepted.' }
        [ordered] @{ invalid_geometry_exit = $a.Exit; invalid_output_exit = $b.Exit }
    }
    Check 'Hold opens the editor before writing a file' {
        $file = Join-Path $profileDir 'pending.png'
        $null = Start-QuickFrame -Words @('snip','--area','140','150','480','270','--hold','-o',$file) -Wait
        Start-Sleep -Milliseconds 300
        $view = [QuickFrameTestWindows]::Count($owned.Id,'QuickFrame.Frame')
        $exists = Test-Path -LiteralPath $file
        if ($view -ne 1 -or $exists) { throw "Expected a visible editor and no saved image, saw $view / $exists" }
        [ordered] @{ editor_windows = $view; saved_before_confirmation = $exists }
    }
} finally {
    if ($owned -and !$owned.HasExited) {
        try { $null = Start-QuickFrame -Words @('exit','--block','2') -Wait -AllowFailure } catch {}
        if (!$owned.WaitForExit(4000)) { $owned.Kill() }
    }
    [ordered] @{
        timestamp = [DateTimeOffset]::Now.ToString('o')
        os = [Environment]::OSVersion.VersionString
        platform = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
        size_bytes = (Get-Item -LiteralPath $Executable).Length
        sha256 = (Get-FileHash -LiteralPath $Executable).Hash.ToLowerInvariant()
        idle = $idle
        tests = @($results.ToArray())
    } | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath $ResultPath -Encoding utf8
    Get-Content -LiteralPath $ResultPath
}
if ($results | Where-Object { -not $_.passed }) { exit 1 }
