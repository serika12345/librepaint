// SPDX-License-Identifier: GPL-3.0-or-later
//
// Saves the client area of one window as a PNG, for the UI check on Windows.
// The capture reads the screen only inside that rectangle, so no other
// application's window is recorded. The thread is per-monitor DPI aware so the
// rectangle and the bitmap use physical pixels, which match the rectangles the
// waylandcheck plugin records in "_image" fields.
//
// The screen copy reads whatever is in front of the window, so Save refuses to
// write an image unless the target's process owns the foreground window and no
// visible window of another process is above the target and overlaps its
// client area. A popup of the same process, such as the brush preset popup,
// may overlap, because the check judges that popup.
//
// Compiled at run time by Windows PowerShell 5.1 (C# 5), see
// ui-check-windows.ps1.

using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class WindowCapture
{
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] struct POINT { public int X, Y; }

    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] static extern bool SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool IsIconic(IntPtr hwnd);
    [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr hwnd, uint command);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd, StringBuilder name, int count);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(POINT point);
    [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr hwnd, uint flags);

    static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);
    const uint ES_CONTINUOUS = 0x80000000u, ES_DISPLAY_REQUIRED = 0x2u, ES_SYSTEM_REQUIRED = 0x1u;
    const uint GW_HWNDPREV = 3u, GA_ROOT = 2u;

    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint flags);

    // Returns "" when the target owns the foreground and no other process's
    // visible window is above it and covers part of the client area.
    static string CheckForegroundAndOcclusion(IntPtr hwnd, RECT client)
    {
        IntPtr foreground = GetForegroundWindow();
        if (foreground == IntPtr.Zero) return "no foreground window";
        uint targetProcess, foregroundProcess;
        GetWindowThreadProcessId(hwnd, out targetProcess);
        GetWindowThreadProcessId(foreground, out foregroundProcess);
        if (foregroundProcess != targetProcess)
        {
            return string.Format("foreground window 0x{0:X} belongs to process {1}, not {2}",
                                 foreground.ToInt64(), foregroundProcess, targetProcess);
        }
        IntPtr above = GetWindow(hwnd, GW_HWNDPREV);
        while (above != IntPtr.Zero)
        {
            if (IsWindowVisible(above) && !IsIconic(above))
            {
                uint process;
                GetWindowThreadProcessId(above, out process);
                if (process != targetProcess)
                {
                    RECT rect;
                    if (GetWindowRect(above, out rect) &&
                        rect.Right > client.Left && rect.Left < client.Right &&
                        rect.Bottom > client.Top && rect.Top < client.Bottom)
                    {
                        // The window rectangle alone also covers the auto-hidden
                        // taskbar, whose window is larger than the bar it shows.
                        // Only a point that WindowFromPoint returns for another
                        // process is actually covered by that process' window.
                        POINT point = new POINT();
                        point.X = (Math.Max(rect.Left, client.Left) + Math.Min(rect.Right, client.Right)) / 2;
                        point.Y = (Math.Max(rect.Top, client.Top) + Math.Min(rect.Bottom, client.Bottom)) / 2;
                        IntPtr covering = GetAncestor(WindowFromPoint(point), GA_ROOT);
                        if (covering != IntPtr.Zero)
                        {
                            uint coveringProcess;
                            GetWindowThreadProcessId(covering, out coveringProcess);
                            if (coveringProcess != targetProcess)
                            {
                                StringBuilder name = new StringBuilder(256);
                                GetClassName(covering, name, name.Capacity);
                                return string.Format("window 0x{0:X} class {1} of process {2} covers the client area at {3},{4}",
                                                     covering.ToInt64(), name, coveringProcess, point.X, point.Y);
                            }
                        }
                    }
                }
            }
            above = GetWindow(above, GW_HWNDPREV);
        }
        return "";
    }

    // Saves the client area to path and returns "" on success or the reason
    // the image could not be written.
    public static string Save(IntPtr hwnd, string path)
    {
        try
        {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            SetForegroundWindow(hwnd);
            Thread.Sleep(150);
            RECT rect;
            if (!GetClientRect(hwnd, out rect)) return "GetClientRect failed";
            POINT origin = new POINT();
            if (!ClientToScreen(hwnd, ref origin)) return "ClientToScreen failed";
            int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
            if (width <= 0 || height <= 0) return "empty client area";
            RECT client = new RECT();
            client.Left = origin.X;
            client.Top = origin.Y;
            client.Right = origin.X + width;
            client.Bottom = origin.Y + height;
            string problem = CheckForegroundAndOcclusion(hwnd, client);
            if (problem != "") return problem;
            using (Bitmap bitmap = new Bitmap(width, height, PixelFormat.Format32bppArgb))
            using (Graphics graphics = Graphics.FromImage(bitmap))
            {
                graphics.CopyFromScreen(origin.X, origin.Y, 0, 0, new Size(width, height),
                                        CopyPixelOperation.SourceCopy);
                problem = CheckForegroundAndOcclusion(hwnd, client);
                if (problem != "") return problem;
                bitmap.Save(path, ImageFormat.Png);
            }
            return "";
        }
        catch (Exception error)
        {
            return error.Message;
        }
    }
}
