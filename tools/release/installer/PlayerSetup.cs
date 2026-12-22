// SmashTV.exe: the one file a player downloads and runs.
//
// First run: add a Start menu shortcut, ask for the player's own retail L8 ROM
// ZIP and build the native game from it (progress window, no console). The
// private build kit (embedded, no game data) is unpacked to
// %LOCALAPPDATA%\Programs\SmashTV\<kit hash> for the build only and removed
// afterwards, together with anything earlier releases left (RemoveLeftovers). Every later run
// verifies the built game and starts it directly: no unpacking, Python or prompts.
// A new SmashTV.exe rebuilds from the ROM already imported, without asking.
// Hold Shift while starting (or pass --select-rom) to choose a different ROM.
// A portable.txt beside SmashTV.exe (or --portable) keeps everything in a
// "data" folder beside the exe instead of AppData.
using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

internal static class PlayerSetup {
    const string Title = "Smash T.V.";
    const int ExitUsage = 64;
    const int ExitPrepare = 65;
    const int ExitPlayer = 66;
    const int ExitLaunch = 67;
    // STV_INSTALL_ROOT is a test override: everything (no shortcut) under one folder.
    static readonly string TestRoot = Environment.GetEnvironmentVariable("STV_INSTALL_ROOT");
    static readonly string LocalData = string.IsNullOrEmpty(TestRoot)
        ? Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData) : TestRoot;
    static readonly string LegacyData = Path.Combine(LocalData, "SmashTV");
    static string InstallParent = Path.Combine(LocalData, "Programs", "SmashTV");
    static string State = Path.Combine(LegacyData, "native-player");
    // Portable mode: a portable.txt beside SmashTV.exe (or --portable, which
    // writes it) keeps the kit, built player, ROM copy, settings, saves, logs and
    // leaderboard id in a "data" folder beside the exe. Nothing goes to AppData
    // and no Start menu shortcut is made, so the folder can move between PCs.
    static string PortableData;
    const string PortableMarker = "portable.txt";
    static readonly string[] SaveFiles = {
        "cmos-l8.bin", "cmos-l8-16x9.bin", "pc-settings.cfg", "keys.cfg", "profile.cfg", "net.cfg",
        "leaderboard-url.txt",
        "achievements.txt", "room_splits.txt", "service-adjust.bin"
    };

    static string Sha256(string path) {
        using (var sha = SHA256.Create())
        using (var stream = File.OpenRead(path))
            return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "").ToLowerInvariant();
    }

    static Mutex setupLock;    // held during setup; null once released for a running game

    [STAThread]
    static int Main(string[] args) {
        Application.EnableVisualStyles();
        try {
            using (setupLock = new Mutex(false, "Local\\SmashTV-Launcher")) {
                try { setupLock.WaitOne(); } catch (AbandonedMutexException) {}
                // The game has its own copy of everything it needs, so no exit leaves build files behind.
                try { return Run(args); } finally {
                    if (setupLock != null) { RemoveLeftovers(); setupLock.ReleaseMutex(); }
                }
            }
        } catch (Exception e) {
            if (IsRecompLauncher()) {
                if (BlockedByPolicy(e)) Console.Error.WriteLine(SmartAppControlText);
                Console.Error.WriteLine(e.ToString());
                return Array.IndexOf(args, "--prepare") >= 0 ? ExitPrepare : ExitLaunch;
            }
            MessageBox.Show(BlockedByPolicy(e) ? SmartAppControlText : e.Message, Title,
                            MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }

    // Smart App Control (Windows 11) only runs signed or Microsoft-reputable code.
    // The player is compiled and linked on this PC from the user's own ROM, so it
    // can never carry a publisher signature or cloud reputation: with SAC in
    // enforce mode Windows blocks it (and any unsigned kit tool) at start.
    // VerifiedAndReputablePolicyState: 0 off, 1 enforce, 2 evaluation.
    const string SmartAppControlText =
        "Windows Smart App Control blocks Smash T.V.\r\n\r\n" +
        "Smash T.V. builds the game on this PC from your own ROM, so the finished game " +
        "is new to Microsoft and has no publisher signature. Smart App Control blocks " +
        "every such program, even when SmashTV.exe itself is signed.\r\n\r\n" +
        "To play, open Windows Security > App & browser control > Smart App Control " +
        "settings and choose Off, then start SmashTV.exe again. On some Windows " +
        "versions Smart App Control cannot be turned back on without resetting Windows.";

    static bool SmartAppControlEnforced() {
        try {
            object v = Microsoft.Win32.Registry.GetValue(
                @"HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Control\CI\Policy",
                "VerifiedAndReputablePolicyState", null);
            return v is int && (int)v == 1;
        } catch (Exception) { return false; }
    }

    // Code-integrity refusals of CreateProcess: 4551 ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION
    // (Smart App Control / App Control), 577 ERROR_INVALID_IMAGE_HASH, 1260 blocked by policy.
    static bool BlockedByPolicy(Exception e) {
        for (; e != null; e = e.InnerException) {
            var w = e as Win32Exception;
            if (w != null && (w.NativeErrorCode == 4551 || w.NativeErrorCode == 577 ||
                              w.NativeErrorCode == 1260)) return true;
        }
        return false;
    }

    static bool IsRecompLauncher() {
        return Environment.GetEnvironmentVariable("RECOMPLAUNCHER") == "1";
    }

    static int Run(string[] args) {
        if (IsRecompLauncher()) return RunRecompLauncher(args);
        if (SmartAppControlEnforced() &&
            MessageBox.Show(SmartAppControlText + "\r\n\r\nSmart App Control is on. Continue anyway?",
                            Title, MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
            return 1;
        // A ROM ZIP or folder dropped onto SmashTV.exe (or passed on the command line).
        string dropped = null;
        foreach (var arg in args)
            if ((arg.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) && File.Exists(arg)) || Directory.Exists(arg))
                dropped = Path.GetFullPath(arg);
        Player migrate = null;
        if (EnablePortable(args)) {
            // First portable start on a PC that already set up the AppData player:
            // reuse its ROM copy (unless a ROM was given) and bring settings and saves along.
            if (Player.Load(State) == null) {
                var old = dropped == null ? Player.Load(Path.Combine(LegacyData, "native-player")) : null;
                if (old != null && old.RomIntact()) migrate = old;
                CopySaves(LegacyData, PortableData);
            }
        }
        if (PortableData == null) InstallLauncher();
        Directory.CreateDirectory(State);
        if (migrate != null && Build(migrate.Rom, "Setting up portable Smash T.V. from your imported ROM...")) {
            var built = Player.Load(State);
            if (built != null && built.Verify()) return Launch(built);
        }
        string kitId = EmbeddedKitId();
        bool choose = Array.IndexOf(args, "--select-rom") >= 0 || (Control.ModifierKeys & Keys.Shift) != 0;
        if (dropped != null) {
            if (Build(dropped, "Building Smash T.V. from your ROM...")) {
                var built = Player.Load(State);
                if (built != null && built.Verify()) return Launch(built);
            }
            MessageBox.Show("That ZIP could not be used. Choose a complete retail Smash T.V. L8 set.\n\nDetails: " +
                            Path.Combine(State, "setup.log"), Title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            choose = true;
        }

        Player player = Player.Load(State);
        if (!choose && player != null && player.Kit == kitId && player.Verify()) return Launch(player);

        // Same ROM, new kit (or a damaged build): rebuild without asking.
        if (!choose && player != null && player.RomIntact()) {
            string previous = Path.Combine(Path.GetTempPath(), "SmashTV-" + Guid.NewGuid().ToString("N") + ".zip");
            File.Copy(player.Rom, previous);
            try {
                if (Build(previous, "Updating Smash T.V. for this version...")) {
                    player = Player.Load(State);
                    if (player != null && player.Verify()) return Launch(player);
                }
            } finally { try { File.Delete(previous); } catch (IOException) {} }
        }

        using (var picker = new OpenFileDialog()) {
            picker.Title = "Smash T.V. - choose your retail L8 ROM ZIP";
            picker.Filter = "ROM archives (*.zip)|*.zip";
            while (picker.ShowDialog() == DialogResult.OK) {
                if (Build(picker.FileName, "Building Smash T.V. from your ROM...")) {
                    player = Player.Load(State);
                    if (player != null && player.Verify()) return Launch(player);
                }
                MessageBox.Show("That ZIP could not be used. Choose a complete retail Smash T.V. L8 set " +
                                "(for a split set, keep the parent smashtv.zip beside it).\n\nDetails: " +
                                Path.Combine(State, "setup.log"), Title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }
        return 0;
    }

    static int RunRecompLauncher(string[] args) {
        bool prepare = Array.IndexOf(args, "--prepare") >= 0;
        bool play = Array.IndexOf(args, "--play") >= 0;
        string data = Argument(args, "--data") ??
                      Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA");
        if (string.IsNullOrEmpty(data) || (prepare == play)) return ExitUsage;
        if (SmartAppControlEnforced()) Console.Error.WriteLine("warning: " + SmartAppControlText);
        data = Path.GetFullPath(data);
        Directory.CreateDirectory(data);
        string state = Path.Combine(data, "native-player");
        InstallParent = Path.Combine(data, "cache", "kits");
        Directory.CreateDirectory(State = state);
        if (prepare) {
            string rom = Argument(args, "--rom") ?? Argument(args, "--game");
            if (!string.IsNullOrEmpty(rom) && (File.Exists(rom) || Directory.Exists(rom)))
                return BuildHeadless(state, Path.GetFullPath(rom)) ? 0 : ExitPrepare;
            // prepare.keeps_copy: the launcher reruns this step without the copy.
            // Rebuild from the normalized L8 set kept by the previous build.
            var kept = Player.Load(state);
            if (kept == null || !kept.RomIntact()) {
                Console.Error.WriteLine("The complete retail L8 ROM ZIP was not selected.");
                return ExitUsage;
            }
            string previous = Path.Combine(Path.GetTempPath(), "SmashTV-" + Guid.NewGuid().ToString("N") + ".zip");
            File.Copy(kept.Rom, previous);
            try { return BuildHeadless(state, previous) ? 0 : ExitPrepare; }
            finally { try { File.Delete(previous); } catch (IOException) {} }
        }
        var player = Player.Load(state);
        // A newer SmashTV.exe than the one that built this player: rebuild from the
        // retail copy kept by the last setup, so an update never asks for setup again.
        // If the rebuild fails, keep playing the verified older build.
        if (player != null && player.Kit != EmbeddedKitId() && player.RomIntact()) {
            string previous = Path.Combine(Path.GetTempPath(), "SmashTV-" + Guid.NewGuid().ToString("N") + ".zip");
            File.Copy(player.Rom, previous);
            try {
                if (BuildHeadless(state, previous)) player = Player.Load(state);
                else Console.Error.WriteLine("Updating the player failed; starting the previous build. See logs/setup.log.");
            } finally { try { File.Delete(previous); } catch (IOException) {} }
        }
        if (player == null || !player.Verify()) {
            Console.Error.WriteLine("The prepared Smash T.V. player is missing or incomplete.");
            return ExitPlayer;
        }
        RemoveLeftovers();    // before play: this process waits for the game to exit
        return LaunchAndWait(player, data, PassThrough(args));
    }

    static string Argument(string[] args, string name) {
        for (int i = 0; i < args.Length; ++i) {
            if (args[i].StartsWith(name + "=", StringComparison.Ordinal)) return args[i].Substring(name.Length + 1);
            if (args[i] == name && i + 1 < args.Length) return args[i + 1];
        }
        return null;
    }

    static string[] PassThrough(string[] args) {
        var result = new System.Collections.Generic.List<string>();
        for (int i = 0; i < args.Length; ++i) {
            string arg = args[i];
            if (arg == "--play" || arg == "--prepare") continue;
            if (arg == "--data" || arg == "--rom" || arg == "--game") { ++i; continue; }
            if (arg.StartsWith("--data=", StringComparison.Ordinal) ||
                arg.StartsWith("--rom=", StringComparison.Ordinal) ||
                arg.StartsWith("--game=", StringComparison.Ordinal)) continue;
            result.Add(arg);
        }
        return result.ToArray();
    }

    static int Launch(Player player) {
        var start = new ProcessStartInfo(player.Exe) {
            WorkingDirectory = Path.GetDirectoryName(player.Exe),
            UseShellExecute = false
        };
        start.EnvironmentVariables["STV_HOST_ROM_ZIP"] = player.Rom;
        if (PortableData != null) {
            start.Arguments = QuoteArguments(new[] { "--data=" + PortableData, "--portable" });
            start.EnvironmentVariables["STV_HOST_DATA"] = PortableData;
        }
        Process.Start(start).Dispose();
        return 0;
    }

    // ---- portable mode -------------------------------------------------------
    static bool EnablePortable(string[] args) {
        string self = Path.GetDirectoryName(Path.GetFullPath(Assembly.GetExecutingAssembly().Location));
        string marker = Path.Combine(self, PortableMarker);
        bool requested = Array.IndexOf(args, "--portable") >= 0;
        if (!requested && !File.Exists(marker)) return false;
        string data = Path.Combine(self, "data");
        try {
            Directory.CreateDirectory(data);
            if (!File.Exists(marker))
                File.WriteAllText(marker, "Smash T.V. portable mode: settings, saves and the built player " +
                                          "are kept in the data folder beside SmashTV.exe.\r\n" +
                                          "Delete this file to go back to the per-user AppData install.\r\n");
        } catch (IOException e) {
            throw NotWritable(self, e);
        } catch (UnauthorizedAccessException e) {
            throw NotWritable(self, e);
        }
        PortableData = data;
        InstallParent = Path.Combine(data, "cache", "kits");
        State = Path.Combine(data, "native-player");
        return true;
    }

    static Exception NotWritable(string folder, Exception inner) {
        return new IOException("Portable mode needs a folder you can write to. Move SmashTV.exe out of " +
                               folder + " (for example to your Desktop or a USB drive) and try again.", inner);
    }

    // Copy settings and saves that the portable folder does not have yet. The
    // shared leaderboard id comes along too, so scores keep the same identity.
    static void CopySaves(string from, string to) {
        if (!Directory.Exists(from)) return;
        Directory.CreateDirectory(to);
        try {
            foreach (string path in SaveFiles.Select(name => Path.Combine(from, name))
                         .Concat(Directory.GetFiles(from, "room-scores-*.bin"))) {
                string target = Path.Combine(to, Path.GetFileName(path));
                if (File.Exists(path) && !File.Exists(target)) File.Copy(path, target);
            }
            string id = Path.Combine(LocalData, "RecompLeaderboard", "install-id.txt");
            string idTarget = Path.Combine(to, "leaderboard", "install-id.txt");
            if (File.Exists(id) && !File.Exists(idTarget)) {
                Directory.CreateDirectory(Path.GetDirectoryName(idTarget));
                File.Copy(id, idTarget);
            }
        } catch (IOException) {
        } catch (UnauthorizedAccessException) {}    // a missing copy only means defaults
    }

    static int LaunchAndWait(Player player, string data, string[] arguments) {
        var start = new ProcessStartInfo(player.Exe) {
            WorkingDirectory = Path.GetDirectoryName(player.Exe),
            UseShellExecute = false
        };
        start.Arguments = QuoteArguments(new[] { "--data=" + data }.Concat(arguments));
        start.EnvironmentVariables["STV_HOST_ROM_ZIP"] = player.Rom;
        start.EnvironmentVariables["STV_HOST_DATA"] = data;
        using (var process = Process.Start(start)) {
            if (process == null) return ExitLaunch;
            // Only setup needs the lock. Held here, a second SmashTV.exe would wait
            // unseen for this game to end.
            var held = setupLock;
            setupLock = null;
            held.ReleaseMutex();
            process.WaitForExit();
            return process.ExitCode;
        }
    }

    static string QuoteArguments(System.Collections.Generic.IEnumerable<string> arguments) {
        return string.Join(" ", arguments.Select(arg =>
            arg.IndexOfAny(new[] {' ', '\t', '"'}) >= 0
                ? Quote(arg)
                : arg));
    }

    // One Windows argument. Backslashes before a quote are doubled, so a drive root
    // or a trailing backslash cannot swallow the closing quote.
    static string Quote(string arg) {
        return "\"" + Regex.Replace(Regex.Replace(arg, "(\\\\*)\"", "$1$1\\\""), "(\\\\+)$", "$1$1") + "\"";
    }

    // ---- kit ---------------------------------------------------------------
    static string LongPath(string path) {
        if (path.StartsWith(@"\\?\", StringComparison.Ordinal)) return path;
        if (path.StartsWith(@"\\", StringComparison.Ordinal))
            return @"\\?\UNC\" + path.Substring(2);
        return @"\\?\" + path;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateDirectoryW(string path, IntPtr security);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern uint GetFileAttributesW(string path);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool MoveFileExW(string source, string destination, uint flags);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFileW(string path, uint access, uint share,
        IntPtr security, uint disposition, uint flags, IntPtr template);

    const uint InvalidFileAttributes = 0xffffffff;
    const uint GenericWrite = 0x40000000;
    const uint CreateAlways = 2;
    const uint FileAttributeNormal = 0x80;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct FindData {
        public uint Attributes, Created0, Created1, Accessed0, Accessed1, Written0, Written1,
                    SizeHigh, SizeLow, Reserved0, Reserved1;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 14)] public string ShortName;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr FindFirstFileW(string pattern, out FindData data);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool FindNextFileW(IntPtr find, out FindData data);

    [DllImport("kernel32.dll")]
    static extern bool FindClose(IntPtr find);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool DeleteFileW(string path);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool RemoveDirectoryW(string path);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SetFileAttributesW(string path, uint attributes);

    const uint FileAttributeReadOnly = 0x1;
    const uint FileAttributeDirectory = 0x10;
    const uint FileAttributeReparsePoint = 0x400;

    static bool WinExists(string path) {
        return GetFileAttributesW(LongPath(path)) != InvalidFileAttributes;
    }

    static string ParentPath(string path) {
        int slash = Math.Max(path.LastIndexOf('\\'), path.LastIndexOf('/'));
        return slash > 2 ? path.Substring(0, slash) : null;
    }

    static void WinCreateDirectory(string path) {
        if (WinExists(path)) return;
        string parent = ParentPath(path);
        if (!string.IsNullOrEmpty(parent) && !WinExists(parent)) WinCreateDirectory(parent);
        if (!CreateDirectoryW(LongPath(path), IntPtr.Zero) &&
            Marshal.GetLastWin32Error() != 183)
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Could not create " + path);
    }

    static System.Collections.Generic.List<FindData> WinList(string folder) {
        var found = new System.Collections.Generic.List<FindData>();
        FindData data;
        IntPtr find = FindFirstFileW(LongPath(folder) + @"\*", out data);
        if (find == new IntPtr(-1)) return found;
        try {
            do {
                if (data.Name != "." && data.Name != "..") found.Add(data);
            } while (FindNextFileW(find, out data));
        } finally { FindClose(find); }
        return found;
    }

    // Kit paths can pass MAX_PATH, which Directory.Delete cannot handle here.
    // Links are removed, never followed. Files in use stay for a later run.
    static void WinDeleteTree(string folder) {
        foreach (var item in WinList(folder)) {
            string path = LongPath(folder + @"\" + item.Name);
            bool link = (item.Attributes & FileAttributeReparsePoint) != 0;
            if ((item.Attributes & FileAttributeReadOnly) != 0) SetFileAttributesW(path, FileAttributeNormal);
            if ((item.Attributes & FileAttributeDirectory) == 0) DeleteFileW(path);
            else if (link) RemoveDirectoryW(path);
            else WinDeleteTree(path);
        }
        RemoveDirectoryW(LongPath(folder));
    }

    static Stream WinCreateFile(string path) {
        SafeFileHandle handle = CreateFileW(LongPath(path), GenericWrite, 0, IntPtr.Zero,
                                            CreateAlways, FileAttributeNormal, IntPtr.Zero);
        if (handle.IsInvalid)
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Could not create " + path);
        return new FileStream(handle, FileAccess.Write, 65536, false);
    }

    static string KitMemberPath(string root, string member) {
        if (member.Length == 0 || member.IndexOf(':') >= 0 ||
            member.StartsWith("/", StringComparison.Ordinal) ||
            member.StartsWith(@"\", StringComparison.Ordinal))
            throw new InvalidDataException("Invalid kit path " + member);
        string relative = member.Replace('/', '\\');
        foreach (string part in relative.Split('\\'))
            if (part == "." || part == "..")
                throw new InvalidDataException("Invalid kit path " + member);
        return Path.Combine(root, relative);
    }

    // The kit's identity as recorded in player.json, read without unpacking it.
    static string EmbeddedKitId() {
        using (Stream zip = Assembly.GetExecutingAssembly().GetManifestResourceStream("player.zip")) {
            if (zip == null) throw new InvalidDataException("This SmashTV.exe has no player kit.");
            using (var archive = new ZipArchive(zip, ZipArchiveMode.Read))
            using (var sha = SHA256.Create()) {
                var manifest = archive.GetEntry("manifest.json");
                if (manifest == null) throw new InvalidDataException("The player kit has no manifest.");
                using (Stream stream = manifest.Open())
                    return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "").ToLowerInvariant();
            }
        }
    }

    // Renaming first means a half-removed folder is never mistaken for a complete
    // one, and a folder still in use (a running older game) is left whole.
    static void RemoveFolder(string parent, string name) {
        string tmp = Path.Combine(parent, "tmp-" + Guid.NewGuid().ToString("N"));
        if (MoveFileExW(LongPath(Path.Combine(parent, name)), LongPath(tmp), 0)) WinDeleteTree(tmp);
    }

    static System.Collections.Generic.IEnumerable<string> Folders(string parent) {
        return WinList(parent).Where(item => (item.Attributes & FileAttributeDirectory) != 0 &&
                                             (item.Attributes & FileAttributeReparsePoint) == 0)
                              .Select(item => item.Name);
    }

    // Leave only the current player, saves, settings and logs on disk. Removes:
    // - every unpacked kit, including those each earlier release left behind;
    // - built players that player.json no longer names;
    // - what an interrupted setup left: work folders and temporary ROM copies.
    // Only names this program creates are touched (the installed SmashTV.exe and
    // anything the player put there stay). No setup runs meanwhile: the caller
    // holds the launcher mutex. Failures only postpone this to the next run.
    static void RemoveLeftovers() {
        try {
            foreach (string name in Folders(InstallParent)) {
                if (Regex.IsMatch(name, "^[0-9A-F]{24}$")) RemoveFolder(InstallParent, name);
                else if (Regex.IsMatch(name, "^tmp-[0-9a-f]{32}$")) WinDeleteTree(Path.Combine(InstallParent, name));
            }
            var player = Player.Load(State);
            string current = player != null && File.Exists(player.Exe)
                ? Path.GetFileName(Path.GetDirectoryName(player.Exe)) : null;
            foreach (string name in Folders(State)) {
                Guid id;
                if (Regex.IsMatch(name, "^tmp(-[0-9a-f]{32}|[a-z0-9_]{8})$")) WinDeleteTree(Path.Combine(State, name));
                else if (current != null && Guid.TryParseExact(name, "D", out id) &&
                         !string.Equals(name, current, StringComparison.OrdinalIgnoreCase)) RemoveFolder(State, name);
            }
            string temp = Path.GetTempPath();
            foreach (string file in Directory.GetFiles(temp, "SmashTV-*.zip"))
                if (Regex.IsMatch(Path.GetFileName(file), "^SmashTV-[0-9a-f]{32}\\.zip$")) DeleteFileW(LongPath(file));
        } catch (Exception) {}    // cleanup must never stop the game
    }

    static string ExtractKit(string installParent, bool showProgress = true) {
        using (Stream zip = Assembly.GetExecutingAssembly().GetManifestResourceStream("player.zip")) {
            if (zip == null) throw new InvalidDataException("This SmashTV.exe has no player kit.");
            string id;
            using (var sha = SHA256.Create()) id = BitConverter.ToString(sha.ComputeHash(zip)).Replace("-", "").Substring(0, 24);
            string dest = Path.Combine(installParent, id);
            if (WinExists(Path.Combine(dest, "manifest.json"))) return dest;
            if (WinExists(dest)) WinDeleteTree(dest);    // incomplete: no manifest
            WinCreateDirectory(installParent);
            zip.Position = 0;
            string tmp = Path.Combine(installParent, "tmp-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(tmp);
            using (var progress = showProgress ? new ProgressWindow("Installing Smash T.V....") : null) {
                if (progress != null) progress.Show();
                try {
                    using (var archive = new ZipArchive(zip, ZipArchiveMode.Read)) {
                        foreach (var entry in archive.Entries) {
                            string path = KitMemberPath(tmp, entry.FullName);
                            if (entry.FullName.EndsWith("/")) {
                                WinCreateDirectory(path);
                                continue;
                            }
                            WinCreateDirectory(ParentPath(path));
                            using (Stream input = entry.Open())
                            using (Stream output = WinCreateFile(path))
                                input.CopyTo(output);
                            Application.DoEvents();
                        }
                    }
                    if (!MoveFileExW(LongPath(tmp), LongPath(dest), 0))
                        throw new Win32Exception(Marshal.GetLastWin32Error(), "Could not finish extracting the player kit");
                } finally {
                    WinDeleteTree(tmp);
                }
            }
            return dest;
        }
    }

    // A stable copy of this launcher plus a Start menu shortcut to it.
    static void InstallLauncher() {
        string self = Assembly.GetExecutingAssembly().Location;
        string installed = Path.Combine(InstallParent, "SmashTV.exe");
        try {
            Directory.CreateDirectory(InstallParent);
            if (!string.Equals(Path.GetFullPath(self), Path.GetFullPath(installed), StringComparison.OrdinalIgnoreCase) &&
                (!File.Exists(installed) || Sha256(installed) != Sha256(self)))
                File.Copy(self, installed, true);
        } catch (IOException) { return; }    // another copy is running; keep it
        catch (UnauthorizedAccessException) { return; }
        if (!string.IsNullOrEmpty(TestRoot)) return;
        try {
            string programs = Environment.GetFolderPath(Environment.SpecialFolder.Programs);
            Directory.CreateDirectory(programs);
            string link = Path.Combine(programs, "Smash T.V..lnk");
            string legacy = Path.Combine(programs, "Play Smash TV.lnk");
            if (File.Exists(legacy)) File.Delete(legacy);
            dynamic shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
            dynamic shortcut = shell.CreateShortcut(link);
            shortcut.TargetPath = installed;
            shortcut.WorkingDirectory = InstallParent;
            shortcut.IconLocation = installed + ",0";
            shortcut.Description = "Smash T.V. native player (your own L8 ROM)";
            shortcut.Save();
        } catch (Exception) {}                // shortcuts are a convenience only
    }

    // ---- build ---------------------------------------------------------------
    // UTF-8 output: a folder name outside the PC's own code page must not stop the setup.
    static string SetupArguments(string kit, string state, string rom) {
        return "-I -B -X utf8 " + Quote(Path.Combine(kit, "player_setup.py")) + " --state " + Quote(state) +
               " --rom " + Quote(rom) + " --prepare-only";
    }

    static bool Build(string rom, string message) {
        string kit = ExtractKit(InstallParent);
        var start = new ProcessStartInfo(Path.Combine(kit, "python", "python.exe"),
            SetupArguments(kit, State, rom)) {
            WorkingDirectory = kit,
            StandardOutputEncoding = System.Text.Encoding.UTF8,
            StandardErrorEncoding = System.Text.Encoding.UTF8,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        start.EnvironmentVariables["PYTHONHOME"] = kit;
        using (var progress = new ProgressWindow(message))
        using (var process = new Process { StartInfo = start }) {
            var log = new System.Text.StringBuilder();
            DataReceivedEventHandler collect = (s, e) => { if (e.Data != null) lock (log) log.AppendLine(e.Data); };
            process.OutputDataReceived += collect;
            process.ErrorDataReceived += collect;
            process.Start();
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            progress.Show();
            var watch = Stopwatch.StartNew();
            while (!process.WaitForExit(50)) {
                progress.Elapsed(watch.Elapsed);
                Application.DoEvents();
            }
            process.WaitForExit();
            lock (log) File.WriteAllText(Path.Combine(State, "setup.log"), log.ToString());
            return process.ExitCode == 0;
        }
    }

    static bool BuildHeadless(string state, string rom) {
        Console.WriteLine("progress 0.02 Unpacking the build tools");
        string kit = ExtractKit(InstallParent, false);
        Console.WriteLine("progress 0.05 Verifying the selected retail L8 ROM set");
        var start = new ProcessStartInfo(Path.Combine(kit, "python", "python.exe"),
            SetupArguments(kit, state, rom)) {
            WorkingDirectory = kit,
            StandardOutputEncoding = System.Text.Encoding.UTF8,
            StandardErrorEncoding = System.Text.Encoding.UTF8,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        start.EnvironmentVariables["PYTHONHOME"] = kit;
        using (var process = new Process { StartInfo = start }) {
            var log = new System.Text.StringBuilder();
            DataReceivedEventHandler collect = (s, e) => {
                if (e.Data == null) return;
                lock (log) log.AppendLine(e.Data);
                Console.WriteLine(e.Data);
            };
            process.OutputDataReceived += collect;
            process.ErrorDataReceived += collect;
            if (!process.Start()) return false;
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            process.WaitForExit();
            string logFolder = Path.Combine(Path.GetDirectoryName(state), "logs");
            Directory.CreateDirectory(logFolder);
            lock (log) File.WriteAllText(Path.Combine(logFolder, "setup.log"), log.ToString());
            if (process.ExitCode == 0) Console.WriteLine("progress 1.0 Smash T.V. is ready to play");
            return process.ExitCode == 0;
        }
    }

    sealed class ProgressWindow : Form {
        readonly Label status = new Label();
        readonly string text;
        public ProgressWindow(string message) {
            text = message;
            Text = Title;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            ClientSize = new Size(420, 96);
            try { Icon = Icon.ExtractAssociatedIcon(Assembly.GetExecutingAssembly().Location); } catch (Exception) {}
            status.SetBounds(16, 14, 388, 36);
            status.Text = message;
            var bar = new ProgressBar { Style = ProgressBarStyle.Marquee, MarqueeAnimationSpeed = 30 };
            bar.SetBounds(16, 56, 388, 20);
            Controls.Add(status);
            Controls.Add(bar);
        }
        public void Elapsed(TimeSpan t) { status.Text = text + "\n" + (int)t.TotalSeconds + " s (first setup takes under a minute)"; }
    }

    // ---- built player record (written by player_setup.py) ---------------------
    sealed class Player {
        public string Kit, Exe, Rom, ExeHash, RomHash;
        public static Player Load(string state) {
            string marker = Path.Combine(state, "player.json");
            if (!File.Exists(marker)) return null;
            string json = File.ReadAllText(marker);
            Func<string, string> field = key => {
                var m = Regex.Match(json, "\"" + key + "\"\\s*:\\s*\"([0-9a-fA-F-]+)\"");
                return m.Success ? m.Groups[1].Value.ToLowerInvariant() : null;
            };
            string generation = field("generation");
            if (generation == null || field("kit") == null) return null;
            Guid parsed;
            if (!Guid.TryParse(generation, out parsed)) return null;
            string folder = Path.Combine(state, parsed.ToString());
            return new Player {
                Kit = field("kit"), ExeHash = field("exe"), RomHash = field("rom"),
                Exe = Path.Combine(folder, "SmashTV.exe"), Rom = Path.Combine(folder, "selected-l8.zip")
            };
        }
        public bool RomIntact() { return File.Exists(Rom) && Sha256(Rom) == RomHash; }
        public bool Verify() { return File.Exists(Exe) && Sha256(Exe) == ExeHash && RomIntact(); }
    }
}
