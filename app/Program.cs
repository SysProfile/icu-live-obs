using System.Diagnostics;
using System.Runtime.InteropServices;

namespace IcuLiveObs;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        // Una sola ventana: si ya está abierta (por ejemplo, el plugin la abre con icu-live-obs:), no se abre otra
        using var single = new Mutex(true, @"Local\ICU.Live.OBS", out bool first);
        if (!first)
        {
            ShowRunningWindow();
            return;
        }
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm());
    }

    // Trae al frente la ventana que ya estaba abierta (también si estaba minimizada)
    private static void ShowRunningWindow()
    {
        using var me = Process.GetCurrentProcess();
        foreach (var p in Process.GetProcessesByName(me.ProcessName))
        {
            if (p.Id == me.Id || p.SessionId != me.SessionId || p.MainWindowHandle == IntPtr.Zero) continue;
            if (IsIconic(p.MainWindowHandle)) ShowWindow(p.MainWindowHandle, SwRestore);
            SetForegroundWindow(p.MainWindowHandle);
            return;
        }
    }

    private const int SwRestore = 9;
    [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr hWnd);
    [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr hWnd, int cmd);
    [DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr hWnd);
}
