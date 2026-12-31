// The program players download. It asks for the disc image, unpacks the kit that is attached to it and lets
// install.py do the work, showing how far that is. Built by make_setup.py with the C# compiler that is part of
// Windows, so it needs nothing installed; that compiler knows C# 5 only.
//
// Without windows:  Setup.exe /quiet /iso <image> /to <folder> [/obb <file>] [/servers <file>] [/noshortcut] [/nolinks]
// An update needs no /iso, and no /to when this setup (or its shortcut) put the game there.
//
// The same program is FFCCOnline.exe in the zip for RecompLauncher (recomplauncher.json, "RecompLauncher" in docs/ffcc.md):
//   /prepare [/iso=<image>] [/obb=<file>] [/nolinks]   builds the game in the launcher's data folder and says how far it is
//   /play [ffcconline://...]                           starts that game
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("Crystal Chronicles PC port setup")]
[assembly: AssemblyProduct("Crystal Chronicles PC port")]
[assembly: AssemblyDescription("Builds the PC port from your own disc. Contains nothing from the game.")]

// The end of this file: the kit as a zip, its length (8 bytes), and a mark.
class Attached : Stream {
    public const string Mark = "FFCCKIT1";
    readonly FileStream file; readonly long start, length; long at;
    Attached(FileStream f, long s, long l) { file = f; start = s; length = l; }
    public static Attached Open(string path) {
        FileStream f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        byte[] end = new byte[16];
        if (f.Length > 16) { f.Seek(-16, SeekOrigin.End); f.Read(end, 0, 16); }
        long size = BitConverter.ToInt64(end, 0);
        if (Encoding.ASCII.GetString(end, 8, 8) != Mark || size <= 0 || size > f.Length - 16) { f.Dispose(); throw new Failure("This setup file is not complete. Please download it again."); }
        return new Attached(f, f.Length - 16 - size, size);
    }
    public override int Read(byte[] b, int o, int n) {
        if (at >= length) return 0;
        file.Seek(start + at, SeekOrigin.Begin);
        int got = file.Read(b, o, (int)Math.Min(n, length - at)); at += got; return got;
    }
    public override long Seek(long o, SeekOrigin from) { at = from == SeekOrigin.Begin ? o : from == SeekOrigin.Current ? at + o : length + o; return at; }
    public override bool CanRead { get { return true; } }
    public override bool CanSeek { get { return true; } }
    public override bool CanWrite { get { return false; } }
    public override long Length { get { return length; } }
    public override long Position { get { return at; } set { at = value; } }
    public override void Flush() { }
    public override void SetLength(long v) { throw new NotSupportedException(); }
    public override void Write(byte[] b, int o, int n) { throw new NotSupportedException(); }
    protected override void Dispose(bool d) { if (d) file.Dispose(); base.Dispose(d); }
}

class Failure : Exception { public Failure(string m) : base(m) { } }
class WrongDisc : Failure { public WrongDisc(string m) : base(m) { } }
class WrongObb : Failure { public WrongObb(string m) : base(m) { } }

class Wishes {
    public string Iso = "", To = "", Obb = "", Servers = null;       // Servers: the text of the list, null: leave it as it is
    public bool Shortcut = true;
    public bool Links = true;                                        // "Join" on a server's web page opens this game
    public bool OnlyTextures = false;                                // of a game that is there already
    public bool Ours = true;                                         // false: a launcher looks after the folder, so only the links are noted in Windows
}

// The work itself, away from the window. Tell(title, 0..100)
class Work {
    public Action<string, int> Tell = delegate { };
    public string Exe = "", Note = "";
    Process running; volatile bool stopped;

