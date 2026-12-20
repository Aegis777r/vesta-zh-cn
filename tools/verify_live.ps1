param(
    [string]$VestaDir = "C:\Users\ThinkPad\Apps\VESTA\VESTA-win64",
    [string]$ScreenshotDir = "\\wsl.localhost\Ubuntu\home\singson\.gemini\antigravity\brain\616a01c2-b768-478c-ae13-600ae0c76c51\scratch",
    [int]$ToggleWaitMs = 900,
    [switch]$OpenSampleFile
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class Win32Inspect {
    public const int WM_COMMAND = 0x0111;
    public const int WM_CLOSE = 0x0010;
    public const uint MF_BYPOSITION = 0x00000400;

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    public delegate bool EnumChildProc(IntPtr hwnd, IntPtr lParam);

    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr hMenu);
    [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr hMenu, int nPos);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr hMenu, int nPos);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetMenuStringW(IntPtr hMenu, uint uIDItem, StringBuilder lpString, int nMaxCount, uint uFlag);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder lpString, int nMaxCount);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hWndParent, EnumChildProc lpEnumFunc, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    public static List<string> DumpMenuBar(IntPtr hwnd) {
        var res = new List<string>();
        IntPtr hMenu = GetMenu(hwnd);
        if (hMenu == IntPtr.Zero) return res;
        int n = GetMenuItemCount(hMenu);
        for (int i = 0; i < n; i++) {
            var sb = new StringBuilder(256);
            GetMenuStringW(hMenu, (uint)i, sb, 256, MF_BYPOSITION);
            uint id = GetMenuItemID(hMenu, i);
            res.Add(string.Format("[{0}] id=0x{1:X} '{2}'", i, id, sb.ToString()));
        }
        return res;
    }

    public static List<string> DumpSubMenu(IntPtr hwnd, int topIdx) {
        var res = new List<string>();
        IntPtr hMenu = GetMenu(hwnd);
        if (hMenu == IntPtr.Zero) return res;
        IntPtr hSub = GetSubMenu(hMenu, topIdx);
        if (hSub == IntPtr.Zero) return res;
        int n = GetMenuItemCount(hSub);
        for (int i = 0; i < n; i++) {
            var sb = new StringBuilder(256);
            GetMenuStringW(hSub, (uint)i, sb, 256, MF_BYPOSITION);
            uint id = GetMenuItemID(hSub, i);
            string s = sb.ToString();
            if (!string.IsNullOrEmpty(s))
                res.Add(string.Format("  [{0}] id=0x{1:X} '{2}'", i, id, s));
        }
        return res;
    }

    public static List<string> DumpControls(IntPtr hwnd) {
        var res = new List<string>();
        EnumChildWindows(hwnd, (h, lp) => {
            if (!IsWindowVisible(h)) return true;
            var cls = new StringBuilder(128);
            GetClassNameW(h, cls, 128);
            var txt = new StringBuilder(256);
            GetWindowTextW(h, txt, 256);
            string t = txt.ToString().Trim();
            if (!string.IsNullOrEmpty(t) && cls.ToString() != "Edit") {
                res.Add(string.Format("  <{0}> '{1}'", cls.ToString(), t));
            }
            return true;
        }, IntPtr.Zero);
        return res;
    }
}
"@

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

