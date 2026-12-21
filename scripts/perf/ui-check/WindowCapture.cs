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
                        return string.Format(
                            "window 0x{0:X} class {1} of process {2} rect {3},{4}-{5},{6} overlaps the client area {7},{8}-{9},{10}",
                            above.ToInt64(), name, process,
                            rect.Left, rect.Top, rect.Right, rect.Bottom,
                            client.Left, client.Top, client.Right, client.Bottom);
                    }
                }
            }
            above = GetWindow(above, GW_HWNDPREV);
        }
        return "";
    }

    // Returns true when the client area lies inside the work area.
    static bool ClientInsideWorkArea(IntPtr hwnd)
    {
        RECT work, client;
        POINT origin = new POINT();
        if (!SystemParametersInfo(SPI_GETWORKAREA, 0, out work, 0)) return false;
        if (!GetClientRect(hwnd, out client)) return false;
        if (!ClientToScreen(hwnd, ref origin)) return false;
        return origin.X >= work.Left && origin.Y >= work.Top &&
               origin.X + (client.Right - client.Left) <= work.Right &&
               origin.Y + (client.Bottom - client.Top) <= work.Bottom;
    }

    // Places the window only when it is maximized or its client area is not
    // inside the work area, so a capture never depends on the application's
    // own window state changes.
    public static string EnsureInsideWorkArea(IntPtr hwnd)
    {
        try
        {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            WINDOWPLACEMENT placement = new WINDOWPLACEMENT();
            placement.length = Marshal.SizeOf(typeof(WINDOWPLACEMENT));
            bool maximized = GetWindowPlacement(hwnd, ref placement) &&
                             placement.showCmd == SW_SHOWMAXIMIZED;
            if (!maximized && ClientInsideWorkArea(hwnd)) return "inside";
            return PlaceInsideWorkArea(hwnd);
        }
        catch (Exception error)
        {
            return "check failed: " + error.GetType().Name + ": " + error.Message;
        }
    }

    // Restores the main window from maximized and places its client area
    // inside the work area. Returns a short record of the result, including
    // whether the client area ended inside the work area.
    public static string PlaceInsideWorkArea(IntPtr hwnd)
    {
        string step = "dpi";
        try
        {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            step = "placement";
            WINDOWPLACEMENT placement = new WINDOWPLACEMENT();
            placement.length = Marshal.SizeOf(typeof(WINDOWPLACEMENT));
            step = "get placement";
            if (GetWindowPlacement(hwnd, ref placement) && placement.showCmd == SW_SHOWMAXIMIZED)
            {
                step = "restore";
                ShowWindow(hwnd, SW_RESTORE);
                Thread.Sleep(300);
            }
            step = "work area";
            RECT work;
            if (!SystemParametersInfo(SPI_GETWORKAREA, 0, out work, 0))
                return "SPI_GETWORKAREA failed";
            step = "client";
            RECT client;
            if (!GetClientRect(hwnd, out client)) return "GetClientRect failed";
            step = "style";
            // A style word can have its highest bit set (WS_POPUP), so the
            // 64-bit return value can be outside the int range; Windows uses
            // only the low 32 bits.
            long styleBits = GetWindowLongPtr(hwnd, GWL_STYLE).ToInt64();
            long exStyleBits = GetWindowLongPtr(hwnd, GWL_EXSTYLE).ToInt64();
            int style = unchecked((int)styleBits);
            int exStyle = unchecked((int)exStyleBits);
            step = "frame";
            RECT frame = new RECT();
            if (!AdjustWindowRectEx(ref frame, style, false, exStyle))
                return "AdjustWindowRectEx failed";
            step = "size";
            int borderX = frame.Right - frame.Left;
            int borderY = frame.Bottom - frame.Top;
            int clientWidth = client.Right - client.Left, clientHeight = client.Bottom - client.Top;
            int width = (clientWidth + borderX <= work.Right - work.Left) ?
                clientWidth : work.Right - work.Left - borderX;
            int height = (clientHeight + borderY <= work.Bottom - work.Top) ?
                clientHeight : work.Bottom - work.Top - borderY;
            step = "place";
            if (width <= 0 || height <= 0)
                return "the work area is smaller than the window border";
            if (!SetWindowPos(hwnd, IntPtr.Zero, work.Left, work.Top,
                              width + borderX, height + borderY, SWP_NOZORDER | SWP_NOACTIVATE))
                return "SetWindowPos failed";
            Thread.Sleep(200);
            step = "verify";
            RECT placed;
            if (!GetClientRect(hwnd, out placed)) return "GetClientRect after placement failed";
            POINT origin = new POINT();
            if (!ClientToScreen(hwnd, ref origin)) return "ClientToScreen failed";
            int placedWidth = placed.Right - placed.Left, placedHeight = placed.Bottom - placed.Top;
            bool inside = origin.X >= work.Left && origin.Y >= work.Top &&
                          origin.X + placedWidth <= work.Right &&
                          origin.Y + placedHeight <= work.Bottom;
            return string.Format(
                "client={0},{1} {2}x{3} work={4},{5}-{6},{7} border={8}x{9} style={10:X} inside={11}",
                origin.X, origin.Y, placedWidth, placedHeight,
                work.Left, work.Top, work.Right, work.Bottom,
                borderX, borderY, style, inside);
        }
        catch (Exception error)
        {
            return "placement failed at " + step + ": " + error.GetType().Name + ": " +
                   error.Message + " / " + error.StackTrace;
        }
    }

    // Compares two images of the same window and returns the share of pixels
    // that changed, the size of the changed rectangle and its density. The
    // selection panel is a wide, solid bar, so it changes a dense rectangle;
    // the selection outline changes a thin one.
    public static string MeasureChange(string first, string second, int threshold)
    {
        try
        {
            using (Bitmap before = new Bitmap(first))
            using (Bitmap after = new Bitmap(second))
            {
                if (before.Width != after.Width || before.Height != after.Height)
                    return "size differs: " + before.Width + "x" + before.Height + " and " +
                           after.Width + "x" + after.Height;
                int width = before.Width, height = before.Height;
                int different = 0, left = width, top = height, right = -1, bottom = -1;
                int step = 2;
                for (int y = 0; y < height; y += step)
                {
                    for (int x = 0; x < width; x += step)
                    {
                        Color a = before.GetPixel(x, y), b = after.GetPixel(x, y);
                        int delta = Math.Max(Math.Abs(a.R - b.R),
                                             Math.Max(Math.Abs(a.G - b.G), Math.Abs(a.B - b.B)));
                        if (delta <= threshold) continue;
                        different++;
                        if (x < left) left = x;
                        if (x > right) right = x;
                        if (y < top) top = y;
                        if (y > bottom) bottom = y;
                    }
                }
                if (different == 0) return "count=0 width=0 height=0 density=0 image=" + width + "x" + height;
                int boxWidth = right - left + 1, boxHeight = bottom - top + 1;
                double density = different / (double)(boxWidth * boxHeight);
                return string.Format(
                    "count={0} width={1} height={2} density={3:F3} image={4}x{5}",
                    different, boxWidth, boxHeight, density, width, height);
            }
        }
        catch (Exception error)
        {
            return "failed: " + error.GetType().Name + ": " + error.Message;
        }
    }

    // True when a measured change is a dense, wide bar on the window, which is
    // what the selection actions panel paints. A selection outline alone is
    // thin, so its density stays near zero.
    public static bool ChangeIsPanel(string measure)
    {
        if (string.IsNullOrEmpty(measure) || measure.StartsWith("failed") || measure.StartsWith("size differs"))
            return false;
        int count = Field(measure, "count"), width = Field(measure, "width"),
            height = Field(measure, "height"), imageWidth = 0, imageHeight = 0;
        double density = 0.0;
        foreach (string field in measure.Split(' '))
        {
            int equals = field.IndexOf('=');
            if (equals < 0) continue;
            string name = field.Substring(0, equals), value = field.Substring(equals + 1);
            if (name == "density") double.TryParse(value, out density);
            if (name == "image")
            {
                string[] parts = value.Split('x');
                if (parts.Length == 2) { int.TryParse(parts[0], out imageWidth); int.TryParse(parts[1], out imageHeight); }
            }
        }
        return count > 0 && imageWidth > 0 && imageHeight > 0 &&
               density >= 0.20 && width >= 0.10 * imageWidth && height >= 0.02 * imageHeight;
    }

    static int Field(string measure, string name)
    {
        foreach (string field in measure.Split(' '))
        {
            int equals = field.IndexOf('=');
            if (equals < 0 || field.Substring(0, equals) != name) continue;
            int value;
            return int.TryParse(field.Substring(equals + 1), out value) ? value : 0;
        }
        return 0;
    }

    // Restores the maximized state the measurement normally starts in, after
    // a check that had to place the window inside the work area to capture it.
    public static string Maximize(IntPtr hwnd)
    {
        try
        {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            ShowWindow(hwnd, SW_SHOWMAXIMIZED);
            Thread.Sleep(500);
            return "maximized";
        }
        catch (Exception error)
        {
            return "maximize failed: " + error.GetType().Name;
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
