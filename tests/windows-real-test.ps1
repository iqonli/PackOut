# PackOut 2.0 Windows runner functional tests and actual desktop screenshots.
# Uses the real built EXE, Windows Shell, temporary files, and native screen capture.
param(
    [Parameter(Mandatory = $true)] [string]$Exe,
    [Parameter(Mandatory = $true)] [string]$Output
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Path $Output -Force | Out-Null
$Output = (Resolve-Path $Output).Path
$Sandbox = Join-Path $env:RUNNER_TEMP ("packout-real-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $Sandbox -Force | Out-Null
$script:Tests = [System.Collections.Generic.List[object]]::new()
$script:Shots = [System.Collections.Generic.List[object]]::new()
$script:ScreenshotError = $null
$script:ScreenAvailable = $false

function Log([string]$Message) {
    $line = "[$(Get-Date -Format 'HH:mm:ss.fff')] $Message"
    Write-Host $line
    Add-Content -LiteralPath (Join-Path $Output 'run.log') -Value $line -Encoding utf8
}
function Check([bool]$Condition, [string]$What) {
    if (-not $Condition) { throw "ASSERTION FAILED: $What" }
    Log "OK: $What"
}
function Content([string]$Path) { return [System.IO.File]::ReadAllText($Path) }
function Put([string]$Path, [string]$Data) {
    $dir = [IO.Path]::GetDirectoryName($Path)
    [IO.Directory]::CreateDirectory($dir) | Out-Null
    [IO.File]::WriteAllText($Path, $Data, [Text.Encoding]::UTF8)
}
function Test([string]$Name, [scriptblock]$Body) {
    Log "TEST: $Name"
    try {
        & $Body
        $script:Tests.Add([ordered]@{name=$Name;status='PASS';detail=''}) 
        Log "PASS: $Name"
    } catch {
        $detail = $_.Exception.Message
        $script:Tests.Add([ordered]@{name=$Name;status='FAIL';detail=$detail})
        Log "FAIL: $Name -> $detail"
    }
}

function Launch([string[]]$Arguments, [int]$TimeoutMs = 12000) {
    $quoted = @()
    foreach ($arg in $Arguments) {
        if ($arg -match '[\s"]') {
            $quoted += '"' + $arg.Replace('"','\"') + '"'
        } else { $quoted += $arg }
    }
    $p = Start-Process -FilePath $Exe -ArgumentList $quoted -PassThru -ErrorAction Stop
    if (-not $p.WaitForExit($TimeoutMs)) {
        Capture ("timeout-" + [guid]::NewGuid().ToString('N').Substring(0,6))
        if ($Arguments.Count -gt 1) {
            $subject = $Arguments[-1]
            $parent = Split-Path $subject -Parent
            Log "DIAG: sourceExists=$(Test-Path -LiteralPath $subject); parent=$parent"
            @(Get-ChildItem -LiteralPath $parent -Recurse -Force -ErrorAction SilentlyContinue |
               Select-Object FullName,Length) | ForEach-Object { Log "DIAG: $($_.FullName) len=$($_.Length)" }
        }
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        throw "Process timeout after $TimeoutMs ms: $($Arguments -join ' ')"
    }
    $result = $p.ExitCode
    Log "Process exit=${result}: $($Arguments -join ' ')"
    if ($result -ne 0) { throw "Exit code ${result}: $($Arguments -join ' ')" }
}
function StartProbe([string[]]$Arguments) {
    $argsText = @()
    foreach ($arg in $Arguments) {
        if ($arg -match '[\s"]') { $argsText += '"' + $arg.Replace('"','\"') + '"' }
        else { $argsText += $arg }
    }
    return Start-Process -FilePath $Exe -ArgumentList $argsText -PassThru
}

# Captures actual runner desktop pixels; does not draw mock UI.
try {
    Add-Type -AssemblyName System.Drawing
    Add-Type -AssemblyName System.Windows.Forms
    $script:ScreenAvailable = $true
    Log "DISPLAY: $([System.Windows.Forms.Screen]::AllScreens | ForEach-Object { $_.Bounds.ToString() } | Out-String)"
} catch { Log "SCREEN API UNAVAILABLE: $($_.Exception.Message)" }
function Capture([string]$Label) {
    try {
        if (-not $script:ScreenAvailable) { throw 'System.Drawing or Windows.Forms unavailable' }
        $bounds = [System.Windows.Forms.SystemInformation]::VirtualScreen
        if ($bounds.Width -lt 16 -or $bounds.Height -lt 16) { throw "Invalid screen size: $bounds" }
        $bitmap = [System.Drawing.Bitmap]::new($bounds.Width, $bounds.Height)
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.CopyFromScreen($bounds.Left,$bounds.Top,0,0,$bitmap.Size)
            $file = Join-Path $Output ($Label + '.png')
            $bitmap.Save($file,[System.Drawing.Imaging.ImageFormat]::Png)
            $titles = @(Get-Process | Where-Object { $_.MainWindowTitle } |
                Select-Object -ExpandProperty MainWindowTitle)
            $script:Shots.Add([ordered]@{name=$Label;file=(Split-Path $file -Leaf);
                 width=$bounds.Width;height=$bounds.Height;titles=$titles})
            Log "SCREENSHOT: $file (Windows titles: $($titles -join ' | '))"
        } finally {
            $graphics.Dispose()
            $bitmap.Dispose()
        }
    } catch {
        $script:ScreenshotError = $_.Exception.Message
        Log "SCREENSHOT UNAVAILABLE [$Label]: $script:ScreenshotError"
    }
}
try {
    Capture 'desktop-baseline'

    Test 'Copy: nested files stay in source and are copied' {
        $root = Join-Path $Sandbox 'copy-case'
        $src = Join-Path $root 'PackA'
        Put (Join-Path $src 'a.txt') 'alpha'
        Put (Join-Path $src 'Sub\b.txt') 'beta'
        Launch @('--copy',$src)
        Check (Test-Path (Join-Path $src 'a.txt')) 'source top file remains'
        Check (Test-Path (Join-Path $src 'Sub\b.txt')) 'source nested file remains'
        Check ((Content (Join-Path $root 'a.txt')) -eq 'alpha') 'copied top content'
        Check ((Content (Join-Path $root 'Sub\b.txt')) -eq 'beta') 'copied nested content'
    }

    Test 'AutoDel: one file moved' {
        $root = Join-Path $Sandbox 'single-move-case'
        $src = Join-Path $root 'PackSingle'
        Put (Join-Path $src 'only.txt') 'solo'
        Launch @('--autodel',$src)
        Check (-not (Test-Path $src)) 'single-file source directory removed'
        Check ((Content (Join-Path $root 'only.txt')) -eq 'solo') 'single moved content'
    }

    Test 'AutoDel: files and subdirectory moved; empty source removed' {
        $root = Join-Path $Sandbox 'move-case'
        $src = Join-Path $root 'PackB'
        Put (Join-Path $src 'first.txt') 'one'
        Put (Join-Path $src 'Inside\second.txt') 'two'
        Launch @('--autodel',$src)
        Check (-not (Test-Path $src)) 'source directory removed'
        Check ((Content (Join-Path $root 'first.txt')) -eq 'one') 'moved file content'
        Check ((Content (Join-Path $root 'Inside\second.txt')) -eq 'two') 'moved nested content'
    }

    Test 'AutoDel: empty folder removed' {
        $root = Join-Path $Sandbox 'empty-case'
        $src = Join-Path $root 'EmptySource'
        New-Item -ItemType Directory -Path $src -Force | Out-Null
        Launch @('--autodel',$src)
        Check (-not (Test-Path $src)) 'empty source removed'
    }

    Test 'Copy: Unicode and spaced paths' {
        $root = Join-Path $Sandbox 'unicode-case'
        $src = Join-Path $root '测试 文件夹'
        Put (Join-Path $src '数据 甲.txt') '内容 A'
        Put (Join-Path $src '图集\猫.txt') '内容 B'
        Launch @('--copy',$src)
        Check ((Content (Join-Path $root '数据 甲.txt')) -eq '内容 A') 'Unicode top filename'
        Check ((Content (Join-Path $root '图集\猫.txt')) -eq '内容 B') 'Unicode nested filename'
        Check (Test-Path $src) 'Unicode source retained'
    }

    Test 'Shell context menu: flat all-user entries in HKLM' {
        $shell = 'Registry::HKEY_LOCAL_MACHINE\Software\Classes\Directory\shell'
        $legacy = 'Registry::HKEY_CURRENT_USER\Software\Classes\Directory\shell\PackOut'
        $auto = "$shell\PackOut.AutoDel"
        $copy = "$shell\PackOut.Copy"
        try {
            New-Item -Path $legacy -Force | Out-Null
            New-Item -Path "$shell\PackOut" -Force | Out-Null
            Launch @('--install')
            Check (-not (Test-Path $legacy)) 'old HKCU menu removed'
            Check (-not (Test-Path "$shell\PackOut")) 'old machine submenu removed'
            Check ((Get-Item $auto).GetValue('') -ceq 'PackOut - AutoDel 自动删除原文件夹') 'AutoDel exact label'
            Check ((Get-Item $copy).GetValue('') -ceq 'PackOut - Copy 仅复制') 'Copy exact label'
            Check (-not (Test-Path "$auto\shell")) 'AutoDel is not a submenu'
            Check (-not (Test-Path "$copy\shell")) 'Copy is not a submenu'
            Check ((Get-Item "$auto\command").GetValue('') -ceq ('"' + $Exe + '" --autodel "%1"')) 'AutoDel command'
            Check ((Get-Item "$copy\command").GetValue('') -ceq ('"' + $Exe + '" --copy "%1"')) 'Copy command'
            Launch @('--install')
        } finally {
            Launch @('--uninstall')
        }
        Check (-not (Test-Path $auto)) 'AutoDel removed'
        Check (-not (Test-Path $copy)) 'Copy removed'
    }

    # Screenshot probes: deliberately keep the dialog open and kill only this probe process.
    # These are not UI assertions. Hosted runners may not provide a screenshotable user desktop.
    Log 'PROBE: CLI initial screen'
    $p = $null
    try {
        $p = StartProbe @('--console')
        Start-Sleep -Milliseconds 1200
        Capture 'cli'
    } finally {
        if ($p) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }

    Log 'PROBE: Native error dialog with non-existent path'
    $p = $null
    try {
        $missing = Join-Path $Sandbox 'does-not-exist'
        $p = StartProbe @('--copy',$missing)
        Start-Sleep -Milliseconds 1300
        Capture 'error-dialog'
    } finally {
        if ($p) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }

    Log 'PROBE: Locked file during AutoDel (native Shell conflict dialog)'
    $lockedRoot = Join-Path $Sandbox 'locked-case'
    $lockedSource = Join-Path $lockedRoot 'LockedSource'
    $lockedPath = Join-Path $lockedSource 'video.mp4'
    Put $lockedPath ('video file placeholder' * 100)
    $lockedHandle = [IO.File]::Open($lockedPath,[IO.FileMode]::Open,
                                    [IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    $p = $null
    try {
        $p = StartProbe @('--autodel',$lockedSource)
        Start-Sleep -Milliseconds 1900
        Capture 'locked-file-dialog'
        Log "PROBE: locked source still exists=$(Test-Path -LiteralPath $lockedPath)"
    } finally {
        if ($p -and -not $p.HasExited) {
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        }
        $lockedHandle.Dispose()
    }

    Log 'PROBE: Windows Shell file operation progress'
    $root = Join-Path $Sandbox 'progress-case'
    $src = Join-Path $root 'LargeFolder'
    New-Item -ItemType Directory -Path $src -Force | Out-Null
    $large = Join-Path $src 'large-1536mb.bin'
    $stream = [IO.File]::Open($large,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try { $stream.SetLength(1536MB) } finally { $stream.Dispose() }
    for ($i = 0; $i -lt 10000; $i++) { Put (Join-Path $src ("tiny-{0:D5}.txt" -f $i)) ('x' * 512) }

    $p = $null
    try {
        $p = StartProbe @('--copy',$src)
        for ($i = 0; $i -lt 80; $i++) {
            Start-Sleep -Milliseconds 150
            if ($p.HasExited) { break }
            if ($i -in @(1,5,10,20,40,70)) {
                Capture ("native-progress-" + $i)
            }
        }
        if (-not $p.WaitForExit(65000)) {
            Capture 'native-progress-timeout'
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
            Log 'PROBE: native progress timed out'
        } else {
            Log "PROBE: progress case exit=$($p.ExitCode)"
            if ($p.ExitCode -ne 0) { Capture 'native-progress-failure' }
        }
    } finally {
        if ($p -and -not $p.HasExited) {
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        }
    }
} finally {
    $countPass = @($script:Tests | Where-Object {$_.status -eq 'PASS'}).Count
    $countFail = @($script:Tests | Where-Object {$_.status -eq 'FAIL'}).Count
    $report = [ordered]@{
        testedAt = (Get-Date).ToUniversalTime().ToString('o')
        runner = $env:RUNNER_OS
        exe = $Exe
        pass = $countPass
        fail = $countFail
        tests = $script:Tests
        screenshots = $script:Shots
        screenshotError = $script:ScreenshotError
    }
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $Output 'report.json') -Encoding utf8
    Log "SUMMARY: PASS=$countPass FAILED=$countFail screenshotCount=$($script:Shots.Count)"
    $report.tests | Format-Table | Out-String | Write-Host
}
if (@($script:Tests | Where-Object {$_.status -eq 'FAIL'}).Count -gt 0) {
    throw 'One or more real Windows file-operation tests failed.'
}
