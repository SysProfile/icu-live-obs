using System.Diagnostics;

namespace IcuLiveObs;

// Ventana única: estado de OBS y del plugin, las claves guardadas y el campo para agregar una.
public sealed class MainForm : Form
{
    private static readonly Color Bg = Color.FromArgb(5, 8, 7);
    private static readonly Color Panel = Color.FromArgb(11, 21, 17);
    private static readonly Color Line = Color.FromArgb(34, 56, 44);
    private static readonly Color Ink = Color.FromArgb(238, 245, 241);
    private static readonly Color Muted = Color.FromArgb(159, 179, 168);
    private static readonly Color Accent = Color.FromArgb(63, 242, 154);
    private static readonly Color Warn = Color.FromArgb(241, 196, 15);
    private static readonly Color Bad = Color.FromArgb(255, 107, 120);

    private readonly Label lblObs = new(), lblPlugin = new(), lblMsg = new();
    private readonly Button btnInstall = new(), btnAdd = new(), btnRemoveKey = new();
    private readonly TextBox txtKey = new();
    private readonly ListView lstKeys = new();
    private List<SavedKey> keys = [];

    public MainForm()
    {
        Text = "ICU.Live para OBS";
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        BackColor = Bg;
        ForeColor = Ink;
        Font = new Font("Segoe UI", 10f);
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(640, 622);

        var title = new Label { Text = "ICU.Live para OBS", Font = new Font("Segoe UI Semibold", 20f), ForeColor = Ink, AutoSize = true, Location = new Point(24, 18) };
        var sub = new Label
        {
            Text = "Guardá la clave de tu consulta y el plugin queda listo en OBS Studio.",
            ForeColor = Muted, AutoSize = true, Location = new Point(26, 60),
        };

        // Estado
        var pState = MakePanel(new Rectangle(24, 96, 592, 118), "Estado");
        lblObs.SetBounds(16, 36, 560, 24);
        lblPlugin.SetBounds(16, 62, 400, 24);
        Style(btnInstall, true);
        btnInstall.SetBounds(416, 72, 160, 34);
        btnInstall.Click += (_, _) => TryInstall(true);
        foreach (var l in new[] { lblObs, lblPlugin }) l.ForeColor = Ink;
        pState.Controls.AddRange([lblObs, lblPlugin, btnInstall]);

        // Claves
        var pKeys = MakePanel(new Rectangle(24, 228, 592, 196), "Claves guardadas");
        lstKeys.SetBounds(16, 36, 560, 106);
        lstKeys.View = View.Details;
        lstKeys.FullRowSelect = true;
        lstKeys.HeaderStyle = ColumnHeaderStyle.Nonclickable;
        lstKeys.BackColor = Bg;
        lstKeys.ForeColor = Ink;
        lstKeys.BorderStyle = BorderStyle.FixedSingle;
        lstKeys.OwnerDraw = true;
        lstKeys.Columns.Add("Consulta", 210);
        lstKeys.Columns.Add("Canal", 230);
        lstKeys.Columns.Add("Termina en", 110);
        // La última columna llega hasta el borde: si no, el resto del encabezado queda en blanco (lo dibuja Windows)
        lstKeys.HandleCreated += (_, _) => lstKeys.Columns[2].Width = -2;
        lstKeys.Resize += (_, _) => lstKeys.Columns[2].Width = -2;
        lstKeys.DrawColumnHeader += (_, e) =>
        {
            using var b = new SolidBrush(Panel);
            e.Graphics.FillRectangle(b, e.Bounds);
            TextRenderer.DrawText(e.Graphics, e.Header?.Text, Font, Rectangle.Inflate(e.Bounds, -6, 0), Muted, TextFormatFlags.VerticalCenter | TextFormatFlags.Left);
        };
        lstKeys.DrawItem += (_, _) => { };
        lstKeys.DrawSubItem += (_, e) =>
        {
            bool sel = e.Item?.Selected == true;
            using var b = new SolidBrush(sel ? Color.FromArgb(22, 56, 40) : Bg);
            e.Graphics.FillRectangle(b, e.Bounds);
            TextRenderer.DrawText(e.Graphics, e.SubItem?.Text, Font, Rectangle.Inflate(e.Bounds, -6, 0), sel ? Accent : Ink,
                TextFormatFlags.VerticalCenter | TextFormatFlags.Left | TextFormatFlags.EndEllipsis);
        };
        lstKeys.SelectedIndexChanged += (_, _) => btnRemoveKey.Enabled = lstKeys.SelectedItems.Count > 0;
        Style(btnRemoveKey, false);
        btnRemoveKey.Text = "Quitar la clave";
        btnRemoveKey.SetBounds(436, 150, 140, 32);
        btnRemoveKey.Enabled = false;
        btnRemoveKey.Click += (_, _) => RemoveSelectedKey();
        var keysHint = new Label
        {
            Text = "Con una sola, OBS la usa directamente. Con más, elegís el canal.",
            ForeColor = Muted, AutoSize = true, Location = new Point(16, 156),
        };
        pKeys.Controls.AddRange([lstKeys, btnRemoveKey, keysHint]);

        // Agregar
        var pAdd = MakePanel(new Rectangle(24, 438, 592, 164), "Agregar una clave");
        txtKey.SetBounds(16, 40, 400, 30);
        txtKey.BackColor = Bg;
        txtKey.ForeColor = Ink;
        txtKey.BorderStyle = BorderStyle.FixedSingle;
        txtKey.UseSystemPasswordChar = true;
        txtKey.PlaceholderText = "Pegá la clave de la consulta";
        txtKey.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; _ = AddKeyAsync(); } };
        Style(btnAdd, true);
        btnAdd.Text = "Validar y agregar";
        btnAdd.SetBounds(426, 38, 150, 34);
        btnAdd.Click += async (_, _) => await AddKeyAsync();
        // Dos renglones: los mensajes no se cortan
        lblMsg.SetBounds(16, 78, 560, 44);
        lblMsg.ForeColor = Muted;
        var help = new LinkLabel
        {
            Text = "La clave se crea en el panel: icu.live/admin → Integración → Acceso remoto.",
            AutoSize = true, Location = new Point(16, 128), LinkColor = Accent, ActiveLinkColor = Ink, VisitedLinkColor = Accent,
            ForeColor = Muted,
        };
        help.LinkArea = new LinkArea(help.Text.IndexOf("icu.live/admin"), "icu.live/admin".Length);
        help.LinkClicked += (_, _) => Process.Start(new ProcessStartInfo("https://icu.live/admin/") { UseShellExecute = true });
        pAdd.Controls.AddRange([txtKey, btnAdd, lblMsg, help]);

        Controls.AddRange([title, sub, pState, pKeys, pAdd]);
        Shown += (_, _) =>
        {
            LoadKeys();
            RefreshState();
            // Si la Store actualizó la app, la copia en OBS quedó vieja: se pone al día al abrir
            if (PluginInstaller.NeedsCopy && (keys.Count > 0 || PluginInstaller.InstalledVersion != "")) TryInstall(false);
            if (keys.Count == 0) txtKey.Focus();
        };
    }

    private Panel MakePanel(Rectangle r, string caption)
    {
        var p = new Panel { Bounds = r, BackColor = Panel };
        p.Paint += (_, e) =>
        {
            using var pen = new Pen(Line);
            e.Graphics.DrawRectangle(pen, 0, 0, p.Width - 1, p.Height - 1);
        };
        p.Controls.Add(new Label
        {
            Text = caption.ToUpperInvariant(), ForeColor = Accent, AutoSize = true, Location = new Point(14, 10),
            Font = new Font("Segoe UI Semibold", 9f),
        });
        return p;
    }

    private void Style(Button b, bool primary)
    {
        b.FlatStyle = FlatStyle.Flat;
        b.FlatAppearance.BorderSize = 1;
        b.FlatAppearance.BorderColor = primary ? Accent : Line;
        b.BackColor = primary ? Accent : Panel;
        b.ForeColor = primary ? Color.FromArgb(3, 32, 20) : Ink;
        b.Font = new Font("Segoe UI Semibold", 10f);
        b.Cursor = Cursors.Hand;
        b.EnabledChanged += (_, _) =>
        {
            b.BackColor = !b.Enabled ? Panel : primary ? Accent : Panel;
            b.ForeColor = !b.Enabled ? Muted : primary ? Color.FromArgb(3, 32, 20) : Ink;
            b.FlatAppearance.BorderColor = !b.Enabled ? Line : primary ? Accent : Line;
        };
        // Deshabilitado, Windows ignora ForeColor y pone un gris que sobre el fondo oscuro no se lee: el texto se dibuja encima
        b.Paint += (_, e) =>
        {
            if (b.Enabled) return;
            e.Graphics.Clear(Panel);
            using var pen = new Pen(Line);
            e.Graphics.DrawRectangle(pen, 0, 0, b.Width - 1, b.Height - 1);
            TextRenderer.DrawText(e.Graphics, b.Text, b.Font, b.ClientRectangle, Color.FromArgb(111, 132, 120),
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        };
    }

    private void LoadKeys()
    {
        keys = KeyStore.Load();
        lstKeys.Items.Clear();
        foreach (var k in keys)
        {
            string channel = k.Channel + (k.Handle != "" && k.Handle != k.Channel ? $" ({k.Handle})" : "");
            lstKeys.Items.Add(new ListViewItem([k.Name == "" ? "Sin nombre" : k.Name, channel, "…" + k.Hint]) { Tag = k.Id });
        }
        btnRemoveKey.Enabled = false;
    }

    private void RefreshState()
    {
        string? obs = PluginInstaller.ObsFolder();
        lblObs.Text = obs != null ? $"OBS Studio: instalado ({obs})" : "OBS Studio: no lo encontré en esta PC (el plugin igual se puede copiar)";
        lblObs.ForeColor = obs != null ? Ink : Warn;

        string inst = PluginInstaller.InstalledVersion, pkg = PluginInstaller.PackagedVersion;
        if (inst == "")
        {
            lblPlugin.Text = keys.Count == 0 ? "Plugin: se instala al agregar la primera clave" : "Plugin: no instalado";
            lblPlugin.ForeColor = keys.Count == 0 ? Muted : Warn;
            btnInstall.Text = "Instalar el plugin";
        }
        else if (PluginInstaller.NeedsCopy)
        {
            lblPlugin.Text = inst == "?" ? $"Plugin: hay una versión anterior; esta app trae la {pkg}" : $"Plugin: versión {inst}; esta app trae la {pkg}";
            lblPlugin.ForeColor = Warn;
            btnInstall.Text = "Actualizar el plugin";
        }
        else
        {
            lblPlugin.Text = $"Plugin: instalado, versión {inst}";
            lblPlugin.ForeColor = Accent;
        }
        btnInstall.Visible = PluginInstaller.NeedsCopy && (keys.Count > 0 || inst != "");
    }

    private async Task AddKeyAsync()
    {
        string key = txtKey.Text.Trim();
        if (key == "")
        {
            ShowMsg("Pegá la clave de la consulta.", Warn);
            return;
        }
        btnAdd.Enabled = false;
        txtKey.Enabled = false;
        ShowMsg("Validando la clave…", Muted);
        var r = await ApiClient.ValidateAsync(key);
        btnAdd.Enabled = true;
        txtKey.Enabled = true;
        if (!r.Ok)
        {
            ShowMsg(r.Message, Bad);
            txtKey.Focus();
            return;
        }
        // La misma clave, o la nueva de una consulta ya cargada, reemplaza a la anterior: las fuentes de OBS siguen andando
        var existing = keys.FirstOrDefault(k => KeyStore.Unprotect(k.Enc) == key)
                       ?? keys.FirstOrDefault(k => k.Name == r.Name && k.Channel == r.Channel && k.Handle == r.Handle);
        var entry = existing ?? new SavedKey { Id = KeyStore.NewId() };
        entry.Name = r.Name;
        entry.Channel = r.Channel;
        entry.Handle = r.Handle;
        entry.Hint = key.Length > 4 ? key[^4..] : key;
        entry.Enc = KeyStore.Protect(key);
        if (existing == null) keys.Add(entry);
        try
        {
            KeyStore.Save(keys);
        }
        catch (Exception ex)
        {
            ShowMsg("No se pudo guardar la clave: " + ex.Message, Bad);
            return;
        }
        txtKey.Clear();
        LoadKeys();
        ShowMsg(existing == null ? $"Clave agregada: {r.Name} ({r.Channel})." : $"Clave actualizada: {r.Name} ({r.Channel}).", Accent);
        if (PluginInstaller.NeedsCopy) TryInstall(true);
        RefreshState();
    }

    private void RemoveSelectedKey()
    {
        if (lstKeys.SelectedItems.Count == 0) return;
        string id = (string)lstKeys.SelectedItems[0].Tag!;
        var k = keys.First(x => x.Id == id);
        if (MessageBox.Show(this, $"¿Quitar la clave de «{k.Name}» ({k.Channel})?\n\nLas fuentes de OBS que la usan dejan de mostrar datos.",
                "Quitar la clave", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
        keys.Remove(k);
        KeyStore.Save(keys);
        LoadKeys();
        RefreshState();
        ShowMsg("Clave quitada.", Muted);
    }

    // Copia el plugin a OBS; con OBS abierto pide cerrarlo (la DLL está en uso)
    private void TryInstall(bool userAction)
    {
        while (PluginInstaller.ObsRunning())
        {
            var res = MessageBox.Show(this,
                "OBS está abierto. Para " + (PluginInstaller.InstalledVersion == "" ? "instalar" : "actualizar") +
                " el plugin, cerralo y tocá «Reintentar».", "ICU.Live para OBS", MessageBoxButtons.RetryCancel, MessageBoxIcon.Information);
            if (res != DialogResult.Retry)
            {
                RefreshState();
                return;
            }
        }
        try
        {
            bool first = PluginInstaller.InstalledVersion == "";
            PluginInstaller.Copy();
            ShowMsg(first ? "Plugin instalado: abrí OBS y agregá una fuente «ICU.Live»." : $"Plugin actualizado a la versión {PluginInstaller.PackagedVersion}.", Accent);
        }
        catch (UnauthorizedAccessException)
        {
            // El instalador anterior (Inno Setup) lo copió como administrador: se ofrece desinstalarlo y se vuelve a copiar
            if (PluginInstaller.HasOldInstaller)
            {
                var res = MessageBox.Show(this,
                    "El plugin lo instaló el instalador anterior, como administrador, y esta app no puede reemplazarlo.\n\n" +
                    "¿Lo desinstalo ahora? Windows te va a pedir permiso; después se instala la versión de esta app. No hace falta desinstalar nada desde Configuración.",
                    "ICU.Live para OBS", MessageBoxButtons.YesNo, MessageBoxIcon.Question);
                if (res == DialogResult.Yes && PluginInstaller.RunOldUninstaller())
                {
                    TryInstall(userAction);
                    return;
                }
                ShowMsg("Falta desinstalar el plugin anterior: abrí esta app de nuevo y aceptá desinstalarlo.", Warn);
            }
            else
            {
                ShowMsg($"Sin permiso para escribir en {PluginInstaller.Dest}: lo copió otro usuario de Windows.", Bad);
            }
        }
        catch (IOException ex)
        {
            ShowMsg("No se pudo copiar el plugin: " + ex.Message, Bad);
        }
        RefreshState();
    }

    private void ShowMsg(string text, Color color)
    {
        lblMsg.Text = text;
        lblMsg.ForeColor = color;
    }
}
