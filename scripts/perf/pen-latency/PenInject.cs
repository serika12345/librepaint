// SPDX-License-Identifier: GPL-3.0-or-later
//
// Replays a fixed pen trajectory through the Windows synthetic pointer API
// (CreateSyntheticPointerDevice / InjectSyntheticPointerInput, PT_PEN) and
// records the QueryPerformanceCounter time of every injected sample.
//
// The trajectory is placed relative to the client area of a target window:
//   1. hover: a figure-eight with the pen in range and not touching;
//   2. strokes: short curves drawn with a pressure ramp, separated by hover.
// Compiled at run time by Windows PowerShell 5.1 (C# 5), see run-surface.ps1.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class PenInject
{
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    public struct POINTER_INFO
    {
        public uint pointerType; public uint pointerId; public uint frameId; public uint pointerFlags;
        public IntPtr sourceDevice; public IntPtr hwndTarget;
        public POINT ptPixelLocation; public POINT ptHimetricLocation;
        public POINT ptPixelLocationRaw; public POINT ptHimetricLocationRaw;
        public uint dwTime; public uint historyCount; public int InputData; public uint dwKeyStates;
        public ulong PerformanceCount; public int ButtonChangeType;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct POINTER_PEN_INFO
    {
        public POINTER_INFO pointerInfo;
        public uint penFlags; public uint penMask; public uint pressure; public uint rotation;
        public int tiltX; public int tiltY;
    }

    // POINTER_TYPE_INFO: a 4-byte type followed by a union of the touch and
    // pen structures. The touch structure is the larger member (144 bytes on
    // x64), so the whole structure is 152 bytes.
    [StructLayout(LayoutKind.Explicit, Size = 152)]
    public struct POINTER_TYPE_INFO
    {
        [FieldOffset(0)] public uint type;
        [FieldOffset(8)] public POINTER_PEN_INFO penInfo;
    }

    [DllImport("user32.dll", SetLastError = true)]
    static extern IntPtr CreateSyntheticPointerDevice(uint pointerType, uint maxCount, uint mode);
    [DllImport("user32.dll", SetLastError = true)]
    static extern bool InjectSyntheticPointerInput(IntPtr device, [In] POINTER_TYPE_INFO[] info, uint count);
    [DllImport("user32.dll")] static extern void DestroySyntheticPointerDevice(IntPtr device);
    [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd, int command);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(POINT point);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr hwnd, StringBuilder name, int count);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint flags);
    [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint period);
    [DllImport("winmm.dll")] static extern uint timeEndPeriod(uint period);

    const uint PT_PEN = 3;
    const uint POINTER_FEEDBACK_DEFAULT = 1;
    const uint FLAG_INRANGE = 0x2, FLAG_INCONTACT = 0x4, FLAG_FIRSTBUTTON = 0x10;
    const uint FLAG_DOWN = 0x10000, FLAG_UPDATE = 0x20000, FLAG_UP = 0x40000;
    const uint PEN_MASK_PRESSURE = 0x1, PEN_MASK_TILT_X = 0x4, PEN_MASK_TILT_Y = 0x8;
    const int SW_MAXIMIZE = 3;
    static readonly IntPtr DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = new IntPtr(-4);

    public class Options
    {
        public double RateHz = 240;
        public double HoverSeconds = 10;
        public double HoverPeriodSeconds = 2.5;
        public int Strokes = 6;
        public double StrokeSeconds = 1.5;
        public double GapSeconds = 0.5;
        public double CenterX = 0.42, CenterY = 0.5;   // fraction of the client area
        public double SpanX = 0.16, SpanY = 0.22;      // half extent, fraction of the client area
        public uint PointerId = 0;
    }

    static StringBuilder log;
    static IntPtr device;
    static uint frame;

    // Written after ShowWindow/SetForegroundWindow and before the first
    // injected sample. run-surface.ps1 copies it into meta.txt so a run that
    // lost the foreground can be told apart from one that was still in front
    // when the input began (2026-11-11: the canvas stopped repainting in runs
    // whose input window may not have been in front).
    public static string ForegroundInjectStart = "unavailable";

    static string ForegroundText(IntPtr hwnd, uint targetPid, out bool appInFront)
    {
        IntPtr foreground = GetForegroundWindow();
        uint pid = 0;
        GetWindowThreadProcessId(foreground, out pid);
        string name = "";
        try { name = Process.GetProcessById((int)pid).ProcessName; } catch { }
        appInFront = targetPid != 0 && pid == targetPid;
        return string.Format("pid={0} name={1} visible={2} same_window={3} app={4}",
            pid, name, IsWindowVisible(foreground), foreground == hwnd, appInFront);
    }

    static string EnsureForeground(IntPtr hwnd)
    {
        uint targetPid = 0;
        GetWindowThreadProcessId(hwnd, out targetPid);
        bool appInFront;
        string first = ForegroundText(hwnd, targetPid, out appInFront);
        if (appInFront) return first + " retried=False";
        SetForegroundWindow(hwnd);
        Thread.Sleep(300);
        string second = ForegroundText(hwnd, targetPid, out appInFront);
        return second + " retried=True";
    }

    static void Inject(string phase, uint flags, int x, int y, uint pressure, uint pointerId)
    {
        Inject(phase, flags, x, y, pressure, 0, 0, PEN_MASK_PRESSURE, pointerId);
    }

    static void Inject(string phase, uint flags, int x, int y, uint pressure, int tiltX, int tiltY,
                       uint mask, uint pointerId)
    {
        var info = new POINTER_TYPE_INFO[1];
        info[0].type = PT_PEN;
        info[0].penInfo.pointerInfo.pointerType = PT_PEN;
        info[0].penInfo.pointerInfo.pointerId = pointerId;
        info[0].penInfo.pointerInfo.frameId = ++frame;
        info[0].penInfo.pointerInfo.pointerFlags = flags;
        info[0].penInfo.pointerInfo.ptPixelLocation.X = x;
        info[0].penInfo.pointerInfo.ptPixelLocation.Y = y;
        info[0].penInfo.penMask = mask;
        info[0].penInfo.pressure = pressure;
        info[0].penInfo.tiltX = tiltX;
        info[0].penInfo.tiltY = tiltY;
        long before = Stopwatch.GetTimestamp();
        bool ok = InjectSyntheticPointerInput(device, info, 1);
        int error = ok ? 0 : Marshal.GetLastWin32Error();
        log.AppendFormat("{0},{1},{2},{3},{4},{5},{6},{7},{8},{9}\n", before, phase, flags, x, y, pressure,
                         tiltX, tiltY, ok ? 1 : 0, error);
    }

    // Sleeps until the QPC deadline: coarse sleep, then spin for the last 1.5 ms.
    static void WaitUntil(long deadline)
    {
        double f = Stopwatch.Frequency;
        while (true)
        {
            long now = Stopwatch.GetTimestamp();
            double remainingMs = (deadline - now) * 1000.0 / f;
            if (remainingMs <= 0) return;
            if (remainingMs > 1.5) Thread.Sleep(1); else Thread.SpinWait(50);
        }
    }

    public static int Run(IntPtr hwnd, string outPath, Options o)
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetThreadExecutionState(0x80000000u | 0x2u | 0x1u); // ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED
        log = new StringBuilder();
        log.AppendFormat("# frequency={0}\n", Stopwatch.Frequency);
        log.Append("qpc,phase,flags,x,y,pressure,tilt_x,tilt_y,ok,error\n");

        if (hwnd != IntPtr.Zero)
        {
            ShowWindow(hwnd, SW_MAXIMIZE);
            SetForegroundWindow(hwnd);
            Thread.Sleep(1000);
            ForegroundInjectStart = EnsureForeground(hwnd);
        }
        RECT rect;
        POINT origin = new POINT();
        if (hwnd == IntPtr.Zero || !GetClientRect(hwnd, out rect) || !ClientToScreen(hwnd, ref origin))
            throw new InvalidOperationException("cannot read the target window's client area");
        int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
        double cx = origin.X + o.CenterX * width, cy = origin.Y + o.CenterY * height;
        double ax = o.SpanX * width, ay = o.SpanY * height;
        log.AppendFormat("# client={0},{1},{2},{3}\n", origin.X, origin.Y, width, height);

        device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
        if (device == IntPtr.Zero)
            throw new InvalidOperationException("CreateSyntheticPointerDevice failed: " + Marshal.GetLastWin32Error());

        timeBeginPeriod(1);
        try
        {
            long period = (long)(Stopwatch.Frequency / o.RateHz);
            long next = Stopwatch.GetTimestamp();
            uint hover = FLAG_INRANGE | FLAG_UPDATE;

            // Hover: figure-eight (x = sin t, y = sin 2t / 2) at a constant period.
            int hoverSamples = (int)(o.HoverSeconds * o.RateHz);
            for (int i = 0; i < hoverSamples; i++)
            {
                double t = 2 * Math.PI * (i / o.RateHz) / o.HoverPeriodSeconds;
                WaitUntil(next); next += period;
                Inject("hover", hover, (int)Math.Round(cx + ax * Math.Sin(t)), (int)Math.Round(cy + ay * 0.5 * Math.Sin(2 * t)), 0, o.PointerId);
            }

            // Strokes: arcs across the trajectory area, pressure rising then falling.
            int strokeSamples = (int)(o.StrokeSeconds * o.RateHz);
            int gapSamples = (int)(o.GapSeconds * o.RateHz);
            for (int s = 0; s < o.Strokes; s++)
            {
                double row = o.Strokes > 1 ? (double)s / (o.Strokes - 1) * 2 - 1 : 0; // -1 .. 1
                Func<double, int> px = delegate(double u) { return (int)Math.Round(cx + ax * (2 * u - 1)); };
                Func<double, int> py = delegate(double u) { return (int)Math.Round(cy + ay * (0.8 * row + 0.15 * Math.Sin(2 * Math.PI * u))); };
                for (int i = 0; i < gapSamples; i++)
                {
                    WaitUntil(next); next += period;
                    Inject("hover", hover, px(0), py(0), 0, o.PointerId);
                }
                for (int i = 0; i <= strokeSamples; i++)
                {
                    double u = (double)i / strokeSamples;
                    uint pressure = (uint)Math.Round(1024 * (0.2 + 0.6 * Math.Sin(Math.PI * u)));
                    uint flags = FLAG_INRANGE | FLAG_INCONTACT | FLAG_FIRSTBUTTON | (i == 0 ? FLAG_DOWN : FLAG_UPDATE);
                    WaitUntil(next); next += period;
                    Inject("stroke", flags, px(u), py(u), pressure, o.PointerId);
                }
                WaitUntil(next); next += period;
                Inject("stroke", FLAG_INRANGE | FLAG_UP, px(1), py(1), 0, o.PointerId);
            }
            WaitUntil(next); next += period;
            Inject("leave", FLAG_UPDATE, (int)cx, (int)cy, 0, o.PointerId);
        }
        finally
        {
            timeEndPeriod(1);
            DestroySyntheticPointerDevice(device);
            File.WriteAllText(outPath, log.ToString());
        }
        return 0;
    }

    // Hovers once after a stop without touching the window. A stopped
    // application does not answer the messages ShowWindow and
    // SetForegroundWindow send, so Run's window setup hung the runner when it
    // ran after a stop (winstall1, 2026-12-13). The synthetic input reaches the
    // window under the pointer, so this returns without sending when another
    // process is in front.
    public static string HoverOnce(IntPtr hwnd, string outPath, double seconds, double rateHz)
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetThreadExecutionState(0x80000000u | 0x2u | 0x1u);
        log = new StringBuilder();
        log.AppendFormat("# frequency={0}\n", Stopwatch.Frequency);
        log.Append("qpc,phase,flags,x,y,pressure,tilt_x,tilt_y,ok,error\n");
        uint targetPid = 0;
        GetWindowThreadProcessId(hwnd, out targetPid);
        bool appInFront;
        string foreground = ForegroundText(hwnd, targetPid, out appInFront);
        RECT rect;
        POINT origin = new POINT();
        if (!GetClientRect(hwnd, out rect) || !ClientToScreen(hwnd, ref origin))
            return "cannot read the target window's client area";
        int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
        double cx = origin.X + 0.42 * width, cy = origin.Y + 0.5 * height;
        double ax = 0.16 * width, ay = 0.11 * height;
        log.AppendFormat("# client={0},{1},{2},{3}\n", origin.X, origin.Y, width, height);
        // A stopped application can lose the activation, and Windows then
        // reports the desktop window (dwm) as the foreground window, or puts a
        // ghost window owned by dwm over the hung one (winstall1). The input
        // reaches the window at the injected point, so that window's process
        // is the check this hover needs; a ghost window stands for the target
        // window below it.
        POINT target = new POINT();
        target.X = (int)Math.Round(cx);
        target.Y = (int)Math.Round(cy);
        IntPtr under = WindowFromPoint(target);
        uint underPid = 0;
        if (under != IntPtr.Zero) GetWindowThreadProcessId(under, out underPid);
        StringBuilder underName = new StringBuilder(128);
        if (under != IntPtr.Zero) GetClassNameW(under, underName, underName.Capacity);
        string underClass = underName.ToString();
        if (under == IntPtr.Zero || (underPid != targetPid && underClass != "Ghost"))
            return string.Format("not under the pointer: point_pid={0} point_class={1} foreground={2}",
                underPid, underClass, foreground);
        device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
        if (device == IntPtr.Zero)
            return "CreateSyntheticPointerDevice failed: " + Marshal.GetLastWin32Error();
        timeBeginPeriod(1);
        try
        {
            long period = (long)(Stopwatch.Frequency / rateHz);
            long next = Stopwatch.GetTimestamp();
            int samples = (int)(seconds * rateHz);
            for (int i = 0; i < samples; i++)
            {
                double t = 2 * Math.PI * (i / rateHz) / 2.5;
                WaitUntil(next); next += period;
                Inject("hover", FLAG_INRANGE | FLAG_UPDATE, (int)Math.Round(cx + ax * Math.Sin(t)),
                       (int)Math.Round(cy + ay * Math.Sin(2 * t)), 0, 0);
            }
            WaitUntil(next); next += period;
            Inject("leave", FLAG_UPDATE, (int)cx, (int)cy, 0, 0);
        }
        finally
        {
            timeEndPeriod(1);
            DestroySyntheticPointerDevice(device);
            File.WriteAllText(outPath, log.ToString());
        }
        return string.Format("sent: point_pid={0} point_class={1} foreground={2}", underPid, underClass, foreground);
    }

    // Drags the pen from a quarter to three quarters of the client area in
    // both axes. The UI check uses it with the rectangle selection tool so
    // the selection actions panel appears without a mouse press, which stops
    // the screen check when it follows pen input on the same canvas. It
    // repeats the figure-eight hover and the gap hover that Run sends before
    // the first stroke, so the selection drag reaches the canvas the same way
    // the measurement line does.
    public static string SelectionDrag(IntPtr hwnd, string outPath)
    {
        RECT rect;
        POINT origin = new POINT();
        if (!GetClientRect(hwnd, out rect) || !ClientToScreen(hwnd, ref origin))
            return "cannot read the target window's client area";
        int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
        return SelectionDrag(hwnd, outPath,
            (int)Math.Round(origin.X + 0.25 * width), (int)Math.Round(origin.Y + 0.25 * height),
            (int)Math.Round(origin.X + 0.75 * width), (int)Math.Round(origin.Y + 0.75 * height));
    }

    // Drags the pen between two screen points. A run that makes its selection
    // with the pen gives the rectangle to confirm, for example the bottom
    // right corner of the page that the capture tool finds, so the selection
    // outline stays out of the trajectory.
    public static string SelectionDrag(IntPtr hwnd, string outPath, int fromX, int fromY, int toX, int toY)
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetThreadExecutionState(0x80000000u | 0x2u | 0x1u);
        log = new StringBuilder();
        log.AppendFormat("# frequency={0}\n", Stopwatch.Frequency);
        log.Append("qpc,phase,flags,x,y,pressure,tilt_x,tilt_y,ok,error\n");
        SetForegroundWindow(hwnd);
        Thread.Sleep(500);
        string foreground = EnsureForeground(hwnd);
        RECT rect;
        POINT origin = new POINT();
        if (!GetClientRect(hwnd, out rect) || !ClientToScreen(hwnd, ref origin))
            return "cannot read the target window's client area";
        int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
        double x0 = fromX, y0 = fromY;
        double x1 = toX, y1 = toY;
        log.AppendFormat("# client={0},{1},{2},{3}\n", origin.X, origin.Y, width, height);
        log.AppendFormat("# rect={0},{1},{2},{3}\n", fromX, fromY, toX, toY);
        Options o = new Options();
        double cx = origin.X + o.CenterX * width, cy = origin.Y + o.CenterY * height;
        double ax = o.SpanX * width, ay = o.SpanY * height;
        device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
        if (device == IntPtr.Zero)
            return "CreateSyntheticPointerDevice failed: " + Marshal.GetLastWin32Error();
        timeBeginPeriod(1);
        try
        {
            long period = (long)(Stopwatch.Frequency / o.RateHz);
            long next = Stopwatch.GetTimestamp();
            uint hover = FLAG_INRANGE | FLAG_UPDATE;

            // Hover: the measurement line's figure-eight at the same period.
            int hoverSamples = (int)(o.HoverSeconds * o.RateHz);
            for (int i = 0; i < hoverSamples; i++)
            {
                double t = 2 * Math.PI * (i / o.RateHz) / o.HoverPeriodSeconds;
                WaitUntil(next); next += period;
                Inject("hover", hover, (int)Math.Round(cx + ax * Math.Sin(t)),
                       (int)Math.Round(cy + ay * 0.5 * Math.Sin(2 * t)), 0, o.PointerId);
            }

            // The same gap hover at the press point before the first contact.
            int gapSamples = (int)(o.GapSeconds * o.RateHz);
            for (int i = 0; i < gapSamples; i++)
            {
                WaitUntil(next); next += period;
                Inject("hover", hover, (int)Math.Round(x0), (int)Math.Round(y0), 0, o.PointerId);
            }

            const int samples = 48;
            for (int i = 0; i <= samples; i++)
            {
                double u = (double)i / samples;
                int x = (int)Math.Round(x0 + (x1 - x0) * u);
                int y = (int)Math.Round(y0 + (y1 - y0) * u);
                uint pressure = (uint)Math.Round(1024 * (0.4 + 0.2 * Math.Sin(Math.PI * u)));
                uint flags = FLAG_INRANGE | FLAG_INCONTACT | FLAG_FIRSTBUTTON |
                             (i == 0 ? FLAG_DOWN : FLAG_UPDATE);
                WaitUntil(next); next += period;
                Inject("select", flags, x, y, pressure, o.PointerId);
            }
            WaitUntil(next); next += period;
            Inject("up", FLAG_INRANGE | FLAG_UP,
                   (int)Math.Round(x1), (int)Math.Round(y1), 0, o.PointerId);
        }
        finally
        {
            timeEndPeriod(1);
            DestroySyntheticPointerDevice(device);
            File.WriteAllText(outPath, log.ToString());
        }
        return "foreground=" + foreground + " drag=" + (int)Math.Round(x0) + "," + (int)Math.Round(y0) +
               "-" + (int)Math.Round(x1) + "," + (int)Math.Round(y1);
    }

    // Draws one stroke for the UI check: pressure rises from 0.1 to 1.0 and
    // x tilt from -30 to +30 degrees, so the check sees the ranges a real pen
    // produces. Returns the foreground facts, or an error message.
    public static string CheckStroke(IntPtr hwnd, string outPath)
    {
        return CheckStroke(hwnd, outPath, true);
    }

    // maximize=false draws in the window's current place, so a capture of the
    // same client area shows the stroke where the check looks for it.
    public static string CheckStroke(IntPtr hwnd, string outPath, bool maximize)
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetThreadExecutionState(0x80000000u | 0x2u | 0x1u);
        log = new StringBuilder();
        log.AppendFormat("# frequency={0}\n", Stopwatch.Frequency);
        log.Append("qpc,phase,flags,x,y,pressure,tilt_x,tilt_y,ok,error\n");
        if (maximize) ShowWindow(hwnd, SW_MAXIMIZE);
        SetForegroundWindow(hwnd);
        Thread.Sleep(500);
        string foreground = EnsureForeground(hwnd);
        RECT rect;
        POINT origin = new POINT();
        if (!GetClientRect(hwnd, out rect) || !ClientToScreen(hwnd, ref origin))
            return "cannot read the target window's client area";
        int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
        log.AppendFormat("# client={0},{1},{2},{3}\n", origin.X, origin.Y, width, height);
        device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
        if (device == IntPtr.Zero)
            return "CreateSyntheticPointerDevice failed: " + Marshal.GetLastWin32Error();
        timeBeginPeriod(1);
        try
        {
            const int samples = 180;
            const double rateHz = 240;
            long period = (long)(Stopwatch.Frequency / rateHz);
            long next = Stopwatch.GetTimestamp();
            double y = origin.Y + 0.5 * height;
            double x0 = origin.X + 0.2 * width, x1 = origin.X + 0.8 * width;
            uint mask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
            Inject("hover", FLAG_INRANGE | FLAG_UPDATE, (int)Math.Round(x0), (int)Math.Round(y), 0, 0, 0, mask, 0);
            for (int i = 0; i <= samples; i++)
            {
                double u = (double)i / samples;
                int x = (int)Math.Round(x0 + (x1 - x0) * u);
                uint pressure = (uint)Math.Round(1024 * (0.1 + 0.9 * Math.Sin(Math.PI * u)));
                int tiltX = (int)Math.Round(-30 + 60 * u);
                uint flags = FLAG_INRANGE | FLAG_INCONTACT | FLAG_FIRSTBUTTON | (i == 0 ? FLAG_DOWN : FLAG_UPDATE);
                WaitUntil(next); next += period;
                Inject("stroke", flags, x, (int)Math.Round(y), pressure, tiltX, 0, mask, 0);
            }
            WaitUntil(next); next += period;
            Inject("up", FLAG_INRANGE | FLAG_UP, (int)Math.Round(x1), (int)Math.Round(y), 0, 0, 0, mask, 0);
        }
        finally
        {
            timeEndPeriod(1);
            DestroySyntheticPointerDevice(device);
            File.WriteAllText(outPath, log.ToString());
        }
        return foreground;
    }
}
