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
// visible window of another process above the target overlaps its client area.
// The overlap is the intersection of the two window rectangles. A popup of the
// same process, such as the brush preset popup, may overlap, because the check
// judges that popup.
//
// A maximized window can reach below the taskbar, so its client area overlaps
// another process's window and Save refuses every image. PlaceInsideWorkArea
// restores the main window from maximized and puts its client area inside the
// work area (SPI_GETWORKAREA) before the captures start.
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
    [StructLayout(LayoutKind.Sequential)] struct WINDOWPLACEMENT
    {
        public int length, flags, showCmd;
        public POINT minPosition, maxPosition;
        public RECT normalPosition;
    }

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
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd, int command);
    [DllImport("user32.dll")] static extern bool GetWindowPlacement(IntPtr hwnd, ref WINDOWPLACEMENT placement);
    [DllImport("user32.dll")] static extern bool SystemParametersInfo(uint action, uint param, out RECT rect, uint winIni);
    [DllImport("user32.dll")] static extern bool AdjustWindowRectEx(ref RECT rect, int style, bool menu, int exStyle);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] static extern IntPtr GetWindowLongPtr(IntPtr hwnd, int index);

    static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);
    const uint ES_CONTINUOUS = 0x80000000u, ES_DISPLAY_REQUIRED = 0x2u, ES_SYSTEM_REQUIRED = 0x1u;
    const uint GW_HWNDPREV = 3u;
    const int SW_RESTORE = 9, SW_SHOWMAXIMIZED = 3;
    const uint SPI_GETWORKAREA = 0x0030u;
    const int GWL_STYLE = -16, GWL_EXSTYLE = -20;
    const uint SWP_NOZORDER = 0x0004u, SWP_NOACTIVATE = 0x0010u;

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
                        StringBuilder name = new StringBuilder(256);
                        GetClassName(above, name, name.Capacity);
                        return string.Format("window 0x{0:X} class {1} of process {2} overlaps the client area",
                                             above.ToInt64(), name, process);
                    }
                }
            }
            above = GetWindow(above, GW_HWNDPREV);
        }
        return "";
    }

    // Restores the main window from maximized and places its client area
    // inside the work area. Returns a short record of the result, including
    // whether the client area ended inside the work area.
    public static string PlaceInsideWorkArea(IntPtr hwnd)
    {
        try
        {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            WINDOWPLACEMENT placement = new WINDOWPLACEMENT();
            placement.length = Marshal.SizeOf(typeof(WINDOWPLACEMENT));
            if (GetWindowPlacement(hwnd, ref placement) && placement.showCmd == SW_SHOWMAXIMIZED)
            {
                ShowWindow(hwnd, SW_RESTORE);
                Thread.Sleep(300);
            }
            RECT work;
            if (!SystemParametersInfo(SPI_GETWORKAREA, 0, out work, 0)) return "SPI_GETWORKAREA failed";
            RECT client;
            if (!GetClientRect(hwnd, out client)) return "GetClientRect failed";
            RECT frame = new RECT();
            if (!AdjustWindowRectEx(ref frame, GetWindowLongPtr(hwnd, GWL_STYLE).ToInt32(),
                                    false, GetWindowLongPtr(hwnd, GWL_EXSTYLE).ToInt32()))
                return "AdjustWindowRectEx failed";
            int borderX = (frame.Right - frame.Left) - (client.Right - client.Left);
            int borderY = (frame.Bottom - frame.Top) - (client.Bottom - client.Top);
            int width = Math.Min(client.Right - client.Left, work.Right - work.Left - borderX);
            int height = Math.Min(client.Bottom - client.Top, work.Bottom - work.Top - borderY);
            if (width <= 0 || height <= 0) return "the work area is smaller than the window border";
            if (!SetWindowPos(hwnd, IntPtr.Zero, work.Left, work.Top,
                              width + borderX, height + borderY, SWP_NOZORDER | SWP_NOACTIVATE))
                return "SetWindowPos failed";
            Thread.Sleep(200);
            RECT placed;
            if (!GetClientRect(hwnd, out placed)) return "GetClientRect after placement failed";
            POINT origin = new POINT();
            if (!ClientToScreen(hwnd, ref origin)) return "ClientToScreen failed";
            int placedWidth = placed.Right - placed.Left, placedHeight = placed.Bottom - placed.Top;
            bool inside = origin.X >= work.Left && origin.Y >= work.Top &&
                          origin.X + placedWidth <= work.Right &&
                          origin.Y + placedHeight <= work.Bottom;
            return string.Format("client={0},{1} {2}x{3} work={4},{5}-{6},{7} inside={8}",
                                 origin.X, origin.Y, placedWidth, placedHeight,
                                 work.Left, work.Top, work.Right, work.Bottom, inside);
        }
        catch (Exception error)
        {
            return "placement failed: " + error.Message;
        }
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
