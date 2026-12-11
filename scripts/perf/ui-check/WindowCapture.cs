// SPDX-License-Identifier: GPL-3.0-or-later
//
// Saves the client area of one window as a PNG, for the UI check on Windows.
// The capture reads the screen only inside that rectangle, so no other
// application's window is recorded. The thread is per-monitor DPI aware so the
// rectangle and the bitmap use physical pixels, which match the rectangles the
// waylandcheck plugin records in "_image" fields.
//
// Compiled at run time by Windows PowerShell 5.1 (C# 5), see
// ui-check-windows.ps1.

using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Threading;

public static class WindowCapture
{
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] struct POINT { public int X, Y; }

    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] static extern bool SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);

    static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);
    const uint ES_CONTINUOUS = 0x80000000u, ES_DISPLAY_REQUIRED = 0x2u, ES_SYSTEM_REQUIRED = 0x1u;

    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint flags);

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
            using (Bitmap bitmap = new Bitmap(width, height, PixelFormat.Format32bppArgb))
            using (Graphics graphics = Graphics.FromImage(bitmap))
            {
                graphics.CopyFromScreen(origin.X, origin.Y, 0, 0, new Size(width, height),
                                        CopyPixelOperation.SourceCopy);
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
