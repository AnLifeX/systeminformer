# Installs and uninstalls System Informer in different directory layouts and checks what is left behind.
#
# N.B. This replaces the System Informer installation of the computer. It only runs on CI machines.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SetupPath,
    [string]$PreviousSetupPath,
    [string]$ScreenshotDirectory
)

$ErrorActionPreference = 'Stop'

if ($env:GITHUB_ACTIONS -ne 'true') {
    throw 'This script removes the installed System Informer and only runs on GitHub Actions.'
}

$SetupPath = (Resolve-Path -LiteralPath $SetupPath).Path
$keyPath = 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\SystemInformer'
$defaultPath = Join-Path $env:ProgramFiles 'SystemInformer'
$failures = [Collections.Generic.List[string]]::new()

function Assert-That([bool]$Condition, [string]$Message) {
    if ($Condition) {
        Write-Host "  ok    $Message"
    }
    else {
        Write-Host "  FAIL  $Message" -ForegroundColor Red
        $script:failures.Add("$script:scenario - $Message")
    }
}

function Invoke-Setup([string]$FileName, [string[]]$Arguments) {
    $process = Start-Process -FilePath $FileName -ArgumentList $Arguments -PassThru
    if (-not $process.WaitForExit(120000)) {
        $process.Kill()
        throw "$FileName $Arguments did not finish."
    }
    return $process.ExitCode
}

function Install-Silent([string]$FileName = $SetupPath) {
    $exitCode = Invoke-Setup $FileName @('-install', '-silent', '-nostart')
    Assert-That ($exitCode -eq 0) "install exit code $exitCode"
}

function Uninstall-Silent([string]$FileName) {
    return Invoke-Setup $FileName @('-uninstall', '-silent')
}

function Set-InstallLocation([string]$Path) {
    New-Item -Path $keyPath -Force | Out-Null
    Set-ItemProperty -Path $keyPath -Name InstallLocation -Value $Path
}

# Files that are still in use are renamed and deleted at the next reboot.
function Get-RemainingFiles([string]$Path) {
    @(Get-ChildItem -LiteralPath $Path -Recurse -File -Force -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -notlike '*.si-old' } |
        ForEach-Object { $_.FullName.Substring($Path.Length + 1) })
}

function Get-PendingDeletes {
    $value = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager' -Name PendingFileRenameOperations -ErrorAction SilentlyContinue).PendingFileRenameOperations
    @($value | Where-Object { $_ } | ForEach-Object { $_ -replace '^[!*\d]*\\\?\?\\', '' })
}