    public void Stop() { stopped = true; try { if (running != null) Kill(running.Id); } catch (Exception) { } }
    static void Kill(int id) {                                       // with everything it started
        ProcessStartInfo i = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "taskkill.exe"), "/T /F /PID " + id);
        i.CreateNoWindow = true; i.UseShellExecute = false;
        using (Process p = Process.Start(i)) p.WaitForExit(5000);
    }
    static string Quote(string s) { return "\"" + (s.EndsWith("\\") ? s + "\\" : s) + "\""; }

    public static string KitText(string name) {
        using (Attached a = Attached.Open(Application.ExecutablePath)) using (ZipArchive z = new ZipArchive(a, ZipArchiveMode.Read)) {
            ZipArchiveEntry e = z.GetEntry(name);
            using (StreamReader r = new StreamReader(e.Open(), Encoding.UTF8)) return r.ReadToEnd();
        }
    }

    public void Run(Wishes w) {
        // Short, and on the drive with the room: the compiler's paths are long.
        string kit = Path.Combine(w.To, "setup.kit");
        bool ours = !Directory.Exists(w.To);
        try {
            if (!ours && !Installed.In(w.To) && !Installed.HasDisc(w.To) && !File.Exists(Path.Combine(w.To, "setup.log")) && Directory.GetFileSystemEntries(w.To).Length > 0 && !Directory.Exists(kit))
                throw new Failure("The folder " + w.To + " has other files in it. Please choose an empty or a new one.");
            foreach (string left in new string[] { kit, Path.Combine(w.To, "setup.tmp") }) Clear(left);        // of one that was cut short
            Directory.CreateDirectory(kit);
            Tell("Getting the tools ready", 0);
            Unpack(kit);
            string list = null;
            if (w.Servers != null) { list = Path.Combine(kit, "servers.txt"); File.WriteAllText(list, w.Servers.Replace("\r\n", "\n"), new UTF8Encoding(false)); }
            string args = "-u " + Quote(Path.Combine(kit, "tools\\install.py")) + " --kit " + Quote(kit) + " --to " + Quote(w.To);
            if (w.Iso != "") args += " --iso " + Quote(w.Iso);
            if (w.Obb != "") args += " --obb " + Quote(w.Obb);
            if (list != null) args += " --servers " + Quote(list);
            if (w.OnlyTextures) args += " --only-textures";
            Python(Path.Combine(kit, "python\\python.exe"), args);
            if (w.Links) { if (w.Ours) Installed.TakeLinks(Exe, ""); else Installed.TakeLinks(Application.ExecutablePath, " /play"); }
            if (!w.Ours) return;
            Installed.Remember(w.To);
            if (w.Shortcut || Installed.OldShortcut(w.To)) Link();
        } finally {
            Clear(kit);
            try { File.Delete(Path.Combine(w.To, "remaster\\pictures.zip.part")); Directory.Delete(Path.Combine(w.To, "remaster")); } catch (Exception) { }       // the folder only when nothing is in it
            if (Exe == "") foreach (string left in new string[] { "setup.tmp", "game.unpacking" }) Clear(Path.Combine(w.To, left));
            if (ours && stopped && Exe == "") {                      // the player changed their mind: as if nothing had been
                Clear(Path.Combine(w.To, "game"));
                try { File.Delete(Path.Combine(w.To, "setup.log")); } catch (Exception) { }
            }
            if (ours && Exe == "") try { Directory.Delete(w.To); } catch (Exception) { }       // only when nothing is in it
        }
    }

    static void Clear(string folder) {                               // a program that was just stopped may hold a file for a moment
        for (int i = 0; i < 10 && Directory.Exists(folder); ++i) { try { Directory.Delete(folder, true); } catch (Exception) { Thread.Sleep(300); } }
    }

    void Unpack(string to) {
        string root = Path.GetFullPath(to) + "\\";
        using (Attached a = Attached.Open(Application.ExecutablePath)) using (ZipArchive z = new ZipArchive(a, ZipArchiveMode.Read)) {
            long all = 0, done = 0;
            foreach (ZipArchiveEntry e in z.Entries) all += e.Length + 1;
            foreach (ZipArchiveEntry e in z.Entries) {
                if (stopped) throw new Failure("Cancelled.");
                string path = Path.GetFullPath(Path.Combine(to, e.FullName));
                if (!path.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new Failure("This setup file is damaged. Please download it again.");
                if (e.FullName.EndsWith("/")) { Directory.CreateDirectory(path); continue; }
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                e.ExtractToFile(path, true);
                done += e.Length + 1;
                Tell("Getting the tools ready", (int)(done * 100 / all));
            }
        }
    }

    void Python(string exe, string args) {
        ProcessStartInfo i = new ProcessStartInfo(exe, args);
        i.UseShellExecute = false; i.CreateNoWindow = true; i.RedirectStandardOutput = true;
        i.StandardOutputEncoding = Encoding.UTF8;
        i.EnvironmentVariables["PYTHONUTF8"] = "1"; i.EnvironmentVariables["PYTHONNOUSERSITE"] = "1"; i.EnvironmentVariables["PYTHONDONTWRITEBYTECODE"] = "1";
        i.EnvironmentVariables.Remove("PYTHONHOME"); i.EnvironmentVariables.Remove("PYTHONPATH");
        string title = "", fail = "", line;
        using (running = Process.Start(i)) {
            Together.Add(running);
            while ((line = running.StandardOutput.ReadLine()) != null) {
                if (line.StartsWith("@step ")) { string[] p = line.Split(new char[] { ' ' }, 4); title = p[3] + " (" + p[1] + " of " + p[2] + ")"; Tell(title, 0); }
                else if (line.StartsWith("@part ")) Tell(title, int.Parse(line.Substring(6)));
                else if (line.StartsWith("@fail ")) fail = line.Substring(6);
                else if (line.StartsWith("@note ")) Note = line.Substring(6);
                else if (line.StartsWith("@done ")) Exe = line.Substring(6);
            }
            running.WaitForExit();
        }
        running = null;
        if (stopped) throw new Failure("Cancelled.");
        if (Exe == "") throw new Failure(fail != "" ? fail : "The installation stopped unexpectedly. The file setup.log in the chosen folder has the details.");
    }

    void Link() {
        try { ShellLink.Write(Installed.Shortcut, Exe); } catch (Exception) { Note += (Note == "" ? "" : "\n") + "The desktop shortcut could not be made."; }
    }
}