function Save-WindowShot([IntPtr]$hwnd, [string]$outPath) {
    [Win32Inspect]::ShowWindow($hwnd, 9) | Out-Null
    [Win32Inspect]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 300
    $r = New-Object Win32Inspect+RECT
    [Win32Inspect]::GetWindowRect($hwnd, [ref]$r) | Out-Null
    $w = [Math]::Max(1, $r.Right - $r.Left)
    $h = [Math]::Max(1, $r.Bottom - $r.Top)
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose()
    $bmp.Save($outPath, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "Saved screenshot: $outPath ($w x $h)"
}

if (-not (Test-Path $ScreenshotDir)) {
    New-Item -ItemType Directory -Path $ScreenshotDir -Force | Out-Null
}

# Kill leftover VESTA if any
Get-Process -Name "VESTA" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400

$exePath = Join-Path $VestaDir "VESTA.exe"
$argList = @()
if ($OpenSampleFile) {
    $sample = Join-Path (Split-Path -Parent $VestaDir) "examples\quartz.cif"
    if (Test-Path $sample) { $argList += "`"$sample`"" }
}
Write-Host "Launching $exePath ..."
if ($argList.Count -gt 0) {
    $proc = Start-Process -FilePath $exePath -ArgumentList $argList -WorkingDirectory $VestaDir -PassThru
} else {
    $proc = Start-Process -FilePath $exePath -WorkingDirectory $VestaDir -PassThru
}

$hwnd = [IntPtr]::Zero
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 250
    $proc.Refresh()
    if ($proc.HasExited) {
        throw "VESTA exited prematurely with code $($proc.ExitCode)"
    }
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
        $hwnd = $proc.MainWindowHandle
        $hMenu = [Win32Inspect]::GetMenu($hwnd)
        if ($hMenu -ne [IntPtr]::Zero -and [Win32Inspect]::GetMenuItemCount($hMenu) -ge 4) {
            break
        }
    }
}
Start-Sleep -Milliseconds 800

if ($hwnd -eq [IntPtr]::Zero) {
    throw "Could not find VESTA main window handle."
}

$titleSb = New-Object System.Text.StringBuilder(256)
[Win32Inspect]::GetWindowTextW($hwnd, $titleSb, 256) | Out-Null
Write-Host "`n=== CHINESE MODE ==="
Write-Host "Title: $($titleSb.ToString())"
Write-Host "Top Menu Bar:"
[Win32Inspect]::DumpMenuBar($hwnd) | ForEach-Object { Write-Host "  $_" }

Write-Host "Submenu [0] (File):"
[Win32Inspect]::DumpSubMenu($hwnd, 0) | ForEach-Object { Write-Host $_ }
Write-Host "Submenu [1] (Edit):"
[Win32Inspect]::DumpSubMenu($hwnd, 1) | ForEach-Object { Write-Host $_ }
Write-Host "Submenu [4] (Style / Objects):"
[Win32Inspect]::DumpSubMenu($hwnd, 4) | ForEach-Object { Write-Host $_ }

Write-Host "Visible Child Controls (first 40):"
[Win32Inspect]::DumpControls($hwnd) | Select-Object -First 40 | ForEach-Object { Write-Host $_ }

# Check loaded module path of MSIMG32.dll
$proc.Refresh()
$msMods = $proc.Modules | Where-Object { $_.ModuleName -ieq "MSIMG32.dll" }
Write-Host "`nLoaded MSIMG32.dll modules:"
foreach ($m in $msMods) { Write-Host "  $($m.FileName)" }

Save-WindowShot $hwnd (Join-Path $ScreenshotDir "vesta_zh.png")

# Toggle to English via WM_COMMAND 0xE701
Write-Host "`n=== TOGGLING TO ENGLISH (WM_COMMAND 0xE701) ==="
[Win32Inspect]::PostMessageW($hwnd, [Win32Inspect]::WM_COMMAND, [IntPtr]0xE701, [IntPtr]::Zero) | Out-Null
Start-Sleep -Milliseconds $ToggleWaitMs
Write-Host "Top Menu Bar (after toggle -> EN):"
[Win32Inspect]::DumpMenuBar($hwnd) | ForEach-Object { Write-Host "  $_" }
Write-Host "Submenu [0] (EN):"
[Win32Inspect]::DumpSubMenu($hwnd, 0) | ForEach-Object { Write-Host $_ }
Write-Host "INI contents:"
Get-Content (Join-Path $VestaDir "vesta_i18n.ini") | ForEach-Object { Write-Host "  $_" }
Save-WindowShot $hwnd (Join-Path $ScreenshotDir "vesta_en.png")

# Toggle back to Chinese
Write-Host "`n=== TOGGLING BACK TO CHINESE (WM_COMMAND 0xE701) ==="
[Win32Inspect]::PostMessageW($hwnd, [Win32Inspect]::WM_COMMAND, [IntPtr]0xE701, [IntPtr]::Zero) | Out-Null
Start-Sleep -Milliseconds $ToggleWaitMs
Write-Host "Top Menu Bar (after toggle -> ZH):"
[Win32Inspect]::DumpMenuBar($hwnd) | ForEach-Object { Write-Host "  $_" }
Write-Host "INI contents:"
Get-Content (Join-Path $VestaDir "vesta_i18n.ini") | ForEach-Object { Write-Host "  $_" }

# Close VESTA cleanly
[Win32Inspect]::PostMessageW($hwnd, [Win32Inspect]::WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
if (-not $proc.WaitForExit(3000)) {
    Stop-Process -Id $proc.Id -Force
}
Write-Host "`nVESTA closed cleanly."
