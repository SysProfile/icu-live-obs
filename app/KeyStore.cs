using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace IcuLiveObs;

// Una clave de consulta de la API (cdn.icu.live/v1), guardada cifrada para el usuario de Windows (DPAPI).
public sealed class SavedKey
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";      // el nombre de la consulta (el que se le puso en el panel)
    public string Channel { get; set; } = "";
    public string Handle { get; set; } = "";
    public string Hint { get; set; } = "";      // los últimos 4 caracteres, para reconocerla
    public string Enc { get; set; } = "";       // la clave cifrada con DPAPI (usuario actual), en base64
}

// Las claves van en C:\ProgramData\ICU.Live\obs\keys-<SID>.json y no en AppData: lo que una app MSIX escribe en AppData
// queda en su carpeta virtual y OBS (que no está en el paquete) no lo vería. Cada usuario de Windows tiene su archivo y
// las claves solo las puede descifrar ese usuario. El plugin lee el mismo archivo (ver icu-live-source.cpp, app_keys).
public static class KeyStore
{
    public static string Folder => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "ICU.Live", "obs");

    public static string FilePath
    {
        get
        {
            string sid = WindowsIdentity.GetCurrent().User?.Value ?? "default";
            return Path.Combine(Folder, $"keys-{sid}.json");
        }
    }

    // Mismo texto de descripción que usaba el plugin al cifrar (no cambia el resultado, solo lo identifica)
    private static readonly byte[] NoEntropy = [];

    public static List<SavedKey> Load()
    {
        try
        {
            if (!File.Exists(FilePath)) return [];
            var root = JsonNode.Parse(File.ReadAllText(FilePath, Encoding.UTF8)) as JsonObject;
            var list = new List<SavedKey>();
            foreach (var n in root?["keys"] as JsonArray ?? [])
            {
                if (n is not JsonObject o) continue;
                list.Add(new SavedKey
                {
                    Id = (string?)o["id"] ?? "",
                    Name = (string?)o["name"] ?? "",
                    Channel = (string?)o["channel"] ?? "",
                    Handle = (string?)o["handle"] ?? "",
                    Hint = (string?)o["hint"] ?? "",
                    Enc = (string?)o["enc"] ?? "",
                });
            }
            return list;
        }
        catch
        {
            return [];
        }
    }

    public static void Save(List<SavedKey> keys)
    {
        Directory.CreateDirectory(Folder);
        var arr = new JsonArray();
        foreach (var k in keys)
            arr.Add(new JsonObject
            {
                ["id"] = k.Id, ["name"] = k.Name, ["channel"] = k.Channel, ["handle"] = k.Handle,
                ["hint"] = k.Hint, ["enc"] = k.Enc,
            });
        var root = new JsonObject { ["version"] = 1, ["keys"] = arr };
        string tmp = FilePath + ".tmp";
        File.WriteAllText(tmp, root.ToJsonString(new JsonSerializerOptions { WriteIndented = true }), new UTF8Encoding(false));
        File.Move(tmp, FilePath, true);
    }

    public static string Protect(string key) =>
        Convert.ToBase64String(ProtectedData.Protect(Encoding.UTF8.GetBytes(key), NoEntropy, DataProtectionScope.CurrentUser));

    public static string? Unprotect(string enc)
    {
        try
        {
            return Encoding.UTF8.GetString(ProtectedData.Unprotect(Convert.FromBase64String(enc), NoEntropy, DataProtectionScope.CurrentUser));
        }
        catch
        {
            return null;
        }
    }

    public static string NewId() => Convert.ToHexString(RandomNumberGenerator.GetBytes(16)).ToLowerInvariant();
}