// What is in it (a browser that the game opens is not) ends when this program does, however that ends: a compiler that ran on would hold its files in the next try.
static class Together {
    [StructLayout(LayoutKind.Sequential)] struct Limits { public long A, B; public uint Flags; public UIntPtr C, D; public uint E; public UIntPtr F; public uint G, H; public ulong I, J, K, L, M, N; public UIntPtr O, P, Q, R; }       // JOBOBJECT_EXTENDED_LIMIT_INFORMATION
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr CreateJobObject(IntPtr security, string name);
    [DllImport("kernel32.dll")] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Limits limits, int size);
    [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    static IntPtr job;
    public static void Add(Process p, bool itsChildren = true) {
        if (job == IntPtr.Zero) {
            job = CreateJobObject(IntPtr.Zero, null);
            Limits l = new Limits(); l.Flags = itsChildren ? 0x2000u : 0x3000u;      // KILL_ON_JOB_CLOSE, SILENT_BREAKAWAY_OK
            SetInformationJobObject(job, 9, ref l, Marshal.SizeOf(typeof(Limits)));
        }
        AssignProcessToJobObject(job, p.Handle);
    }
}

// Shortcuts. The usual way, WScript.Shell, loses letters that are not in this Windows' own language.
static class ShellLink {
    [ComImport, Guid("00021401-0000-0000-C000-000000000046")] class Coclass { }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
    interface IShellLinkW {                                          // in the order of shobjidl_core.h
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int size, IntPtr data, uint flags);
        void GetIDList(out IntPtr list); void SetIDList(IntPtr list);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder text, int size); void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string text);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder folder, int size); void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string folder);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder text, int size); void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string text);
        void GetHotkey(out short key); void SetHotkey(short key);
        void GetShowCmd(out int how); void SetShowCmd(int how);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int size, out int index); void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string file, int index);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string path, uint none);
        void Resolve(IntPtr window, uint flags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string file);
    }
    public static void Write(string at, string program) {
        IShellLinkW link = (IShellLinkW)new Coclass();
        link.SetPath(program); link.SetWorkingDirectory(Path.GetDirectoryName(program));
        ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Save(at, true);
    }
    public static string Target(string at) {
        IShellLinkW link = (IShellLinkW)new Coclass();
        ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Load(at, 0);
        StringBuilder path = new StringBuilder(1024); link.GetPath(path, path.Capacity, IntPtr.Zero, 0);
        return path.ToString();
    }
}

// A game that is already there.
static class Installed {
    const string Key = "Software\\Crystal Chronicles PC port";
    public static string Shortcut { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "Crystal Chronicles.lnk"); } }

    static readonly string[] Names = { "FFCCOnline.exe", "WiiCompiled.exe" };       // the second is what it was called up to 0.2.0

    static string Game(string folder) {
        try { foreach (string n in Names) if (File.Exists(Path.Combine(folder, n))) return Path.Combine(folder, n); } catch (Exception) { }
        return null;
    }
    public static bool In(string folder) { return Game(folder) != null; }

    /// Also without its program, which a setup unpacked there may have replaced.
    public static bool Was(string folder) {
        try { return In(folder) || Directory.Exists(Path.Combine(folder, "UserData")) && HasDisc(folder); } catch (Exception) { return false; }
    }

    public static void Remember(string folder) {
        try { using (RegistryKey k = Registry.CurrentUser.CreateSubKey(Key)) k.SetValue("Folder", folder); } catch (Exception) { }
    }

    /// ffcconline:// links open the game, for this Windows user. The game writes the same (online_link.cpp).
    public static void TakeLinks(string exe, string how) {
        try {
            using (RegistryKey k = Registry.CurrentUser.CreateSubKey("Software\\Classes\\ffcconline")) {
                k.SetValue("", "URL:FFCC Online"); k.SetValue("URL Protocol", "");
                using (RegistryKey i = k.CreateSubKey("DefaultIcon")) i.SetValue("", "\"" + exe + "\",0");
                using (RegistryKey c = k.CreateSubKey("shell\\open\\command")) c.SetValue("", "\"" + exe + "\"" + how + " \"%1\"");
            }
        } catch (Exception) { }
    }

    /// Where the last setup put the game, or null. Older setups left only their shortcut behind.
    public static string Find() {
        try { using (RegistryKey k = Registry.CurrentUser.OpenSubKey(Key)) { string f = k == null ? null : k.GetValue("Folder") as string; if (f != null && Was(f)) return f; } } catch (Exception) { }
        try {
            string target = Target();
            if (target == null || Array.FindIndex(Names, n => n.Equals(Path.GetFileName(target), StringComparison.OrdinalIgnoreCase)) < 0) return null;
            string folder = Path.GetDirectoryName(target);
            if (Was(folder)) return folder;
        } catch (Exception) { }
        return null;
    }

    static string Target() {                                         // of the desktop shortcut
        return File.Exists(Shortcut) ? ShellLink.Target(Shortcut) : null;
    }

    /// Whether the desktop shortcut still names the program as it was called before.
    public static bool OldShortcut(string folder) {
        try { return string.Equals(Target(), Path.Combine(folder, Names[1]), StringComparison.OrdinalIgnoreCase); } catch (Exception) { return false; }
    }

    static string wanted;                                       // of every version we know
    /// Whether the disc is already unpacked there, so that no image is needed. install.py checks the same.
    public static bool HasDisc(string folder) {
        try {
            string program = Path.Combine(folder, "game\\sys\\main.dol");
            if (!File.Exists(program)) return false;
            if (wanted == null) foreach (string r in new string[] { "", "usa/", "japan/" })
                wanted += Regex.Match(Work.KitText(r + "src/projects/ffcc/recomp.yml"), "sha256:\\s*([0-9a-f]{64})").Groups[1].Value + " ";
            using (SHA256 h = SHA256.Create()) using (FileStream f = File.OpenRead(program))
                return wanted.Contains(BitConverter.ToString(h.ComputeHash(f)).Replace("-", "").ToLowerInvariant());
        } catch (Exception) { return false; }
    }

    /// Whether the pictures of the remaster's .obb are kept there, so that it is not needed again. install.py puts them there.
    public static bool HasPictures(string folder) {
        try { return File.Exists(Path.Combine(folder, "remaster\\pictures.zip")); } catch (Exception) { return false; }
    }
    public static bool HasTextures(string folder) {
        try { return Directory.Exists(Path.Combine(folder, "UserData\\texture_replacements")); } catch (Exception) { return false; }
    }

    /// The setup in the download is called like the game: unpacked into the game's folder it would stand in its own way.
    public static bool IsSetup(string folder) {
        try { return string.Equals(Path.GetDirectoryName(Path.GetFullPath(Application.ExecutablePath)), Path.GetFullPath(folder).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase)
                     && Path.GetFileName(Application.ExecutablePath).Equals(Names[0], StringComparison.OrdinalIgnoreCase); } catch (Exception) { return false; }
    }

    /// Windows lets nobody write to a program that is running.
    public static bool Running(string folder) {
        foreach (string n in Names) {
            string program = Path.Combine(folder, n);
            try { if (File.Exists(program)) using (new FileStream(program, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) { } }
            catch (IOException) { return true; } catch (Exception) { }
        }
        return false;
    }
}

