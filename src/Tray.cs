using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

namespace RTXQuickSwitch
{
    internal sealed class Tray : ApplicationContext
    {
        private const string Title = "RTX QuickSwitch";
        private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private readonly Switch control;
        private readonly NotifyIcon tray = new NotifyIcon();
        private readonly ContextMenuStrip menu = new ContextMenuStrip();
        private readonly ToolStripMenuItem toggle = new ToolStripMenuItem();
        private readonly ToolStripMenuItem quality = new ToolStripMenuItem();
        private const string Prefs = @"HKEY_CURRENT_USER\Software\RTXQuickSwitch";
        private readonly ToolStripMenuItem generation = new ToolStripMenuItem();
        private readonly ToolStripMenuItem hideBorder = new ToolStripMenuItem();
        private readonly ToolStripMenuItem enableGeneration = new ToolStripMenuItem();
        private readonly ToolStripMenuItem generationStatus = new ToolStripMenuItem { Enabled = false };
        private readonly FrameGeneration frameGen = new FrameGeneration();
        private readonly ToolStripMenuItem language = new ToolStripMenuItem();
        private readonly ToolStripMenuItem russian = new ToolStripMenuItem("Русский");
        private readonly ToolStripMenuItem english = new ToolStripMenuItem("English");
        private readonly ToolStripMenuItem licenses = new ToolStripMenuItem();
        private readonly ToolStripMenuItem exit = new ToolStripMenuItem();
        private readonly ToolStripMenuItem targetRate = new ToolStripMenuItem();
        private int targetFps;
        private int factor = 2;
        private bool useGeneration;
        private readonly ToolStripMenuItem startup = new ToolStripMenuItem();
        private readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
        private readonly Icon on = MakeIcon(Color.FromArgb(53, 190, 70));
        private readonly Icon off = MakeIcon(Color.FromArgb(116, 124, 134));
        private readonly Icon unknown = MakeIcon(Color.DarkOrange);

        [DllImport("user32.dll")] private static extern bool DestroyIcon(IntPtr handle);
        private static Icon MakeIcon(Color fill)
        {
            using (var image = new Bitmap(32, 32))
            using (var g = Graphics.FromImage(image))
            using (var brush = new SolidBrush(fill))
            using (var pen = new Pen(Color.White, 2))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.FillEllipse(brush, 1, 1, 30, 30);
                g.DrawArc(pen, 8, 8, 16, 17, -60, 300);
                g.DrawLine(pen, 16, 5, 16, 16);
                IntPtr handle = image.GetHicon();
                try { using (var icon = Icon.FromHandle(handle)) return (Icon)icon.Clone(); }
                finally { DestroyIcon(handle); }
            }
        }

