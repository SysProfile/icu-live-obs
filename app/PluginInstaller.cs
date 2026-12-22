using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32;

namespace IcuLiveObs;

// Copia el plugin que viene dentro del paquete (carpeta plugin\icu-live, junto al .exe) a la carpeta de plugins de OBS.
// MSIX no ejecuta nada al instalarse ni al desinstalarse, así que la copia la hace la app cuando el usuario carga una clave
// y cada vez que se abre (si la Store la actualizó, la versión del paquete es más nueva que la copiada).
public static class PluginInstaller
{
    public static string Dest => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "obs-studio", "plugins", "icu-live");
    private static string Source => Path.Combine(AppContext.BaseDirectory, "plugin", "icu-live");

    // Versión del plugin que trae el paquete (plugin\version.txt)
    public static string PackagedVersion => ReadVersion(Path.Combine(AppContext.BaseDirectory, "plugin", "version.txt"));

    // Versión copiada en la carpeta de OBS ("" si no está; "?" si está pero vino del instalador viejo, sin version.txt)
    public static string InstalledVersion
    {
        get
        {
            if (!File.Exists(Path.Combine(Dest, "bin", "64bit", "icu-live.dll"))) return "";
            string v = ReadVersion(Path.Combine(Dest, "version.txt"));
            return v == "" ? "?" : v;
        }
    }

    public static bool NeedsCopy
    {
        get
        {
            string inst = InstalledVersion, pkg = PackagedVersion;
            if (pkg == "") return false;
            return inst == "" || inst == "?" || CompareVersions(pkg, inst) > 0;
        }
    }

    // Carpeta de OBS Studio si está instalado (el instalador oficial deja la ruta en el registro)
    public static string? ObsFolder()
    {
        foreach (var view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
        {
            using var hk = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view).OpenSubKey(@"SOFTWARE\OBS Studio");
            if (hk?.GetValue("") is string p && File.Exists(Path.Combine(p, "bin", "64bit", "obs64.exe"))) return p;
        }
        string def = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "obs-studio");
        return File.Exists(Path.Combine(def, "bin", "64bit", "obs64.exe")) ? def : null;
    }

    public static bool ObsRunning() => Process.GetProcessesByName("obs64").Length > 0;

    // Copia todo el plugin. Con OBS abierto la DLL está en uso: hay que cerrarlo antes (lo controla quien llama).
    public static void Copy()
    {
        if (!Directory.Exists(Source)) throw new InvalidOperationException("El paquete no trae el plugin (falta la carpeta plugin\\icu-live).");
        Directory.CreateDirectory(Dest);
        foreach (string file in Directory.GetFiles(Source, "*", SearchOption.AllDirectories))
        {
            string rel = Path.GetRelativePath(Source, file);
            string target = Path.Combine(Dest, rel);
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Copy(file, target, true);
        }
        File.WriteAllText(Path.Combine(Dest, "version.txt"), PackagedVersion, new UTF8Encoding(false));
        // Qué paquete lo instaló: si se desinstala la app, el plugin lo ve y no se carga (MSIX no deja borrar la copia)
        string family = CurrentPackageFamily();
        string marker = Path.Combine(Dest, "package.txt");
        if (family != "") File.WriteAllText(marker, family, new UTF8Encoding(false));
        else if (File.Exists(marker)) File.Delete(marker);
    }

    // El instalador anterior (Inno Setup, hasta la 1.4.0) deja su desinstalador en la carpeta del plugin
    public static bool HasOldInstaller => File.Exists(Path.Combine(Dest, "unins000.exe"));

    // Corre el desinstalador anterior en silencio (Windows pide permiso de administrador). true si terminó bien.
    public static bool RunOldUninstaller()
    {
        try
        {
            using var p = Process.Start(new ProcessStartInfo(Path.Combine(Dest, "unins000.exe"), "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART")
            {
                UseShellExecute = true,
                Verb = "runas",
            });
            if (p == null) return false;
            p.WaitForExit();
            // Inno copia el desinstalador a una carpeta temporal y termina enseguida: se espera a que borre los archivos
            for (int i = 0; i < 60 && HasOldInstaller; i++) Thread.Sleep(500);
            return !HasOldInstaller;
        }
        catch (System.ComponentModel.Win32Exception)
        {
            return false; // el usuario no dio permiso
        }
    }

    // Saca el plugin de la carpeta de OBS (botón «Quitar el plugin»)
    public static void Remove()
    {
        if (Directory.Exists(Dest)) Directory.Delete(Dest, true);
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetCurrentPackageFamilyName(ref int length, StringBuilder? name);

    // Familia del paquete MSIX ("" si la app no corre desde un paquete, por ejemplo al depurarla)
    public static string CurrentPackageFamily()
    {
        int len = 0;
        if (GetCurrentPackageFamilyName(ref len, null) != 122 /* ERROR_INSUFFICIENT_BUFFER */) return "";
        var sb = new StringBuilder(len);
        return GetCurrentPackageFamilyName(ref len, sb) == 0 ? sb.ToString() : "";
    }

    private static string ReadVersion(string path)
    {
        try { return File.Exists(path) ? File.ReadAllText(path).Trim() : ""; }
        catch { return ""; }
    }

    public static int CompareVersions(string a, string b)
    {
        int[] pa = Parts(a), pb = Parts(b);
        for (int i = 0; i < 4; i++)
            if (pa[i] != pb[i]) return pa[i].CompareTo(pb[i]);
        return 0;
    }

    private static int[] Parts(string v)
    {
        var p = new int[4];
        var s = v.Split('.');
        for (int i = 0; i < Math.Min(4, s.Length); i++) int.TryParse(s[i], out p[i]);
        return p;
    }
}
