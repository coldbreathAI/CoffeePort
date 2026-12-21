using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("CoffeePort")]
[assembly: AssemblyProduct("CoffeePort")]
[assembly: AssemblyVersion("0.4.24.0")]
[assembly: AssemblyFileVersion("0.4.24.0")]

namespace CoffeePortSetup
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
#if !REMOVE
#if !SMOKE
            // Same verified, current-user installation as the interactive path.
            // Never install a fixture, launch the app, or change another version.
            if ((args.Length == 1 || args.Length == 2) && args[0] == "--install")
            {
                try
                {
                    var engine = new Engine();
                    if (args.Length == 2) engine.ChooseFolder(args[1]);
                    engine.Install(true);
                    return 0;
                }
                catch (Exception ex) { Console.Error.WriteLine(ex.ToString()); return 1; }
            }
#endif
            if (args.Length == 1 && args[0] == "--verify")
            {
                try
                {
                    new Engine().Test();
#if SMOKE
                    Application.EnableVisualStyles();
                    using (var window = new SetupWindow(new Engine())) window.TestBrand();
#endif
                    return 0;
                }
                catch (Exception ex) { Console.Error.WriteLine(ex.ToString()); return 1; }
            }
#endif
            try
            {
#if REMOVE
                if (args.Length == 0) { Engine.ConfirmInTemporaryCopy(); return 0; }
                if (args.Length != 2 || args[0] != "--confirm") return 2;
#else
                if (args.Length != 0) return 2;
#endif
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                var service = new Engine();
#if REMOVE
                service.ChooseFolder(args[1]);
#endif
                using (var window = new SetupWindow(service)) Application.Run(window);
                return 0;
            }
            catch (Exception)
            {
                MessageBox.Show("Could not start CoffeePort setup.\r\n" + SetupStrings.StartupFailure,
                    Engine.Product, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }
        }
    }

    internal static class Theme
    {
        internal static readonly Color Ink = Color.FromArgb(0x18,0x23,0x2d);
        internal static readonly Color Card = Color.FromArgb(0x21,0x30,0x3d);
        internal static readonly Color Line = Color.FromArgb(0x32,0x42,0x50);
        internal static readonly Color Accent = Color.FromArgb(0x3e,0xd2,0xef);
        internal static readonly Color White = Color.FromArgb(0xf3,0xf8,0xfc);
        internal static readonly Color Gray = Color.FromArgb(0xb6,0xc7,0xd3);
        internal static readonly Color Red = Color.FromArgb(0xff,0x9b,0x9b);

        internal static void Box(Graphics g, Color color, Rectangle rect, int r)
        {
            if (rect.Width <= 0 || rect.Height <= 0) return;
            int d = Math.Max(1, Math.Min(r * 2, Math.Min(rect.Width, rect.Height)));
            using (var path = new GraphicsPath())
            using (var brush = new SolidBrush(color))
            {
                path.AddArc(rect.X, rect.Y, d, d, 180, 90);
                path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
                path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
                path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
                path.CloseFigure();
                g.FillPath(brush, path);
            }
        }
    }

    internal sealed class ActionButton : Button
    {
        internal bool Primary, Selected, Destructive;
        private bool hot;
        internal ActionButton()
        {
            BackColor = Theme.Ink;
            ForeColor = Theme.White;
            UseVisualStyleBackColor = false;
            FlatStyle = FlatStyle.Flat;
            FlatAppearance.BorderSize = 0;
            Cursor = Cursors.Hand;
            SetStyle(ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }
        protected override void OnMouseEnter(EventArgs e) { hot = true; base.OnMouseEnter(e); Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { hot = false; base.OnMouseLeave(e); Invalidate(); }
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.Clear(BackColor);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Color fill = Primary ? (Destructive ? Theme.Red : Theme.Accent) : Selected ? Color.FromArgb(0x18,0x3d,0x4c) : BackColor == Theme.Card ? Theme.Ink : Theme.Card;
            if (Enabled && hot) fill = ControlPaint.Light(fill, .15f);
            if (!Enabled) fill = Theme.Card;
            Theme.Box(g, fill, ClientRectangle, Height / 5);
            Color fg = !Enabled ? Theme.Gray : Primary ? Theme.Ink : Selected ? Theme.Accent : Theme.White;
            TextRenderer.DrawText(g, Text, Font, ClientRectangle, fg,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding);
            if (Focused && ShowFocusCues)
                ControlPaint.DrawFocusRectangle(g, Rectangle.Inflate(ClientRectangle, -4, -4), fg, fill);
        }
    }

    internal sealed class SetupWindow : Form
    {
        private enum State { Ready, Running, Done, Failed }
#if REMOVE
        private static readonly bool Remove = true;
#else
        private static readonly bool Remove = false;
#endif
        private readonly Engine engine;
        private readonly ActionButton en, es, go, cancel;
        private readonly CheckBox shortcut;
#if !REMOVE
        private readonly TextBox folder;
        private readonly ActionButton browse, reset;
#endif
        private readonly ToolTip hint = new ToolTip();
        private readonly Font small, label, body, heading;
        private readonly Bitmap wordmark;
        private bool spanish;
        private bool committed;
        private State state;
        private Phase phase;
        private int progress;
        private Issue issue;
        private readonly float scale;

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int val, int valSize);

        private string T(string english, string translated) { return spanish ? translated : english; }
        private int Px(int v) { return (int)Math.Round(v * scale); }
        private Rectangle R(int x, int y, int w, int h) { return new Rectangle(Px(x), Px(y), Px(w), Px(h)); }

        internal SetupWindow(Engine service)
        {
            engine = service;
            AutoScaleMode = AutoScaleMode.None;
            var bounds = Screen.PrimaryScreen.WorkingArea;
            using (var g = Graphics.FromHwnd(IntPtr.Zero))
                scale = Math.Max(.76f, Math.Min(g.DpiX / 96f, Math.Min((bounds.Width - 32) / 650f, (bounds.Height - 58) / 440f)));
            ClientSize = new Size(Px(650), Px(440));
            Font = body = new Font("Segoe UI", 15f * scale, FontStyle.Regular, GraphicsUnit.Pixel);
            small = new Font("Segoe UI", 13f * scale, FontStyle.Regular, GraphicsUnit.Pixel);
            label = new Font("Segoe UI Semibold", 14f * scale, FontStyle.Regular, GraphicsUnit.Pixel);
            heading = new Font("Segoe UI Semibold", 30f * scale, FontStyle.Regular, GraphicsUnit.Pixel);
            using (Stream stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("coffee.wordmark"))
            using (Image image = Image.FromStream(stream))
                wordmark = new Bitmap(image);
            BackColor = Theme.Ink;
            DoubleBuffered = true;
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            Icon = Icon.ExtractAssociatedIcon(Engine.Running);
            en = Action("EN", R(516,23,48,32), delegate { spanish = false; RefreshState(); });
            es = Action("ES", R(570,23,48,32), delegate { spanish = true; RefreshState(); });
            en.AccessibleName = "English";
            es.AccessibleName = SetupStrings.LanguageName;
            hint.SetToolTip(en, "English");
            hint.SetToolTip(es, SetupStrings.LanguageName);
#if !REMOVE
            folder = new TextBox {
                Text = engine.DisplayRoot, BorderStyle = BorderStyle.None, BackColor = Theme.Ink,
                ForeColor = Theme.White, Font = body, Bounds = R(60,234,337,26),
                AutoCompleteMode = AutoCompleteMode.None
            };
            folder.GotFocus += delegate { Invalidate(); };
            folder.LostFocus += delegate { Invalidate(); };
            Controls.Add(folder);
            browse = Action("", R(415,225,101,36), delegate { Browse(); });
            browse.BackColor = Theme.Card;
            browse.Selected = true;
            reset = Action("", R(522,225,81,36), delegate { SetFolder(Engine.DefaultLabel); });
            reset.BackColor = Theme.Card;
#endif
            shortcut = new CheckBox {
                Text = "", Checked = true, ForeColor = Theme.White, BackColor = Theme.Ink,
                Bounds = R(35,294,570,34), Font = body, Cursor = Cursors.Hand, FlatStyle = FlatStyle.Standard
            };
            Controls.Add(shortcut);
            cancel = Action("", R(337,375,116,42), delegate { Close(); });
            go = Action("", R(464,375,154,42), delegate { Primary(); });
            go.Primary = true;
            AcceptButton = go;
            CancelButton = cancel;
            go.Select();
            engine.Progress = delegate(Phase p, int value)
            {
                BeginInvoke((Action)delegate
                {
                    progress = value;
                    phase = p;
                    if (p == Phase.Finish || p == Phase.Remove) committed = true;
                    RefreshState();
                });
            };
            RefreshState();
        }

#if !REMOVE
        private void SetFolder(string selected)
        {
            if (string.IsNullOrEmpty(selected)) return;
            if (selected == Path.GetPathRoot(selected))
                selected = Path.Combine(selected, Engine.Name, Engine.Version);
            folder.Text = selected;
            folder.SelectionStart = 0;
            if (state == State.Failed) state = State.Ready;
            RefreshState();
            folder.Focus();
        }

        private void Browse()
        {
            try
            {
                SetFolder(FolderPicker.Pick(this, folder.Text,
                    T("Choose the CoffeePort installation folder", SetupStrings.PickTitle),
                    T("Select folder", SetupStrings.PickAccept)));
            }
            catch (Exception)
            {
                MessageBox.Show(this, T("Enter the installation folder in the text box.", SetupStrings.TypePath),
                                Engine.Product, MessageBoxButtons.OK, MessageBoxIcon.Information);
                folder.Focus();
            }
        }
#endif

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            int dark = 1;
            try { DwmSetWindowAttribute(Handle, 20, ref dark, 4); }
            catch (DllNotFoundException) { }
            catch (EntryPointNotFoundException) { }
        }

        protected override void Dispose(bool disposing)
        {
            base.Dispose(disposing);
            if (disposing)
            {
                hint.Dispose();
                if (wordmark != null) wordmark.Dispose();
                foreach (Font f in new[] { small, label, body, heading }) if (f != null) f.Dispose();
            }
        }

        private ActionButton Action(string text, Rectangle rect, EventHandler click)
        {
            var btn = new ActionButton { Text = text, Bounds = rect, Font = label };
            btn.Click += click;
            Controls.Add(btn);
            return btn;
        }

