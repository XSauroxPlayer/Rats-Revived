# Lists the top-level windows of a process: handle, title, class, visible, rect, style.
# Usage: powershell -File tools/windows.ps1 -ProcessId <pid>
param([int]$ProcessId)
Add-Type @"
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class EW {
    delegate bool CB(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(CB cb, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr h, int i);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    public static List<string> List(uint pid) {
        var o = new List<string>();
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                var s = new StringBuilder(256); var c = new StringBuilder(256); RECT r;
                GetWindowText(h, s, 256); GetClassName(h, c, 256); GetWindowRect(h, out r);
                o.Add(String.Format("{0:X} '{1}' class={2} visible={3} rect={4},{5},{6},{7} style={8:X}", h.ToInt64(), s, c,
                    IsWindowVisible(h), r.L, r.T, r.R, r.B, GetWindowLong(h, -16)));
            }
            return true;
        }, IntPtr.Zero);
        return o;
    }
}
"@
[EW]::List($ProcessId)
