# SPDX-License-Identifier: GPL-2.0-or-later
# Start the portable version without MSYS2 on PATH and check where it stores settings.
param([Parameter(Mandatory)][string]$Zip, [Parameter(Mandatory)][string]$Images, [string]$Screenshot)
$ErrorActionPreference = 'Stop'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$root = Join-Path ([IO.Path]::GetTempPath()) "geeqie portable $PID"
$profileSettings = Join-Path $env:LOCALAPPDATA 'geeqie'
if (Test-Path $profileSettings) { throw "$profileSettings exists before the test" }
Expand-Archive $Zip $root
# Names of files and folders can contain characters of any language.
$pictures = Join-Path $root 'Bilder ü 日本'
Copy-Item $Images $pictures -Recurse
New-Item -ItemType Directory (Join-Path $pictures 'Ä 語') | Out-Null
Add-Type -Namespace Native -Name Window -MemberDefinition @'
[DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr window, int index);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
[DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
delegate bool Callback(IntPtr window, IntPtr data);
[DllImport("user32.dll")] static extern bool EnumWindows(Callback callback, IntPtr data);
public static IntPtr[] Visible(uint process) {
    var list = new System.Collections.Generic.List<IntPtr>();
    EnumWindows((window, data) => {
        uint owner; GetWindowThreadProcessId(window, out owner);
        if (owner == process && IsWindowVisible(window)) list.Add(window);
        return true; }, IntPtr.Zero);
    return list.ToArray(); }
'@

function Test-Run([string]$folder, [switch]$IncludeSubfolders, [switch]$SeparateCopies) {
    Start-Process (Join-Path $folder 'Geeqie.exe') -ArgumentList "`"$pictures`""
    $window = $null
    foreach ($i in 1..60) {
        Start-Sleep 1
        $window = Get-Process geeqie -ErrorAction SilentlyContinue |
                  Where-Object { $_.Path -like "$folder\bin\*" -and $_.MainWindowHandle -ne 0 }
        if ($window) { break }
    }
    if (!$window) { throw 'No Geeqie window appeared' }
    # Windows snaps only windows with a native frame: WS_CAPTION, WS_THICKFRAME and WS_MAXIMIZEBOX.
    $style = [Native.Window]::GetWindowLong($window.MainWindowHandle, -16)
    if (($style -band 0xC50000) -ne 0xC50000) { throw ('The window can not be snapped, style 0x{0:X}' -f $style) }
    if ($IncludeSubfolders) { & (Join-Path $folder 'bin\geeqie.exe') --action=include-subfolders }
    Start-Sleep 8
    if ($Screenshot) {
        Add-Type -AssemblyName System.Windows.Forms, System.Drawing
        $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bitmap = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
        [Drawing.Graphics]::FromImage($bitmap).CopyFromScreen(0, 0, 0, 0, $bitmap.Size)
        $bitmap.Save($Screenshot)
    }
    if ($window.HasExited) { throw 'Geeqie stopped unexpectedly' }
    Start-Process (Join-Path $folder 'Geeqie.exe')
    if ($SeparateCopies) {
        # The separate copy can be closed on its own.
        $second = $null
        foreach ($i in 1..60) {
            Start-Sleep 1
            $second = Get-Process geeqie -ErrorAction SilentlyContinue |
                      Where-Object { $_.Path -like "$folder\bin\*" -and $_.Id -ne $window.Id -and $_.MainWindowHandle -ne 0 }
            if ($second) { break }
        }
        if (!$second) { throw 'No separate copy was started' }
        Start-Sleep 3
        [void]$second.CloseMainWindow()
        if (!$second.WaitForExit(30000)) { throw 'The separate copy did not close' }
        if ($window.HasExited) { throw 'Closing the separate copy stopped the first one' }
    } else {
        # The running copy opens another window.
        foreach ($i in 1..60) {
            Start-Sleep 1
            $windows = @([Native.Window]::Visible($window.Id))
            if ($windows.Count -ge 2) { break }
        }
        Start-Sleep 3
        $copies = @(Get-Process geeqie | Where-Object { $_.Path -like "$folder\bin\*" }).Count
        if ($windows.Count -ne 2 -or $copies -ne 1) { throw "Opening Geeqie again led to $($windows.Count) windows of $copies copies" }
        [void][Native.Window]::PostMessage($windows[0], 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
        foreach ($i in 1..60) {
            Start-Sleep -Milliseconds 500
            if ($window.HasExited) { throw "Closing one window stopped Geeqie, exit code 0x$('{0:X}' -f $window.ExitCode)" }
            $left = @([Native.Window]::Visible($window.Id)).Count
            if ($left -eq 1) { break }
        }
        if ($left -ne 1) { throw "Closing one window left $left windows" }
        Write-Output "Closing one window took $($i / 2) s"
        Start-Sleep 2
        if ($window.HasExited) { throw 'Geeqie stopped after closing one window' }
    }
    & (Join-Path $folder 'bin\geeqie.exe') --quit
    if (!$window.WaitForExit(30000)) { throw 'Geeqie did not quit' }
    # The D-Bus helper exits shortly after its last client. Nothing may keep a USB drive in use.
    foreach ($i in 0..60) {
        $running = @(Get-Process | Where-Object { $_.Path -like "$folder\*" })
        if (!$running) { break }
        Write-Output "Still running after $i s: $($running.Name -join ', ')"
        Start-Sleep 1
    }
    if ($running) { throw 'Processes keep running after Geeqie quits' }
    $config = Join-Path $folder 'settings\config\geeqie\geeqierc.xml'
    if (!(Test-Path $config)) { throw "$config was not created" }
    if ((Get-Content -Raw $config) -notmatch 'include_subfolders = "true"') { throw 'The subfolder setting was not saved' }
    $shell = ([regex]'shell\.path = "([^"]*)"').Match((Get-Content -Raw $config)).Groups[1].Value.Replace('\\', '\')
    Write-Output "shell.path: $shell"
    if (($shell -replace '/', '\') -notlike "$folder\*") { throw 'The bundled shell is not used' }
    if (Test-Path $profileSettings) { throw "$profileSettings was created" }
}

Test-Run (Join-Path $root 'Geeqie-portable') -IncludeSubfolders
# Settings must stay usable after the folder moves, as on a USB drive.
Rename-Item (Join-Path $root 'Geeqie-portable') 'Moved'
$config = Join-Path $root 'Moved\settings\config\geeqie\geeqierc.xml'
$text = [IO.File]::ReadAllText($config)
if ($text -notmatch 'separate_copies = "false"') { throw 'Separate copies are not off by default' }
[IO.File]::WriteAllText($config, $text.Replace('separate_copies = "false"', 'separate_copies = "true"'))
Test-Run (Join-Path $root 'Moved') -SeparateCopies
Write-Output 'Portable version works'