#if SMOKE
        internal void TestBrand()
        {
            if (Icon == null || wordmark.Width < 212 || wordmark.Height < 54)
                throw new InvalidDataException("Missing installer artwork");
            foreach (bool useSpanish in new[] { false, true })
            {
                spanish = useSpanish;
                RefreshState();
                string sample = Path.Combine(Path.GetTempPath(), "New folder Ω");
                SetFolder(sample);
                SetFolder(null);
                if (folder.Text != sample || browse.Text != (useSpanish ? SetupStrings.Browse : "Browse…"))
                    throw new InvalidDataException("Folder controls did not retain the chosen path");
                engine.ChooseFolder(folder.Text);
                if (engine.Root != sample) throw new InvalidDataException("Folder selection was ignored");
                SetFolder(Engine.DefaultLabel);
                engine.ChooseFolder(folder.Text);
                if (engine.Root != Engine.DefaultRoot || folder.Text != Engine.DefaultLabel)
                    throw new InvalidDataException("Reset did not restore the per-user default");
                if (!Text.Contains(useSpanish ? SetupStrings.InstallTitle : "Install CoffeePort"))
                    throw new InvalidDataException("Unexpected installer title");
                using (var bitmap = new Bitmap(Width, Height))
                    DrawToBitmap(bitmap, new Rectangle(0, 0, Width, Height));
            }
        }