class Window : Form {
    readonly TextBox iso, to, obb, servers;
    readonly Label disc, remaster;
    readonly bool given;                                             // the list of servers came with the setup or the command
    string remarks;
    Label above;
    readonly CheckBox shortcut;
    readonly Button go, cancel;
    readonly ProgressBar bar;
    readonly Label state;
    readonly Panel ask;
    Work work; DateTime began;

    static readonly Color Paper = Color.FromArgb(250, 246, 236), Ink = Color.FromArgb(62, 44, 28), Gold = Color.FromArgb(150, 110, 50);

    public Window(Wishes w) {
        Text = "Crystal Chronicles PC port setup " + Application.ProductVersion;
        Font = new Font("Segoe UI", 9.75f); BackColor = Paper; ForeColor = Ink;
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi; AutoScaleDimensions = new SizeF(96, 96); ClientSize = new Size(640, 580);
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);

        Label title = Say(this, "Crystal Chronicles PC port", 24, 16, 460, 34); title.Font = new Font("Georgia", 17f, FontStyle.Bold); title.ForeColor = Gold;
        Label version = Say(this, "Version " + Application.ProductVersion, 494, 24, 120, 22); version.TextAlign = ContentAlignment.TopRight;
        Say(this, "The game is built on this PC from your own disc. Nothing from the game is in this setup.", 26, 52, 590, 22);
        ask = new Panel(); ask.SetBounds(0, 80, 640, 410); Controls.Add(ask);
        iso = Row("", 4, w.Iso, "Disc images|*.iso;*.gcm|All files|*.*", null); disc = above;
        to = Row("Install to", 68, w.To, null, "Choose where the game goes");
        obb = Row("Sharper and seasonal textures: the .obb of the Android remaster (optional)", 132, w.Obb, "Android data file|*.obb|All files|*.*", null); remaster = above;
        Say(ask, "Servers for playing online, one per line:  name = address", 26, 198, 590, 22);
        servers = new TextBox(); servers.Multiline = true; servers.AcceptsReturn = true; servers.ScrollBars = ScrollBars.Vertical; servers.Font = new Font("Consolas", 9.5f);
        servers.SetBounds(26, 222, 588, 118); given = w.Servers != null; if (given) List(w.Servers); ask.Controls.Add(servers);
        shortcut = new CheckBox(); shortcut.Text = "Put a shortcut on the desktop"; shortcut.Checked = w.Shortcut; shortcut.SetBounds(26, 350, 400, 26); ask.Controls.Add(shortcut);
        Say(ask, "Needs 7 GB of room for a while, then 1.5 GB (with textures 9 GB, then 4.5 GB). No internet needed.", 26, 378, 590, 22);

        state = Say(this, "", 26, 494, 590, 22);
        bar = new ProgressBar(); bar.SetBounds(26, 518, 588, 10); bar.Visible = false; Controls.Add(bar);
        go = new Button(); go.Text = "Install"; go.SetBounds(394, 538, 106, 32); go.Click += delegate { Start(); }; Controls.Add(go);
        cancel = new Button(); cancel.Text = "Close"; cancel.SetBounds(508, 538, 106, 32); cancel.Click += delegate { Close(); }; Controls.Add(cancel);
        foreach (Button b in new Button[] { go, cancel }) { b.UseVisualStyleBackColor = true; b.ForeColor = Color.Black; }
        AcceptButton = go;
        Look(); to.TextChanged += delegate { Look(); };
        AllowDrop = true;
        DragEnter += delegate(object s, DragEventArgs e) { if (e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect = DragDropEffects.Copy; };
        DragDrop += delegate(object s, DragEventArgs e) {
            foreach (string f in (string[])e.Data.GetData(DataFormats.FileDrop)) if (f.EndsWith(".obb", StringComparison.OrdinalIgnoreCase)) obb.Text = f; else iso.Text = f;
        };
    }