function Assert-Installed([string]$Path) {
    foreach ($name in 'SystemInformer.exe', 'peview.exe', 'ksi.dll', 'systeminformer-setup.exe', 'plugins\Updater.dll', 'x86\SystemInformer.exe') {
        Assert-That (Test-Path -LiteralPath (Join-Path $Path $name)) "installed $name"
    }
    $location = (Get-ItemProperty -Path $keyPath).InstallLocation
    Assert-That ($location.TrimEnd('\') -eq $Path) "registered $location"

    # A file that was scheduled for deletion by an earlier uninstall must not be the new one.
    $pending = Get-PendingDeletes
    $lost = @(Get-ChildItem -LiteralPath $Path -Recurse -File -Force | Where-Object { $_.Name -notlike '*.si-old' -and $pending -contains $_.FullName })
    Assert-That ($lost.Count -eq 0) "no installed file is deleted at the next reboot $($lost.Name)"
}

function Assert-Removed([string]$Path) {
    $remaining = Get-RemainingFiles $Path
    Assert-That ($remaining.Count -eq 0) "removed $Path $remaining"
}

function Start-Scenario([string]$Name) {
    $script:scenario = $Name
    Write-Host "`n$Name"
    Remove-Item -Path $keyPath -Force -ErrorAction SilentlyContinue
}

# Windows moves a running executable to the temporary directory unless it is on another volume.
$otherVolume = 'D:'
if (-not (Test-Path 'D:\') -or $env:TEMP -like 'D:*' -or (Get-Item D:\).Attributes -match 'ReadOnly' -or (Get-Volume -DriveLetter D).DriveType -ne 'Fixed') {
    $disk = Join-Path $env:RUNNER_TEMP 'setup-test.vhdx'
    @"
create vdisk file="$disk" maximum=1024 type=expandable
select vdisk file="$disk"
attach vdisk
create partition primary
format fs=ntfs quick
assign letter=T
"@ | diskpart | Out-Null
    $otherVolume = 'T:'
}
$root = "$otherVolume\setup test"
New-Item -ItemType Directory -Path $root -Force | Out-Null
Write-Host "Temporary directory $env:TEMP, test directory $root"

Start-Scenario 'Not installed'
$exitCode = Uninstall-Silent $SetupPath
Assert-That ($exitCode -ne 0) "uninstall exit code $exitCode"

Start-Scenario 'Default directory'
Install-Silent
Assert-Installed $defaultPath
$exitCode = Uninstall-Silent (Join-Path $defaultPath 'systeminformer-setup.exe')
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-That (-not (Test-Path -LiteralPath $defaultPath)) 'directory deleted'
Assert-That (-not (Test-Path $keyPath)) 'registration deleted'

Start-Scenario 'Directory on another volume'
# N.B. The setup in the parent directory shares the beginning of its path with the install directory.
$path = "$root\SystemInformer"
$parentSetup = "$root\systeminformer-build-release-setup.exe"
Copy-Item -LiteralPath $SetupPath -Destination $parentSetup
Set-InstallLocation $path
Install-Silent $parentSetup
Assert-Installed $path
Start-Process -FilePath "$path\SystemInformer.exe" -ArgumentList '-hide'
Start-Sleep -Seconds 5
$exitCode = Uninstall-Silent "$path\systeminformer-setup.exe"
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-Removed $path
Assert-That (-not (Test-Path $keyPath)) 'registration deleted'
Set-InstallLocation $path
Install-Silent $parentSetup
Assert-Installed $path
Uninstall-Silent "$path\systeminformer-setup.exe" | Out-Null
Assert-Removed $path

Start-Scenario 'Directory with other files'
$path = "$root\shared"
New-Item -ItemType Directory -Path "$path\documents", "$path\plugins" -Force | Out-Null
Set-Content -LiteralPath "$path\notes.txt", "$path\documents\report.txt", "$path\plugins\other.dll" -Value 'keep'
Copy-Item "$env:SystemRoot\System32\PING.EXE" "$path\other.exe"
$other = Start-Process -FilePath "$path\other.exe" -ArgumentList '-n', '600', '127.0.0.1' -PassThru -WindowStyle Hidden
Set-InstallLocation $path
Install-Silent
Assert-Installed $path
$exitCode = Uninstall-Silent "$path\systeminformer-setup.exe"
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
$remaining = (Get-RemainingFiles $path | Sort-Object) -join ' '
Assert-That ($remaining -eq 'documents\report.txt notes.txt other.exe plugins\other.dll') "kept $remaining"
Assert-That (-not $other.HasExited) 'other application is still running'
if (-not $other.HasExited) { $other.Kill() }

Start-Scenario 'Missing registration'
$path = "$root\unregistered"
Set-InstallLocation $path
Install-Silent
Remove-Item -Path $keyPath -Force
$exitCode = Uninstall-Silent "$path\systeminformer-setup.exe"
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-Removed $path

Start-Scenario 'Two installations'
$first = "$root\first"
$second = "$root\second"
Set-InstallLocation $first
Install-Silent
Set-InstallLocation $second
Install-Silent
$exitCode = Uninstall-Silent "$first\systeminformer-setup.exe"
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-Removed $first
Assert-Installed $second
Uninstall-Silent "$second\systeminformer-setup.exe" | Out-Null
Assert-Removed $second

Start-Scenario 'Files next to the directory from previous versions'
$path = "$root\misplaced"
New-Item -ItemType Directory -Path "${path}plugins", "${path}x86\plugins" -Force | Out-Null
Set-Content -LiteralPath "${path}SystemInformer.exe", "${path}ksi.dll", "${path}plugins\Updater.dll", "${path}x86\plugins\ExtendedTools.dll" -Value 'old'
Set-Content -LiteralPath "${path}.txt", "${path}plugins\other.txt" -Value 'keep'
Set-InstallLocation $path
Install-Silent
Assert-Installed $path
$remaining = (Get-ChildItem -LiteralPath $root -Filter 'misplaced*' | Where-Object Name -ne 'misplaced' | Sort-Object Name).Name -join ' '
Assert-That ($remaining -eq 'misplaced.txt misplacedplugins') "kept $remaining"
Assert-That ((Get-RemainingFiles "${path}plugins") -join ' ' -eq 'other.txt') 'other file kept'
Uninstall-Silent "$path\systeminformer-setup.exe" | Out-Null
Assert-Removed $path

Start-Scenario 'Linked directory'
$target = "$root\1.0"
$link = "$root\current"
New-Item -ItemType Directory -Path $target -Force | Out-Null
New-Item -ItemType Junction -Path $link -Target $target | Out-Null
Set-InstallLocation $link
Install-Silent
Assert-Installed $link
$exitCode = Uninstall-Silent "$link\systeminformer-setup.exe"
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-That (-not (Test-Path -LiteralPath $link)) 'link deleted'
Assert-Removed $target

Start-Scenario 'Registration without files'
Set-InstallLocation "$root\deleted"
$exitCode = Uninstall-Silent $SetupPath
Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
Assert-That (-not (Test-Path $keyPath)) 'registration deleted'

if ($PreviousSetupPath) {
    Start-Scenario 'Upgrade from the previous version'
    $path = "$root\upgrade"
    Set-InstallLocation $path
    Install-Silent (Resolve-Path -LiteralPath $PreviousSetupPath).Path
    Install-Silent
    Assert-Installed $path
    $exitCode = Uninstall-Silent "$path\systeminformer-setup.exe"
    Assert-That ($exitCode -eq 0) "uninstall exit code $exitCode"
    Assert-Removed $path
}

if ($ScreenshotDirectory) {
    New-Item -ItemType Directory -Path $ScreenshotDirectory -Force | Out-Null
    Add-Type -AssemblyName System.Drawing
    Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Ui
{
    delegate bool EnumProc(IntPtr window, IntPtr parameter);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr window);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder text, int length);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wParam, string lParam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wParam, StringBuilder lParam);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr window, out Rect rect);

    public static IntPtr[] Windows(uint processId)
    {
        var result = new List<IntPtr>();
        EnumWindows((window, parameter) => {
            uint id;
            GetWindowThreadProcessId(window, out id);
            var name = new StringBuilder(64);
            GetClassName(window, name, 64);
            if (id == processId && IsWindowVisible(window) && name.ToString() == "#32770") result.Add(window);
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }
    public static IntPtr Control(IntPtr parent, int id)
    {
        IntPtr result = IntPtr.Zero;
        EnumChildWindows(parent, (window, parameter) => {
            if (GetDlgCtrlID(window) == id && IsWindowVisible(window)) { result = window; return false; }
            return true;
        }, IntPtr.Zero);
        return result;
    }
    public static string GetText(IntPtr window)
    {
        var text = new StringBuilder(1024);
        SendMessage(window, 0x000D, (IntPtr)text.Capacity, text);
        return text.ToString();
    }
    public static void SetText(IntPtr window, string text) { SendMessage(window, 0x000C, IntPtr.Zero, text); }
    public static Rect Bounds(IntPtr window) { Rect rect; GetWindowRect(window, out rect); return rect; }
    public static void Print(IntPtr window, IntPtr dc) { PrintWindow(window, dc, 2); }
}
'@

    function Wait-For([scriptblock]$Condition, [string]$Message) {
        for ($i = 0; $i -lt 300; $i++) {
            $value = & $Condition
            if ($value) { return $value }
            Start-Sleep -Milliseconds 200
        }
        throw "Timed out waiting for $Message."
    }

    function Save-Window([IntPtr]$Window, [string]$Name) {
        Start-Sleep -Milliseconds 500
        $bounds = [Ui]::Bounds($Window)
        $bitmap = [Drawing.Bitmap]::new($bounds.Right - $bounds.Left, $bounds.Bottom - $bounds.Top)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        $dc = $graphics.GetHdc()
        [Ui]::Print($Window, $dc)
        $graphics.ReleaseHdc($dc)
        $bitmap.Save((Join-Path $ScreenshotDirectory "$Name.png"))
    }

    function Push-Next([IntPtr]$Window) { [Ui]::PostMessage($Window, 0x0471, [IntPtr]1, [IntPtr]::Zero) | Out-Null } # PSM_PRESSBUTTON, PSBTN_NEXT

    function Wait-Dialog([Diagnostics.Process]$Process, [IntPtr]$Wizard) {
        Wait-For { [Ui]::Windows($Process.Id) | Where-Object { $_ -ne $Wizard } | Select-Object -First 1 } 'the message'
    }

    Start-Scenario 'Wizard'
    $shared = "$root\wizard"
    $path = "$shared\SystemInformer"
    New-Item -ItemType Directory -Path $shared -Force | Out-Null
    Set-Content -LiteralPath "$shared\notes.txt" -Value 'keep'

    $process = Start-Process -FilePath $SetupPath -PassThru
    $wizard = Wait-For { [Ui]::Windows($process.Id) | Select-Object -First 1 } 'the wizard'
    Push-Next $wizard
    $edit = Wait-For { $control = [Ui]::Control($wizard, 1001); if ($control -ne [IntPtr]::Zero) { $control } } 'the directory page'
    [Ui]::SetText($edit, $shared)
    Save-Window $wizard 'install-directory'
    Push-Next $wizard
    $dialog = Wait-Dialog $process $wizard
    Save-Window $dialog 'install-subdirectory'
    [Ui]::PostMessage($dialog, 0x0466, [IntPtr]1, [IntPtr]::Zero) | Out-Null # TDM_CLICK_BUTTON, IDOK
    Wait-For { [Ui]::Control($wizard, 1012) -ne [IntPtr]::Zero } 'the shortcuts page' | Out-Null
    Push-Next $wizard
    Wait-For { [Ui]::Control($wizard, 1005) -ne [IntPtr]::Zero } 'the completed page' | Out-Null
    $process.Kill()
    $process.WaitForExit()
    Assert-Installed $path

    $process = Start-Process -FilePath "$path\systeminformer-setup.exe" -ArgumentList '-uninstall' -PassThru
    $wizard = Wait-For { [Ui]::Windows($process.Id) | Select-Object -First 1 } 'the uninstall wizard'
    $label = Wait-For { $control = [Ui]::Control($wizard, 1016); if ($control -ne [IntPtr]::Zero) { $control } } 'the uninstall page'
    Assert-That ([Ui]::GetText($label).TrimEnd('\') -eq $path) "uninstall page shows $([Ui]::GetText($label))"
    Save-Window $wizard 'uninstall'
    $button = [Ui]::GetText([Ui]::Control($wizard, 0x3024))
    Assert-That ($button -match 'U') "uninstall button is $button"
    Push-Next $wizard
    $dialog = Wait-Dialog $process $wizard
    Save-Window $dialog 'uninstall-result'
    [Ui]::PostMessage($dialog, 0x0466, [IntPtr]8, [IntPtr]::Zero) | Out-Null # TDM_CLICK_BUTTON, IDCLOSE
    if (-not $process.WaitForExit(15000)) {
        Assert-That $false 'wizard closed'
        $process.Kill()
    }
    Assert-Removed $path
    Assert-That (Test-Path -LiteralPath "$shared\notes.txt") 'other file kept'
    Assert-That (-not (Test-Path $keyPath)) 'registration deleted'

    $process = Start-Process -FilePath $SetupPath -ArgumentList '-uninstall' -PassThru
    $wizard = Wait-For { [Ui]::Windows($process.Id) | Select-Object -First 1 } 'the uninstall wizard'
    Wait-For { [Ui]::Control($wizard, 1016) -ne [IntPtr]::Zero } 'the uninstall page' | Out-Null
    Save-Window $wizard 'uninstall-not-installed'
    $process.Kill()
}

Start-Scenario 'Log file'
$logPath = Join-Path $env:LOCALAPPDATA 'SystemInformer\update.log'
$log = @(Get-Content -LiteralPath $logPath -ErrorAction SilentlyContinue)
Assert-That ($log.Count -gt 0) "log has $($log.Count) lines"
Assert-That (@($log | Where-Object { $_ -like "*$root\shared*" }).Count -gt 0) 'log contains the install directory'
Assert-That (@($log | Where-Object { $_ -notmatch '^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3} \[' }).Count -eq 0) 'log lines are complete'
if ($ScreenshotDirectory) { Copy-Item -LiteralPath $logPath -Destination $ScreenshotDirectory }

# The oldest entries are discarded when the file is too large.
[IO.File]::WriteAllText($logPath, ("2000-01-01 00:00:00.000 [Test] old`r`n" * 40000))
# N.B. A file can't be truncated while it is scanned by security software, so the next run tries again.
for ($i = 0; $i -lt 10; $i++) {
    Uninstall-Silent $SetupPath | Out-Null
    $length = (Get-Item -LiteralPath $logPath).Length
    if ($length -lt 600KB) { break }
    Start-Sleep -Seconds 1
}
Write-Host "  attempts $($i + 1)"
Assert-That ($length -gt 500KB -and $length -lt 600KB) "log trimmed to $length bytes"

if ($failures.Count) {
    throw "Setup test failed:`n$($failures -join "`n")"
}

Write-Host "`nAll setup tests passed."