#endif

        private string TitleLine()
        {
            if (state == State.Failed)
                return Remove ? T("Removal paused", SetupStrings.RemovalPaused) : T("Installation paused", SetupStrings.InstallPaused);
            if (state == State.Done)
                return Remove ? T("CoffeePort removed", SetupStrings.Removed) : T("CoffeePort is ready", SetupStrings.Ready);
            if (state == State.Running)
                return Remove ? T("Removing CoffeePort", SetupStrings.Removing) : T("Installing CoffeePort", SetupStrings.Installing);
            return Remove ? T("Uninstall CoffeePort?", SetupStrings.UninstallQuestion) : T("Install CoffeePort", SetupStrings.InstallTitle);
        }

        private string Description()
        {
            if (state == State.Failed)
            {
                switch (issue)
                {
                    case Issue.Running: return T("Close CoffeePort before trying again.", SetupStrings.CloseRunning);
                    case Issue.Space: return T("Free up space on the installation drive and try again.", SetupStrings.FreeSpace);
                    case Issue.Damaged: return T("Verification failed. Use an intact copy of the installer.", SetupStrings.DamagedPackage);
                    case Issue.Path: return T("Use a short, absolute path on a local drive without links.", SetupStrings.UnavailablePath);
                    case Issue.Occupied: return T("This folder is in use. Choose an empty folder or create a new one.", SetupStrings.Occupied);
                    case Issue.Changed: return T("A different copy exists here. Move it to a backup folder first.", SetupStrings.ChangedFiles);
                    case Issue.Shortcut: return T("The desktop shortcut is unavailable. Try again without it.", SetupStrings.ShortcutUnavailable);
                    default: return T("Check folder permissions and close programs using these files.", SetupStrings.Permissions);
                }
            }
            if (state == State.Done)
            {
                if (Remove) return engine.Retained ?
                    T("Changed or additional files were kept.", SetupStrings.PreserveChangedFiles) :
                    T("Your projects are still in their original folders.", SetupStrings.PreserveProjects);
                return T("All application files passed verification.", SetupStrings.VerificationPassed);
            }
            if (Remove) return T("Only this version will be removed. Your projects will be kept.", SetupStrings.RemovalDescription);
            return T("Choose an empty folder, or select an existing installation to repair it.", SetupStrings.InstallDescription);
        }

        private string Status()
        {
            if (engine.Stop && !committed) return T("Cancelling…", SetupStrings.Cancelling);
            switch (phase)
            {
                case Phase.Extract: return T("Unpacking files", SetupStrings.Unpacking);
                case Phase.Verify: return T("Verifying files", SetupStrings.Verifying);
                case Phase.Finish: return T("Finishing installation", SetupStrings.Finishing);
                case Phase.Remove: return T("Removing application files", SetupStrings.RemovingFiles);
                default: return T("Checking files", SetupStrings.Checking);
            }
        }

        private void RefreshState()
        {
            bool busy = state == State.Running, done = state == State.Done;
            Text = Engine.Product + "  ·  " + TitleLine();
            en.Selected = !spanish;
            es.Selected = spanish;
            en.Invalidate();
            es.Invalidate();
            shortcut.Text = T("  Create a desktop shortcut", SetupStrings.DesktopShortcut);
            shortcut.Visible = !Remove && !busy && !done;
#if !REMOVE
            folder.Visible = browse.Visible = reset.Visible = !busy && !done;
            folder.AccessibleName = T("Application folder", SetupStrings.ApplicationFolder);
            browse.Text = T("Browse…", SetupStrings.Browse);
            reset.Text = T("Default", SetupStrings.Reset);
            hint.SetToolTip(reset, T("Restore the default folder", SetupStrings.ResetHint));
#endif
            cancel.Visible = !(Remove && done);
            cancel.Enabled = !busy || (!committed && !engine.Stop);
            cancel.Text = done || state == State.Failed ? T("Close", SetupStrings.Close) : T("Cancel", SetupStrings.Cancel);
            go.Enabled = !busy;
            go.Destructive = Remove && !done;
            go.Text = state == State.Failed ? T("Try again", SetupStrings.Retry) :
                      done ? (Remove ? T("Close", SetupStrings.Close) : T("Open CoffeePort", SetupStrings.Open)) :
                      Remove ? T("Uninstall", SetupStrings.Uninstall) : T("Install", SetupStrings.Install);
            if (busy) go.Text = progress.ToString(CultureInfo.InvariantCulture) + " %";
            CancelButton = Remove && done ? go : cancel;
            AccessibleDescription = TitleLine() + ". " + (busy ? Status() : Description());
            Invalidate();
        }

        private void Primary()
        {
            if (state == State.Running) return;
            if (state == State.Done)
            {
                if (!Remove)
                {
                    try {
                        Process.Start(new ProcessStartInfo(Path.Combine(engine.Root, Engine.Executable)) {
                            WorkingDirectory = engine.Root, UseShellExecute = false
                        });
                    }
                    catch (Exception)
                    {
                        MessageBox.Show(this,T("Could not open CoffeePort.", SetupStrings.LaunchFailed), Engine.Product);
                        return;
                    }
                }
                Close();
                return;
            }
#if !REMOVE
            bool link = shortcut.Checked;
            string selected = folder.Text;
#endif
            state = State.Running;
            phase = Phase.Check;
            progress = 0;
            committed = engine.Stop = false;
            RefreshState();
            var job = new Thread(delegate()
            {
                State result = State.Done;
                Issue failed = Issue.Access;
                try
                {
#if REMOVE
                    engine.Uninstall();
#else
                    engine.ChooseFolder(selected);
                    engine.Install(link);
#endif
                }
                catch (OperationCanceledException) { result = State.Ready; }
                catch (SetupError ex) { result = State.Failed; failed = ex.Kind; }
                catch (InvalidDataException) { result = State.Failed; failed = Issue.Damaged; }
                catch (PathTooLongException) { result = State.Failed; failed = Issue.Path; }
                catch (ArgumentException) { result = State.Failed; failed = Issue.Path; }
                catch (NotSupportedException) { result = State.Failed; failed = Issue.Path; }
                catch (Exception) { result = State.Failed; }
                BeginInvoke((Action)delegate
                {
                    state = result;
                    issue = failed;
                    RefreshState();
                    go.Select();
                });
            });
            job.SetApartmentState(ApartmentState.STA);
            job.Start();
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (state == State.Running)
            {
                e.Cancel = true;
                if (!committed) { engine.Stop = true; RefreshState(); }
            }
            base.OnFormClosing(e);
        }

        private void Write(Graphics g, string value, Font face, Rectangle box, Color color, bool right = false, bool path = false)
        {
            var flags = TextFormatFlags.NoPrefix | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine |
                        TextFormatFlags.NoPadding | (path ? TextFormatFlags.PathEllipsis : TextFormatFlags.EndEllipsis);
            if (right) flags |= TextFormatFlags.Right;
            TextRenderer.DrawText(g, value, face, box, color, flags);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.DrawIcon(Icon, R(34,21,36,36));
            g.DrawImage(wordmark, R(80,19,159,41));
            Write(g, Engine.Version, small, R(253,22,82,38), Theme.Gray);
            using (var line = new Pen(Theme.Line))
            {
                g.DrawLine(line, Px(34), Px(78), Px(616), Px(78));
                g.DrawLine(line, 0, Px(352), Width, Px(352));
            }
            Write(g, TitleLine(), heading, R(34,93,582,47), state == State.Failed ? Theme.Red : Theme.White);
            Write(g, Description(), body, R(34,141,582,32), Theme.Gray);
            Theme.Box(g, Theme.Card, R(34,185,582,91), Px(11));
            Write(g, T("Application folder", SetupStrings.ApplicationFolder), label, R(50,194,316,26), Theme.Accent);
            var culture = CultureInfo.GetCultureInfo(spanish ? "es-ES" : "en-US");
            Write(g, (engine.Size / 1048576d).ToString("N1", culture) + " MiB", small, R(370,194,229,26), Theme.Gray, true);
#if !REMOVE
            if (state == State.Ready || state == State.Failed)
            {
                var field = R(49,225,358,36);
                Theme.Box(g, folder.Focused ? Theme.Accent : Theme.Line, field, Px(6));
                Theme.Box(g, Theme.Ink, Rectangle.Inflate(field, -Px(1), -Px(1)), Px(5));
            }
            else
#endif
                Write(g, engine.DisplayRoot, body, R(50,226,549,32), Theme.White, false, true);
            if (state == State.Running)
            {
                Write(g, Status(), label, R(35,279,572,32), Theme.Gray);
                Theme.Box(g, Theme.Line, R(35,314,580,6), Px(3));
                Theme.Box(g, Theme.Accent, R(35,314,580 * progress / 100,6), Px(3));
            }
            else if (Remove || state == State.Done)
            {
                string line = Remove ? T("Other versions are kept.", SetupStrings.OtherVersions) :
                    T("You can now open CoffeePort or close this installer.", SetupStrings.LaunchOrClose);
                Write(g, line, body, R(35,284,573,34), Theme.Gray);
            }
            Write(g, "Windows   /   x64", small, R(34,375,275,42), Theme.Gray);
        }
    }
}
