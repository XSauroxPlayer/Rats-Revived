# Runs Rats.exe from game/ for a few seconds, takes screenshots of its window, optionally sends keys and
# clicks, closes it and prints our log (rats_log.txt) and any crash from the event log.
# Usage: powershell -File tools/run_test.ps1 [-Seconds 12] [-Shots "4 8"] [-Actions "3:click 300 200;5:key P"]
#        [-GameDir dist\Rats] [-FrameShots 2]
# Actions: "<sec>:click <x> <y>" (client coordinates of the real window), "<sec>:key <VK name or letter>",
#          "<sec>:vclick <x> <y>" (posted click at a point of the game's virtual client, real mouse untouched),
#          "<sec>:altenter" (posted Alt+Enter), "<sec>:close" (posted WM_CLOSE), "<sec>:menu <command id>" (posts WM_COMMAND to the game window), "<sec>:dlg <id>" (to its dialogs).
# click and key move the real mouse and keyboard: do not use them while someone works at the PC.
param([int]$Seconds = 12, [string]$Shots = "", [string]$Actions = "", [string]$GameDir = "", [int]$FrameShots = 0,
      [int]$VW = 818, [int]$VH = 686)

$root = Split-Path -Parent $PSScriptRoot
$game = if ($GameDir) { (Resolve-Path $GameDir).Path } else { Join-Path $root "game" }
$out = Join-Path $root "logs"
New-Item -ItemType Directory -Force $out | Out-Null
$env:RATS_LOG_LEVEL = 2
if ($FrameShots) { $env:RATS_SHOTS = $FrameShots; Remove-Item (Join-Path $game "shots") -Recurse -ErrorAction SilentlyContinue }

Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class W {
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, IntPtr e);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
    public delegate bool CB(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(CB cb, IntPtr l);
    public static System.Collections.Generic.List<IntPtr> Visible(uint pid) {
        var o = new System.Collections.Generic.List<IntPtr>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h)) o.Add(h); return true; }, IntPtr.Zero);
        return o;
    }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
}
"@
[W]::SetProcessDpiAwarenessContext([IntPtr]-4) | Out-Null

$events = @()
foreach ($t in ($Shots -split "[, ]+" | Where-Object { $_ })) { $events += [pscustomobject]@{ At = [double]$t; Kind = "shot"; Arg = "" } }
foreach ($a in ($Actions -split ";" | Where-Object { $_.Trim() })) {
    $at, $rest = $a.Trim() -split ":", 2
    $kind, $arg = $rest.Trim() -split " ", 2
    $events += [pscustomobject]@{ At = [double]$at; Kind = $kind; Arg = $arg }
}
$events = $events | Sort-Object At