    Label Say(Control on, string text, int x, int y, int w, int h) { Label l = new Label(); l.Text = text; l.SetBounds(x, y, w, h); on.Controls.Add(l); return l; }

    void List(string list) { remarks = list; servers.Text = Servers(list, false); servers.Modified = false; }

    /// What the window says depends on whether the game is already in the chosen folder.
    void Look() {
        string folder = to.Text.Trim().Trim('"');
        bool there = Installed.In(folder);
        go.Text = there ? "Update" : "Install";
        disc.Text = Installed.HasDisc(folder) ? "Your disc image: only needed for the version of another region, the disc is already unpacked in this folder" : "Your disc image (.iso, European, American or Japanese version)";
        state.Text = there ? "The game is in this folder. An update keeps your saves, settings and textures." : "";
        if (!given && !servers.Modified) {                           // an installed game's own list, else the one that comes along
            string own = there ? Path.Combine(folder, "servers.txt") : "";
            try { List(File.Exists(own) ? File.ReadAllText(own) : Work.KitText("app/servers.txt")); } catch (IOException) { }
        }
        remaster.Text = Installed.HasPictures(folder) ? "The .obb of the Android remaster: not needed, its pictures are already kept in this folder"
                      : there && Installed.HasTextures(folder) ? "The .obb of the Android remaster: choose it once more, so updates can renew textures"
                      : "Sharper and seasonal textures: the .obb of the Android remaster (optional)";
    }

    TextBox Row(string text, int y, string value, string kinds, string folder) {
        above = Say(ask, text, 26, y, 590, 22);
        TextBox t = new TextBox(); t.SetBounds(26, y + 24, 490, 26); t.Text = value; ask.Controls.Add(t);
        Button b = new Button(); b.Text = "Browse..."; b.SetBounds(524, y + 22, 90, 29); b.UseVisualStyleBackColor = true; b.ForeColor = Color.Black; ask.Controls.Add(b);
        b.Click += delegate {
            if (kinds != null) using (OpenFileDialog d = new OpenFileDialog()) { d.Filter = kinds; if (d.ShowDialog(this) == DialogResult.OK) t.Text = d.FileName; }
            else using (FolderBrowserDialog d = new FolderBrowserDialog()) { d.Description = folder; if (d.ShowDialog(this) == DialogResult.OK) t.Text = Installed.Was(d.SelectedPath) ? d.SelectedPath : Path.Combine(d.SelectedPath, Program.Folder); }
        };
        return t;
    }

    /// The lines with servers, or the remarks above them, which the window leaves out.
    static string Servers(string list, bool remarks) {
        StringBuilder s = new StringBuilder();
        foreach (string line in list.Replace("\r\n", "\n").Split('\n')) if (line.Trim() != "" && line.TrimStart().StartsWith("#") == remarks) s.Append(line + "\r\n");
        return s.ToString();
    }

