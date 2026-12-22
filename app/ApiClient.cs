using System.Net;
using System.Net.Http.Headers;
using System.Text.Json.Nodes;

namespace IcuLiveObs;

// Valida una clave contra la API: GET https://cdn.icu.live/v1/channel con la cabecera X-API-Key (la misma consulta que
// hace el plugin). Con 200 devuelve el nombre de la consulta y el canal.
public static class ApiClient
{
    private const string ChannelUrl = "https://cdn.icu.live/v1/channel";
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(15) };

    static ApiClient()
    {
        Http.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("ICU.Live.OBS", Application.ProductVersion.Split('+')[0]));
    }

    public sealed record Result(bool Ok, string Message, string Name = "", string Channel = "", string Handle = "");

    public static async Task<Result> ValidateAsync(string key)
    {
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, ChannelUrl);
            req.Headers.Add("X-API-Key", key);
            using var res = await Http.SendAsync(req);
            string body = await res.Content.ReadAsStringAsync();
            if (res.StatusCode == HttpStatusCode.Unauthorized || res.StatusCode == HttpStatusCode.Forbidden)
                return new Result(false, "La clave no es válida. Revisá que esté completa y que la consulta siga activa en el panel.");
            if (res.StatusCode == (HttpStatusCode)429)
                return new Result(false, "Demasiadas consultas seguidas con esta clave. Probá de nuevo en un minuto.");
            if (!res.IsSuccessStatusCode)
                return new Result(false, $"La API respondió con un error ({(int)res.StatusCode}). Probá de nuevo en un rato.");
            var o = JsonNode.Parse(body) as JsonObject;
            return new Result(true, "", (string?)o?["name"] ?? "", (string?)o?["channel"] ?? "", (string?)o?["handle"] ?? "");
        }
        catch (TaskCanceledException)
        {
            return new Result(false, "La API no respondió a tiempo. Revisá la conexión a internet.");
        }
        catch (HttpRequestException)
        {
            return new Result(false, "No se pudo conectar con la API de ICU.Live. Revisá la conexión a internet.");
        }
    }
}