$t0 = Get-Date
$p = Start-Process -FilePath (Join-Path $game "Rats.exe") -WorkingDirectory $game -PassThru
$p.WaitForInputIdle(5000) | Out-Null
function Wait-Until($sec) {
    $left = $sec * 1000 - ((Get-Date) - $t0).TotalMilliseconds
    if ($left -gt 0) { Start-Sleep -Milliseconds ([int]$left) }
}
foreach ($e in $events) {
    Wait-Until $e.At
    if ($p.HasExited) { break }
    $p.Refresh(); $h = $p.MainWindowHandle
    switch ($e.Kind) {
        "shot" {
            # every visible window of the game (main window, dialogs), captured even when covered
            foreach ($wh in [W]::Visible([uint32]$p.Id)) {
                $r = New-Object W+RECT; [W]::GetWindowRect($wh, [ref]$r) | Out-Null
                $w = [Math]::Max(1, $r.R - $r.L); $hh = [Math]::Max(1, $r.B - $r.T)
                $t = New-Object System.Text.StringBuilder 64; [W]::GetWindowText($wh, $t, 64) | Out-Null
                $bmp = New-Object System.Drawing.Bitmap $w, $hh
                $g = [System.Drawing.Graphics]::FromImage($bmp)
                $dc = $g.GetHdc(); [W]::PrintWindow($wh, $dc, 2) | Out-Null; $g.ReleaseHdc($dc)
                $name = ($t.ToString() -replace '[^A-Za-z0-9]', '')
                $file = Join-Path $out ("shot_{0}_{1}.png" -f $e.At, $name)
                $bmp.Save($file); $g.Dispose(); $bmp.Dispose()
                Write-Output "screenshot $file (${w}x$hh at $($r.L),$($r.T))"
            }
        }
        "click" {
            $x, $y = $e.Arg -split " "
            $pt = New-Object W+POINT; $pt.X = [int]$x; $pt.Y = [int]$y
            [W]::ClientToScreen($h, [ref]$pt) | Out-Null
            [W]::SetForegroundWindow($h) | Out-Null
            [W]::SetCursorPos($pt.X, $pt.Y) | Out-Null
            Start-Sleep -Milliseconds 80
            [W]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60; [W]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
            Write-Output "click $x,$y"
        }
        "key" {
            [W]::SetForegroundWindow($h) | Out-Null
            $vk = if ($e.Arg.Length -eq 1) { [byte][char]$e.Arg.ToUpper() } else { [byte][System.Windows.Forms.Keys]$e.Arg }
            [W]::keybd_event($vk, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60; [W]::keybd_event($vk, 0, 2, [IntPtr]::Zero)
            Write-Output "key $($e.Arg)"
        }
        "dlg" {
            # WM_COMMAND <id> to every visible dialog of the game (1 = OK)
            foreach ($wh in [W]::Visible([uint32]$p.Id)) { if ($wh -ne $h) { [W]::PostMessage($wh, 0x111, [IntPtr][int]$e.Arg, [IntPtr]::Zero) | Out-Null } }
            Write-Output "dialog command $($e.Arg)"
        }
        "vclick" {
            # a click posted as messages (the real mouse does not move) at a point of the game's virtual
            # client (-VW x -VH), placed like display.c places the picture: centred, aspect kept
            $vx, $vy = $e.Arg -split " "
            $c = New-Object W+RECT; [W]::GetClientRect($h, [ref]$c) | Out-Null
            $k = [Math]::Min($c.R / $VW, $c.B / $VH)
            $dw = [int]($VW * $k); $dh = [int]($VH * $k)
            $x = [int](($c.R - $dw) / 2 + ([int]$vx + 0.5) * $k); $y = [int](($c.B - $dh) / 2 + ([int]$vy + 0.5) * $k)
            $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
            [W]::PostMessage($h, 0x200, [IntPtr]::Zero, $lp) | Out-Null
            [W]::PostMessage($h, 0x201, [IntPtr]1, $lp) | Out-Null
            [W]::PostMessage($h, 0x202, [IntPtr]::Zero, $lp) | Out-Null
            Write-Output "vclick $vx,$vy -> client $x,$y"
        }
        "altenter" { [W]::PostMessage($h, 0x104, [IntPtr]0x0D, [IntPtr](1 -shl 29)) | Out-Null; Write-Output "Alt+Enter (posted)" }
        "close" { [W]::PostMessage($h, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null; Write-Output "WM_CLOSE" }
        "menu" { [W]::PostMessage($h, 0x111, [IntPtr][int]$e.Arg, [IntPtr]::Zero) | Out-Null; Write-Output "menu $($e.Arg)" }
    }
}
Wait-Until $Seconds
if ($p.HasExited) { Write-Output ("game exited after {0:n1}s with code 0x{1:X8}" -f ((Get-Date) - $t0).TotalSeconds, $p.ExitCode) }
else {
    Write-Output ("game still running after $Seconds s, CPU {0:n1} s: closing it" -f $p.TotalProcessorTime.TotalSeconds)
    $p.CloseMainWindow() | Out-Null
    if (-not $p.WaitForExit(3000)) { Stop-Process -Id $p.Id -Force; Write-Output "killed" }
}
Start-Sleep -Seconds 1
Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Id = 1000; StartTime = $t0 } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'Rats' } | ForEach-Object { "WER: " + (($_.Message -split "`n")[0..4] -join " | ") }
$log = Join-Path $game "rats_log.txt"
Write-Output "---- $log"
if (Test-Path $log) { Get-Content $log | Select-Object -First 60 }