    void Start() {
        if (work != null) return;
        if (go.Text == "Play") { Process.Start(new ProcessStartInfo(go.Tag.ToString()) { WorkingDirectory = Path.GetDirectoryName(go.Tag.ToString()) }); Close(); return; }
        Wishes w = new Wishes(); w.Iso = iso.Text.Trim().Trim('"'); w.To = to.Text.Trim().Trim('"'); w.Obb = obb.Text.Trim().Trim('"'); w.Shortcut = shortcut.Checked; w.Servers = Servers(remarks, true) + servers.Text.Trim() + "\r\n";
        string wrong = Program.Check(w);
        if (wrong != null) { MessageBox.Show(this, wrong, Text, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
        work = new Work(); began = DateTime.Now;
        ask.Enabled = false; go.Enabled = false; cancel.Text = "Cancel"; bar.Visible = true; bar.Value = 0;
        work.Tell = delegate(string title, int part) { try { BeginInvoke((Action)delegate { state.Text = title + (part > 0 ? "  " + part + " %" : ""); bar.Value = part; }); } catch (InvalidOperationException) { } };
        Work job = work;
        Thread t = new Thread(delegate() {
            string error = null;
            try { job.Run(w); } catch (Exception e) { error = e is Failure ? e.Message : "Something went wrong: " + e.Message; }
            try { BeginInvoke((Action)delegate { Finish(job, error); }); } catch (InvalidOperationException) { }
        });
        t.Start();
    }

    void Finish(Work job, string error) {
        work = null; bar.Visible = false; cancel.Text = "Close"; go.Enabled = true;
        if (error != null) {
            ask.Enabled = true; state.Text = error == "Cancelled." ? error : "Not installed.";
            if (error != "Cancelled.") MessageBox.Show(this, error, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }
        int minutes = (int)Math.Round((DateTime.Now - began).TotalMinutes);
        state.Text = "Done" + (minutes > 1 ? " in " + minutes + " minutes" : "") + ". Have fun!";
        go.Text = "Play"; go.Tag = job.Exe;
        if (job.Note != "") MessageBox.Show(this, job.Note, Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
    }

    protected override void OnFormClosing(FormClosingEventArgs e) {
        if (work != null) {
            if (e.CloseReason == CloseReason.UserClosing && MessageBox.Show(this, "Stop installing?", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) { e.Cancel = true; return; }
            if (work != null) { work.Stop(); if (e.CloseReason == CloseReason.UserClosing) e.Cancel = true; }        // the window stays until everything is cleared away
        }
        base.OnFormClosing(e);
    }
}

// While the textures are made before a start of the game. Closing it, or "Skip", starts the game without them.
class Waiting : Form {
    readonly Label state = new Label(); readonly ProgressBar bar = new ProgressBar(); readonly Button skip = new Button();
    readonly Work work = new Work(); bool done;

    public Waiting(Wishes w) {
        Text = "FFCC Online"; Font = new Font("Segoe UI", 9.75f); FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi; AutoScaleDimensions = new SizeF(96, 96); ClientSize = new Size(480, 132); Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        Label why = new Label(); why.Text = "Making the sharper textures from your .obb. This is only needed once and takes a few minutes; the game starts afterwards."; why.SetBounds(20, 14, 440, 40);
        state.SetBounds(20, 60, 440, 20); bar.SetBounds(20, 86, 330, 12);
        skip.Text = "Skip"; skip.SetBounds(370, 82, 90, 30); skip.Click += delegate { Close(); };
        Controls.AddRange(new Control[] { why, state, bar, skip });
        work.Tell = delegate(string title, int part) { try { BeginInvoke((Action)delegate { state.Text = Regex.Replace(title, " \\(\\d of \\d\\)$", ""); bar.Value = part; }); } catch (InvalidOperationException) { } };
        Shown += delegate {
            new Thread(delegate() {
                try { work.Run(w); } catch (Exception) { }
                done = true;
                try { BeginInvoke((Action)Close); } catch (InvalidOperationException) { }
            }).Start();
        };
    }
    protected override void OnFormClosing(FormClosingEventArgs e) {
        if (!done) { skip.Enabled = false; work.Stop(); e.Cancel = e.CloseReason == CloseReason.UserClosing; }      // the window stays until everything is cleared away
        base.OnFormClosing(e);
    }
}

static class Program {
    public const string Folder = "Crystal Chronicles PC";
    const int LongestFolder = 140;                                   // the longest name in the kit has 100 letters, and 259 are allowed
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();

    public static string Check(Wishes w) {
        if (w.To == "") return "Please choose where the game goes.";
        try { w.To = Path.GetFullPath(w.To).TrimEnd('\\'); } catch (Exception) { return "This is not a folder: " + w.To; }
        if (w.To.Length < 3 || w.To.Length == 2) return "Please choose a folder, not a whole drive.";
        if (w.To.Length > LongestFolder) return "Please choose a folder with a shorter path. Windows does not allow the long names the game would get in:\n" + w.To;
        if (w.Obb != "" && !File.Exists(w.Obb)) return "The remaster's data file was not found:\n" + w.Obb;
        if (Installed.IsSetup(w.To)) return "This setup lies in the folder the game goes into. Please move it somewhere else, for example to your downloads, and start it there.";
        if (Installed.Running(w.To)) return "The game is still running. Please close it first.";
        if (Installed.HasDisc(w.To)) {                               // unpacked already, unless this is the disc of another region
            string has = DiscOf(Path.Combine(w.To, "game\\sys\\boot.bin"));
            if (w.Iso == "" || !File.Exists(w.Iso) || CheckDisc(w) != null || DiscOf(w.Iso) == has) { w.Iso = ""; return null; }
        }
        if (w.Iso == "") return "Please choose your disc image first.";
        return CheckDisc(w);
    }

    static string CheckDisc(Wishes w) {
        if (!File.Exists(w.Iso)) return "The disc image was not found:\n" + w.Iso;
        byte[] head = new byte[32];
        using (FileStream f = new FileStream(w.Iso, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) f.Read(head, 0, 32);
        if (head[0x1C] != 0xC2 || head[0x1D] != 0x33 || head[0x1E] != 0x9F || head[0x1F] != 0x3D)
            return "This is not a plain GameCube disc image. Compressed images (RVZ, GCZ, CISO, NKit) must be converted to ISO first, for example with Dolphin.";
        string id = Encoding.ASCII.GetString(head, 0, 6);
        if (id != "GCCP01" && id != "GCCE01" && id != "GCCJGC") return "This is the disc of another game (" + id + ").";
        return null;
    }

    // ---- for RecompLauncher

    /// Where the launcher wants everything the game writes. The game is in a folder of its own there, laid out like any other installation.
    static string LaunchersFolder() {
        string data = Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA");
        return Path.Combine(string.IsNullOrEmpty(data) ? Path.Combine(Path.GetDirectoryName(Application.ExecutablePath), "recompdata") : Path.GetFullPath(data), "app");
    }

    static string Hash(Stream s) { using (SHA256 h = SHA256.Create()) return BitConverter.ToString(h.ComputeHash(s)).Replace("-", ""); }
    static string DiscOf(string file) {
        byte[] id = new byte[6];
        try { using (FileStream f = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) f.Read(id, 0, 6); } catch (Exception) { return ""; }
        return Encoding.ASCII.GetString(id);
    }
    static string About(string file) { FileInfo f = new FileInfo(file); return f.Length + " " + f.LastWriteTimeUtc.Ticks; }

    // An .obb whose pictures could not be kept is not tried again at every start.
    static string Tried(string folder) { return Path.Combine(folder, "remaster.failed.txt"); }
    static void NoteTried(Wishes w) {
        try { if (w.Obb != "" && !Installed.HasPictures(w.To)) File.WriteAllText(Tried(w.To), About(w.Obb)); else File.Delete(Tried(w.To)); } catch (Exception) { }
    }

    /// What is wrong with the .obb, null when nothing is. One that has gone since its pictures were kept is not missed.
    static string CheckObb(Wishes w) {
        if (w.Obb != "" && !File.Exists(w.Obb)) {
            if (!Installed.HasPictures(w.To)) return "The remaster's data file was not found: " + w.Obb;
            w.Obb = "";
        }
        if (w.Obb == "") return null;
        byte[] start = new byte[4];
        using (FileStream f = new FileStream(w.Obb, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) f.Read(start, 0, 4);
        return start[0] == 'P' && start[1] == 'K' && start[2] == 3 && start[3] == 4 ? null : "This is not the remaster's data file. It should be the large .obb file of the Android version (its name starts with \"main.\").";
    }

    /// The launcher runs this after every new release, so it looks first whether there is anything to do.
    static int Prepare(Wishes w) {
        StreamWriter say = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)); say.AutoFlush = true;
        try {
            say.WriteLine("progress 0.01 Checking the game");
            w.To = LaunchersFolder(); w.Shortcut = w.Ours = false;
            string built = Path.Combine(w.To, "built.txt"), disc = Path.Combine(w.To, "game\\sys\\boot.bin");
            string wrong = w.Iso == "" ? null : CheckDisc(w);
            if (wrong != null) throw new WrongDisc(wrong);
            wrong = CheckObb(w);
            if (wrong != null) throw new WrongObb(wrong);
            string kit; using (Attached a = Attached.Open(Application.ExecutablePath)) kit = Hash(a);
            string list = w.Servers == null ? "" : Hash(new MemoryStream(Encoding.UTF8.GetBytes(w.Servers)));
            string textures = w.Obb != "" ? About(w.Obb) : "";
            string[] was = File.Exists(built) ? File.ReadAllLines(built) : new string[0];
            string id = w.Iso != "" ? DiscOf(w.Iso) : DiscOf(disc);
            string[] now = { kit, id, list, textures };
            bool unpacked = Installed.HasDisc(w.To), there = unpacked && Installed.In(w.To);
            bool same = there && was.Length == 4 && was[0] == now[0] && was[1] == now[1] && was[2] == now[2];
            if (same && (textures == "" || was[3] == textures && Installed.HasPictures(w.To))) { say.WriteLine("progress 1 Already built"); return 0; }
            w.OnlyTextures = same;
            if (unpacked && id == DiscOf(disc)) w.Iso = "";          // the unpacked files do, also in a folder copied from elsewhere
            else if (w.Iso == "") throw new WrongDisc("Please choose your disc image.");
            wrong = w.To.Length > LongestFolder ? "The game's folder has too long a path for Windows. Please move your library to a folder with a shorter one: " + w.To
                  : Installed.Running(w.To) ? "The game is still running. Please close it first." : null;
            if (wrong != null) throw new Failure(wrong);
            if (File.Exists(built) && !same) File.Delete(built);
            Work job = new Work(); double at = .02;
            job.Tell = delegate(string title, int part) {
                Match m = Regex.Match(title, "^(.*) \\((\\d) of (\\d)\\)$");
                string steps = m.Success ? m.Groups[3].Value : "";
                double[] ends = steps == "6" ? new double[] { .05, .1, .18, .45, .47, .53, .99 } : steps == "5" ? new double[] { .05, .1, .2, .5, .52, .99 }
                              : w.OnlyTextures ? new double[] { .1, steps == "1" ? .99 : .2, .99 } : new double[] { .05, .15, .35, .95, .99 };
                int step = m.Success ? int.Parse(m.Groups[2].Value) : 0; double from = step == 0 ? .02 : ends[step - 1];
                at = Math.Max(at, from + (ends[step] - from) * part / 100);
                say.WriteLine("progress " + at.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture) + " " + (m.Success ? m.Groups[1].Value : title));
            };
            job.Run(w);
            NoteTried(w);
            if (job.Note != "") { say.WriteLine(job.Note); now[3] = ""; }          // tried again the next time
            File.WriteAllLines(built, now);
            say.WriteLine("progress 1 Done");
            return 0;
        } catch (WrongDisc e) { say.WriteLine("wrong-input game " + e.Message.Replace('\n', ' ')); }
        catch (WrongObb e) { say.WriteLine("wrong-input remaster " + e.Message.Replace('\n', ' ')); }
        catch (Exception e) { say.WriteLine(e.Message); }
        return 1;
    }

    /// Stays until the game ends, so that the launcher knows how long it was played.
    static int Play(string link, string obb) {
        string folder = LaunchersFolder(), game = Path.Combine(folder, "FFCCOnline.exe");
        if (!File.Exists(game)) { MessageBox.Show("The game is not set up yet. Please set it up in your launcher first.", "FFCC Online", MessageBoxButtons.OK, MessageBoxIcon.Information); return 1; }
        if (obb != "" && !Installed.HasPictures(folder) && !Installed.Running(folder)) KeepPictures(folder, obb);
        ProcessStartInfo i = new ProcessStartInfo(game, link == null ? "" : "\"" + link + "\"");
        i.UseShellExecute = false; i.WorkingDirectory = folder;
        i.EnvironmentVariables["RECOMPLAUNCHER"] = "1";              // also when a web page started us
        i.EnvironmentVariables["FFCC_STARTED_BY"] = Application.ExecutablePath;
        using (Process p = Process.Start(i)) { Together.Add(p, false); p.WaitForExit(); return p.ExitCode; }
    }

    /// The .obb is chosen, but its pictures are not there: they and the textures are made before the game starts. It starts whatever comes of it.
    static void KeepPictures(string folder, string obb) {
        try {
            Wishes w = new Wishes(); w.To = folder; w.Obb = obb; w.OnlyTextures = true; w.Links = w.Shortcut = w.Ours = false;
            if (!File.Exists(obb) || File.Exists(Tried(folder)) && File.ReadAllText(Tried(folder)) == About(obb)) return;
            SetProcessDPIAware(); Application.EnableVisualStyles();
            using (Waiting wait = new Waiting(w)) Application.Run(wait);
            NoteTried(w);
        } catch (Exception) { }
    }

    [STAThread] static int Main(string[] args) {
        // A link comes from a web page: whatever is with it, it only ever starts the game that is here.
        if (args.Length == 2 && args[0].ToLowerInvariant() == "/play" && args[1].StartsWith("/obb=")) return Play(null, args[1].Substring(5));
        if (args.Length > 0 && args[0].ToLowerInvariant() == "/play") return Play(args.Length == 2 && args[1].StartsWith("ffcconline:", StringComparison.OrdinalIgnoreCase) && args[1].IndexOf('"') < 0 && !args[1].EndsWith("\\") ? args[1] : null, "");
        Wishes w = new Wishes(); bool quiet = false, prepare = false;
        for (int i = 0; i < args.Length; ++i) {
            string a = args[i].ToLowerInvariant(), next = i + 1 < args.Length ? args[i + 1] : "";
            if (a == "/quiet") quiet = true;
            else if (a == "/prepare") prepare = true;
            else if (a.StartsWith("/iso=")) w.Iso = args[i].Substring(5);
            else if (a.StartsWith("/obb=")) w.Obb = args[i].Substring(5);
            else if (a == "/noshortcut") w.Shortcut = false;
            else if (a == "/nolinks") w.Links = false;
            else if (a == "/iso") { w.Iso = next; ++i; }
            else if (a == "/to") { w.To = next; ++i; }
            else if (a == "/obb") { w.Obb = next; ++i; }
            else if (a == "/servers") { w.Servers = File.ReadAllText(next); ++i; }
        }
        string here = Path.GetDirectoryName(Application.ExecutablePath);
        // A list beside the setup wins over the one that comes with it, so that it can be passed on with another server.
        if (w.Servers == null && File.Exists(Path.Combine(here, "servers.txt"))) w.Servers = File.ReadAllText(Path.Combine(here, "servers.txt"));
        if (prepare) return Prepare(w);
        if (w.To == "") w.To = Installed.Find() ?? "";
        if (w.To == "") {
            w.To = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Games\\" + Folder);
        }
        if (quiet) {
            int code = 1; string text;
            try {
                string wrong = Check(w); if (wrong != null) throw new Failure(wrong);
                Work job = new Work(); job.Run(w); text = "Installed: " + job.Exe + (job.Note == "" ? "" : "\n" + job.Note); code = 0;
            } catch (Exception e) { text = e.Message; }
            string log = Environment.GetEnvironmentVariable("FFCC_SETUP_RESULT");
            if (!string.IsNullOrEmpty(log)) File.WriteAllText(log, text + "\n");
            return code;
        }
        SetProcessDPIAware();
        Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
        try {
            if (w.Iso == "") foreach (string f in Directory.GetFiles(here, "*.iso")) { w.Iso = f; break; }
            if (w.Obb == "" && !Installed.HasPictures(w.To)) foreach (string f in Directory.GetFiles(here, "*.obb")) { w.Obb = f; break; }
            Application.Run(new Window(w));
            return 0;
        } catch (Exception e) { MessageBox.Show(e.Message, "Crystal Chronicles PC port setup", MessageBoxButtons.OK, MessageBoxIcon.Error); return 1; }
    }
}
