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
Add-Type -Namespace Native -Name Window -MemberDefinition '[DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr window, int index);'

function Test-Run([string]$folder, [switch]$IncludeSubfolders) {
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
    # Opening Geeqie again starts a separate copy, which can be closed on its own.
    Start-Process (Join-Path $folder 'Geeqie.exe')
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
Test-Run (Join-Path $root 'Moved')
Write-Output 'Portable version works'