        private Tray(Switch control)
        {
            this.control = control;
            toggle.Click += delegate { Change(null); };
            menu.Items.Add(toggle);
            menu.Items.Add(quality);
            foreach (int level in new[] { 5, 1, 2, 3, 4 })
            {
                var item = new ToolStripMenuItem(level.ToString()) { Tag = level };
                item.Click += delegate { Change((int)item.Tag); };
                quality.DropDownItems.Add(item);
            }
            useGeneration = Object.Equals(Registry.GetValue(Prefs, "FrameGeneration", 0), 1);
            object saved = Registry.GetValue(Prefs, "FrameMultiplier", 2);
            if (saved is int && (int)saved >= 2 && (int)saved <= 4) factor = (int)saved;
            // Existing installations keep their manual multiplier until a mode is selected.
            string mode = Registry.GetValue(Prefs, "FrameOutput", null) as string;
            int n;
            if (mode != null && mode.StartsWith("fps ") && Int32.TryParse(mode.Substring(4), out n) && n >= 1 && n <= 1000)
                targetFps = n;
            else if (Int32.TryParse(mode, out n) && n >= 2 && n <= 4) factor = n;
            menu.Items.Add(generation);
            generation.DropDownItems.Add(enableGeneration);
            enableGeneration.Click += delegate { ConfigureGeneration(!useGeneration, factor, targetFps); };
            generation.DropDownItems.Add(new ToolStripSeparator());
            foreach (int value in new[] { 2, 3, 4 })
            {
                var item = new ToolStripMenuItem("×" + value) { Tag = value };
                item.Click += delegate { ConfigureGeneration(useGeneration, (int)item.Tag, 0); };
                generation.DropDownItems.Add(item);
            }
            generation.DropDownItems.Add(new ToolStripSeparator());
            targetRate.Click += delegate { ChooseTarget(); };
            generation.DropDownItems.Add(targetRate);
            hideBorder.Checked = Object.Equals(Registry.GetValue(Prefs, "HideCaptureBorder", 0), 1);
            hideBorder.Click += delegate
            {
                try
                {
                    bool hide = !hideBorder.Checked;
                    Registry.SetValue(Prefs, "HideCaptureBorder", hide ? 1 : 0);
                    hideBorder.Checked = hide;
                    RefreshState();
                }
                catch (Exception ex) { MessageBox.Show(ex.Message, Title); }
            };
            generation.DropDownItems.Add(hideBorder);
            generation.DropDownItems.Add(generationStatus);
            generation.DropDownOpening += delegate { RefreshState(); };
            menu.Items.Add(new ToolStripSeparator());
            startup.Click += delegate
            {
                try
                {
                    using (var key = Registry.CurrentUser.CreateSubKey(RunKey))
                    {
                        if (IsStartup()) key.DeleteValue(Title, false);
                        else key.SetValue(Title, StartupCommand());
                    }
                }
                catch (Exception ex) { MessageBox.Show(ex.Message, Title); }
            };
            menu.Items.Add(startup);
            language.DropDownItems.AddRange(new ToolStripItem[] { russian, english });
            russian.Click += delegate { SelectLanguage(false); };
            english.Click += delegate { SelectLanguage(true); };
            menu.Items.Add(language);
            licenses.Click += delegate { ShowLicenses(); };
            menu.Items.Add(licenses);
            exit.Click += delegate { ExitThread(); };
            menu.Items.Add(exit);
            ApplyLanguage();
            menu.Opening += delegate { RefreshState(); startup.Checked = IsStartup(); };
            tray.ContextMenuStrip = menu;
            tray.MouseClick += delegate(object sender, MouseEventArgs e)
            {
                if (e.Button == MouseButtons.Left) Change(null);
            };
            RefreshState();
            tray.Visible = true;
            timer.Interval = 5000;
            timer.Tick += delegate { RefreshState(); };
            timer.Start();
        }

        private void ApplyLanguage()
        {
            quality.Text = Language.Text("Качество VSR", "VSR quality");
            quality.DropDownItems[0].Text = Language.Text("Авто", "Auto");
            generation.Text = Language.Text("Генерация кадров · активное окно", "Frame generation · active window");
            enableGeneration.Text = Language.Text("Включать вместе с VSR", "Enable with VSR");
            hideBorder.Text = Language.Text("Скрывать жёлтую рамку", "Hide capture border");
            startup.Text = Language.Text("Запускать с Windows", "Start with Windows");
            licenses.Text = Language.Text("Лицензии", "Licenses");
            exit.Text = Language.Text("Выход", "Exit");
            language.Text = Language.Text("Язык", "Language");
            russian.Checked = !Language.English;
            english.Checked = Language.English;
        }

        private void ShowLicenses()
        {
            using (var form = new Form())
            {
                form.Text = Title + " · " + licenses.Text;
                form.StartPosition = FormStartPosition.CenterScreen;
                form.ClientSize = new Size(680, 440);
                var text = new TextBox { Multiline = true, ReadOnly = true, Dock = DockStyle.Fill,
                    ScrollBars = ScrollBars.Vertical, Text = "RTX QuickSwitch" + Environment.NewLine +
                    RuntimePayload.ReadNotice("AppLicense") + Environment.NewLine + "VsrSwitcher" + Environment.NewLine +
                    RuntimePayload.ReadNotice("VsrLicense") + Environment.NewLine +
                    "This application uses NVIDIA DLSS and NGX." + Environment.NewLine +
                    RuntimePayload.ReadNotice("NvidiaLicense") };
                form.Controls.Add(text);
                form.ShowDialog();
            }
        }

        private void SelectLanguage(bool useEnglish)
        {
            try { Language.Select(useEnglish); ApplyLanguage(); RefreshState(); }
            catch (Exception ex) { MessageBox.Show(ex.Message, Title); }
        }

