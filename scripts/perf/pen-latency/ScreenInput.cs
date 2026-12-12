// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sends real mouse and keyboard input at screen coordinates through SendInput,
// for the Windows checks that need the input to travel the window manager's
// path (the popup palette, the selection actions panel and the main window).
// The coordinates are physical screen pixels, so the caller converts Qt's
// device-independent coordinates with the window's devicePixelRatio.
//
// Compiled at run time by Windows PowerShell 5.1 (C# 5), see
// ui-check-windows.ps1 and run-surface.ps1. Only the target application's
// window receives the input; the check holds the Surface lock while it runs.

using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class ScreenInput
{
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] struct MOUSEINPUT
    {
        public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time;
        public IntPtr dwExtraInfo;
    }
    [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT
    {
        public ushort wVk; public ushort wScan; public uint dwFlags; public uint time;
        public IntPtr dwExtraInfo;
    }
    [StructLayout(LayoutKind.Sequential)] struct HARDWAREINPUT
    {
        public uint uMsg; public ushort wParamL; public ushort wParamH;
    }
    [StructLayout(LayoutKind.Explicit)] struct INPUTUNION
    {
        [FieldOffset(0)] public MOUSEINPUT mi;
        [FieldOffset(0)] public KEYBDINPUT ki;
        [FieldOffset(0)] public HARDWAREINPUT hi;
    }
    [StructLayout(LayoutKind.Sequential)] struct INPUT
    {
        public uint type; public INPUTUNION u;
    }

    [DllImport("user32.dll")] static extern uint SendInput(uint count, INPUT[] inputs, int size);
    [DllImport("user32.dll")] static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] static extern bool SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumWindowsProc callback, IntPtr param);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumWindowsProc callback, IntPtr param);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr hwnd, StringBuilder name, int count);

    delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr param);

    static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);
    const uint INPUT_MOUSE = 0, INPUT_KEYBOARD = 1;
    const uint MOUSEEVENTF_MOVE = 0x0001u, MOUSEEVENTF_LEFTDOWN = 0x0002u,
               MOUSEEVENTF_LEFTUP = 0x0004u, MOUSEEVENTF_RIGHTDOWN = 0x0008u,
               MOUSEEVENTF_RIGHTUP = 0x0010u, MOUSEEVENTF_ABSOLUTE = 0x8000u,
               MOUSEEVENTF_VIRTUALDESK = 0x4000u;
    const uint KEYEVENTF_KEYUP = 0x0002u;
    const int SM_XVIRTUALSCREEN = 76, SM_YVIRTUALSCREEN = 77,
              SM_CXVIRTUALSCREEN = 78, SM_CYVIRTUALSCREEN = 79;

    static void CheckDpi()
    {
        try { SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); }
        catch { }
    }

    static uint Send(INPUT[] inputs)
    {
        return SendInput((uint)inputs.Length, inputs, Marshal.SizeOf(typeof(INPUT)));
    }

    static INPUT Mouse(uint flags, int dx, int dy)
    {
        INPUT input = new INPUT();
        input.type = INPUT_MOUSE;
        input.u.mi.dx = dx;
        input.u.mi.dy = dy;
        input.u.mi.dwFlags = flags;
        return input;
    }

    static INPUT KeyInput(ushort key, bool up)
    {
        INPUT input = new INPUT();
        input.type = INPUT_KEYBOARD;
        input.u.ki.wVk = key;
        input.u.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0u;
        return input;
    }

    // Moves the pointer to a physical screen pixel. SendInput takes the point
    // in 0..65535 across the virtual desktop.
    public static string MoveTo(int x, int y)
    {
        CheckDpi();
        int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width <= 1) width = GetSystemMetrics(0);
        if (height <= 1) height = GetSystemMetrics(1);
        int nx = (int)Math.Round((x - left) * 65535.0 / Math.Max(1, width - 1));
        int ny = (int)Math.Round((y - top) * 65535.0 / Math.Max(1, height - 1));
        uint sent = Send(new INPUT[] {
            Mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, nx, ny)
        });
        Thread.Sleep(60);
        return "sent=" + sent;
    }

    static string Press(int x, int y, uint downFlag, uint upFlag)
    {
        string moved = MoveTo(x, y);
        uint down = Send(new INPUT[] { Mouse(downFlag, 0, 0) });
        Thread.Sleep(40);
        uint up = Send(new INPUT[] { Mouse(upFlag, 0, 0) });
        Thread.Sleep(80);
        return moved + " down=" + down + " up=" + up;
    }

    public static string Click(int x, int y)
    {
        return Press(x, y, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP);
    }

    public static string RightClick(int x, int y)
    {
        return Press(x, y, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP);
    }

    // Brings the measured window to the front before a drag: a press that
    // only activates a background window does not reach the canvas.
    public static string Activate(IntPtr hwnd)
    {
        CheckDpi();
        bool ok = SetForegroundWindow(hwnd);
        Thread.Sleep(250);
        return "foreground=" + ok;
    }

    // Draws a short line with the left button held, for the check that asks
    // whether the canvas still takes input after an operation.
    public static string Drag(int x1, int y1, int x2, int y2)
    {
        // A first click makes the window active when the operation left
        // another window in front; a press that only activates does not draw.
        MoveTo(x1, y1);
        Send(new INPUT[] { Mouse(MOUSEEVENTF_LEFTDOWN, 0, 0) });
        Thread.Sleep(40);
        Send(new INPUT[] { Mouse(MOUSEEVENTF_LEFTUP, 0, 0) });
        Thread.Sleep(120);
        uint down = Send(new INPUT[] { Mouse(MOUSEEVENTF_LEFTDOWN, 0, 0) });
        int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width <= 1) width = GetSystemMetrics(0);
        if (height <= 1) height = GetSystemMetrics(1);
        const int steps = 12;
        for (int i = 1; i <= steps; i++)
        {
            int x = x1 + (x2 - x1) * i / steps, y = y1 + (y2 - y1) * i / steps;
            int nx = (int)Math.Round((x - left) * 65535.0 / Math.Max(1, width - 1));
            int ny = (int)Math.Round((y - top) * 65535.0 / Math.Max(1, height - 1));
            Send(new INPUT[] { Mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, nx, ny) });
            Thread.Sleep(16);
        }
        uint up = Send(new INPUT[] { Mouse(MOUSEEVENTF_LEFTUP, 0, 0) });
        Thread.Sleep(120);
        return "down=" + down + " up=" + up;
    }

    public static string Key(ushort key)
    {
        CheckDpi();
        uint sent = Send(new INPUT[] { KeyInput(key, false), KeyInput(key, true) });
        Thread.Sleep(80);
        return "sent=" + sent;
    }

    public static string Hotkey(ushort modifier, ushort key)
    {
        CheckDpi();
        uint sent = Send(new INPUT[] {
            KeyInput(modifier, false), KeyInput(key, false), KeyInput(key, true), KeyInput(modifier, true)
        });
        Thread.Sleep(80);
        return "sent=" + sent;
    }

    // Switches to the previous application and back, so the check records
    // whether the popup palette survives losing and regaining focus.
    public static string SwitchApplication()
    {
        const ushort VK_ALT = 0x12, VK_TAB = 0x09;
        string first = Hotkey(VK_ALT, VK_TAB);
        Thread.Sleep(900);
        string second = Hotkey(VK_ALT, VK_TAB);
        Thread.Sleep(900);
        return first + " " + second;
    }

    // Lists the visible top-level windows of the process except the main
    // window, so a check can tell whether the selection panel is its own
    // window (the tool-window mode) and whether such a window appeared. Each
    // entry carries its screen rectangle (left, top, right, bottom) after the
    // size, so the result can compare the panel against the stroke area.
    public static string VisibleWindows(uint processId, IntPtr main)
    {
        CheckDpi();
        StringBuilder list = new StringBuilder();
        int count = 0;
        EnumWindowsProc callback = delegate(IntPtr hwnd, IntPtr param)
        {
            uint owner = 0;
            GetWindowThreadProcessId(hwnd, out owner);
            if (owner != processId || hwnd == main || !IsWindowVisible(hwnd)) return true;
            RECT rect;
            if (!GetWindowRect(hwnd, out rect)) return true;
            int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
            if (width <= 0 || height <= 0) return true;
            StringBuilder name = new StringBuilder(256);
            GetClassNameW(hwnd, name, name.Capacity);
            list.AppendFormat("0x{0:X}|{1}|{2}x{3}|{4},{5},{6},{7};",
                hwnd.ToInt64(), name.ToString(), width, height,
                rect.Left, rect.Top, rect.Right, rect.Bottom);
            count++;
            return true;
        };
        EnumWindows(callback, IntPtr.Zero);
        return "count=" + count + " windows=" + list.ToString();
    }

    // Returns the visible top-level window of the process with the largest
    // client area, or zero when none can be read. A hung application can lose
    // the handle that was recorded at launch (winstall1: GetClientRect failed
    // on the stored handle while the process was still alive), so the hover
    // that tests whether the presentation resumes looks the window up again.
    public static IntPtr MainWindowOf(uint processId)
    {
        CheckDpi();
        IntPtr found = IntPtr.Zero;
        long best = 0;
        EnumWindowsProc callback = delegate(IntPtr hwnd, IntPtr param)
        {
            uint owner = 0;
            GetWindowThreadProcessId(hwnd, out owner);
            if (owner != processId || !IsWindowVisible(hwnd)) return true;
            RECT client;
            POINT origin = new POINT();
            if (!GetClientRect(hwnd, out client) || !ClientToScreen(hwnd, ref origin)) return true;
            long area = (long)(client.Right - client.Left) * (client.Bottom - client.Top);
            if (area > best) { best = area; found = hwnd; }
            return true;
        };
        EnumWindows(callback, IntPtr.Zero);
        return found;
    }

    // Returns the client area of a window in screen coordinates as
    // "left,top,right,bottom", so a run can tell whether the window itself
    // moved between configurations.
    public static string ClientRect(IntPtr hwnd)
    {
        CheckDpi();
        RECT client;
        POINT origin = new POINT();
        if (!GetClientRect(hwnd, out client) || !ClientToScreen(hwnd, ref origin))
            return "unavailable";
        return string.Format("{0},{1},{2},{3}", origin.X, origin.Y,
            origin.X + client.Right - client.Left, origin.Y + client.Bottom - client.Top);
    }

    // Lists every native child window below the main window with its screen
    // rectangle, so a run can compare the canvas the capture finds from the
    // pixels with the child window the application gives the canvas.
    public static string ChildWindows(IntPtr main)
    {
        CheckDpi();
        StringBuilder list = new StringBuilder();
        int count = 0;
        EnumWindowsProc callback = delegate(IntPtr hwnd, IntPtr param)
        {
            RECT rect;
            if (!GetWindowRect(hwnd, out rect)) return true;
            StringBuilder name = new StringBuilder(256);
            GetClassNameW(hwnd, name, name.Capacity);
            list.AppendFormat("0x{0:X}|{1}|{2},{3},{4},{5}|visible={6};",
                hwnd.ToInt64(), name.ToString(), rect.Left, rect.Top, rect.Right, rect.Bottom,
                IsWindowVisible(hwnd));
            count++;
            return true;
        };
        EnumChildWindows(main, callback, IntPtr.Zero);
        return "count=" + count + " windows=" + list.ToString();
    }
}