        private void ChooseTarget()
        {
            using (var form = new Form())
            {
                form.Text = Language.Text("Целевой FPS", "Target FPS");
                form.FormBorderStyle = FormBorderStyle.FixedDialog;
                form.StartPosition = FormStartPosition.CenterScreen;
                form.AutoScaleMode = AutoScaleMode.Dpi;
                form.MinimizeBox = form.MaximizeBox = false;
                form.ClientSize = new Size(290, 96);
                var label = new Label { Left = 12, Top = 17, AutoSize = true,
                    Text = Language.Text("Кадров в секунду", "Frames per second") };
                var input = new NumericUpDown { Left = 176, Top = 14, Width = 100, Minimum = 1,
                    Maximum = 1000, Value = targetFps > 0 ? targetFps : 120 };
                var ok = new Button { Left = 115, Top = 54, Width = 76, Text = "OK", DialogResult = DialogResult.OK };
                var cancel = new Button { Left = 197, Top = 54, Width = 80,
                    Text = Language.Text("Отмена", "Cancel"), DialogResult = DialogResult.Cancel };
                form.Controls.AddRange(new Control[] { label, input, ok, cancel });
                form.AcceptButton = ok; form.CancelButton = cancel;
                form.Shown += delegate { input.Focus(); input.Select(0, input.Text.Length); };
                if (form.ShowDialog() == DialogResult.OK) ConfigureGeneration(useGeneration, factor, (int)input.Value);
            }
        }

        private static string StartupCommand() { return "\"" + Application.ExecutablePath + "\""; }
        private static bool IsStartup()
        {
            string value = Registry.GetValue(@"HKEY_CURRENT_USER\" + RunKey, Title, null) as string;
            return String.Equals(value, StartupCommand(), StringComparison.OrdinalIgnoreCase);
        }

        private void Change(int? level)
        {
            try { PaintState(control.Apply(level.HasValue ? "on" : "toggle", level)); }
            catch (Exception ex)
            {
                RefreshState();
                MessageBox.Show(ex.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }

        private void ConfigureGeneration(bool enabled, int value, int target)
        {
            try
            {
                if (value != factor || target != targetFps) Registry.SetValue(Prefs, "FrameOutput", OutputMode(value, target));
                if (enabled != useGeneration) Registry.SetValue(Prefs, "FrameGeneration", enabled ? 1 : 0);
                useGeneration = enabled; factor = value; targetFps = target;
                RefreshState();
            }
            catch (Exception ex) { MessageBox.Show(ex.Message, Title); }
        }

        private void RefreshState()
        {
            try { PaintState(control.Driver.Level()); }
            catch { PaintState(-1); }
        }

        private static string OutputMode(int multiplier, int target)
        {
            return target > 0 ? "fps " + target : multiplier.ToString();
        }

        private void PaintState(int level)
        {
            frameGen.Set(useGeneration && level > 0 ? OutputMode(factor, targetFps) : null, hideBorder.Checked);
            enableGeneration.Checked = useGeneration;
            foreach (ToolStripItem item in generation.DropDownItems)
                if (item.Tag is int) ((ToolStripMenuItem)item).Checked = targetFps == 0 && (int)item.Tag == factor;
            targetRate.Checked = targetFps > 0;
            targetRate.Text = Language.Text("Целевой FPS", "Target FPS") + (targetFps > 0 ? " · " + targetFps : "") + "…";
            string mode = targetFps > 0 ? targetFps + " FPS" : "×" + factor;
            generationStatus.Text = frameGen.Status;
            tray.Icon = level < 0 || frameGen.Failed ? unknown : level == 0 ? off : on;
            tray.Text = "RTX VSR · " + (level < 0 ? Language.Text("состояние недоступно", "status unavailable") : Switch.Label(level))
                + (frameGen.Failed ? Language.Text(" · ошибка генерации", " · FG error") : useGeneration && level > 0 ? " · FG " + mode : "");
            string name = useGeneration ? Language.Text("VSR и генерацию ", "VSR and FG ") + mode : "VSR";
            toggle.Text = level < 0 ? Language.Text("Повторить переключение", "Retry toggle") : (level == 0 ? Language.Text("Включить ", "Enable ") : Language.Text("Выключить ", "Disable ")) + name;
            foreach (ToolStripMenuItem item in quality.DropDownItems) item.Checked = (int)item.Tag == level;
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                timer.Dispose(); frameGen.Dispose(); tray.Visible = false; tray.Dispose(); menu.Dispose();
                on.Dispose(); off.Dispose(); unknown.Dispose();
            }
            base.Dispose(disposing);
        }

        [STAThread]
        private static void Main()
        {
            bool first;
            using (var instance = new Mutex(true, @"Local\RTXQuickSwitch.Tray", out first))
            {
                if (!first) return;
                Application.EnableVisualStyles();
                try { Language.Load(); using (var context = new Tray(new Switch())) Application.Run(context); }
                catch (Exception ex) { MessageBox.Show(ex.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Error); }
            }
        }
    }
}
