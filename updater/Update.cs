// Built with the Windows .NET Framework compiler. No Qt or CAD DLLs may be loaded
// here: the viewer has to exit before its files can be replaced.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Json;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

internal static class Update
{
    const string Repo = "Lev1nOnAPr4yer/cadscoutlite";
    const string Viewer = "CADscout.exe", Helper = "CADscoutUpdate.exe", Manifest = "CADscout-files.txt";
    const long MaxDownload = 256L << 20;
    static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
    static readonly StringComparer Names = StringComparer.OrdinalIgnoreCase;

    [DataContract]
    internal class Asset
    {
        [DataMember] public string name;
        [DataMember] public string digest;
        [DataMember] public long size;
        public Version Version;
    }
    [DataContract]
    class Release
    {
        [DataMember] public bool draft;
        [DataMember] public bool prerelease;
        [DataMember] public string tag_name;
        [DataMember] public Asset[] assets;
    }

    internal static Asset Parse(Stream source)
    {
        var release = (Release)new DataContractJsonSerializer(typeof(Release)).ReadObject(source);
        if (!release.draft && !release.prerelease && release.tag_name == "latest") {
            foreach (var a in release.assets) {
                Match m = Regex.Match(a.name ?? "", @"\ACADscout-([0-9]+\.[0-9]+\.[0-9]+)-windows\.zip\z");
                if (!m.Success || a.size < 1 || a.size > MaxDownload ||
                    !Regex.IsMatch(a.digest ?? "", @"\Asha256:[a-f0-9]{64}\z")) continue;
                a.Version = Version.Parse(m.Groups[1].Value);
                if (a.Version.ToString() == m.Groups[1].Value) return a;
            }
        }
        throw new InvalidDataException("A verified Windows release is unavailable.");
    }

    static HttpWebResponse Get(string url, int timeout)
    {
        var r = (HttpWebRequest)WebRequest.Create(url);
        r.UserAgent = "CADscout-Windows";
        r.Timeout = r.ReadWriteTimeout = timeout;
        r.AllowAutoRedirect = false;
        return (HttpWebResponse)r.GetResponse();
    }

    static Asset Latest()
    {
        using (var response = Get("https://api.github.com/repos/" + Repo + "/releases/latest", 10000)) {
            if (response.StatusCode != HttpStatusCode.OK) throw new InvalidDataException();
            using (var data = response.GetResponseStream()) return Parse(data);
        }
    }

    static Asset Expected(string version)
    {
        Asset asset = Latest();
        Version current = Assembly.GetExecutingAssembly().GetName().Version;
        if (asset.Version.ToString() != version || asset.Version <= current)
            throw new InvalidDataException("The GitHub release has changed. Please check again.");
        return asset;
    }

    internal static void Verify(Stream file, Asset asset)
    {
        using (var sha = SHA256.Create()) {
            if (file.Length != asset.size ||
                "sha256:" + BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "").ToLowerInvariant() != asset.digest)
                throw new InvalidDataException("The download did not match the GitHub checksum.");
        }
        file.Position = 0;
    }

    static void Download(Asset asset, string zip)
    {
        string url = "https://github.com/" + Repo + "/releases/download/latest/" + asset.name;
        for (int hop = 0; hop < 4; ++hop) {
            using (var response = Get(url, 30000)) {
                if (response.StatusCode != HttpStatusCode.OK) {
                    var redirect = new Uri(response.Headers["Location"]);
                    if (redirect.Scheme != "https" || !redirect.IsDefaultPort ||
                        !redirect.Host.EndsWith(".githubusercontent.com", StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Unexpected release host.");
                    url = redirect.AbsoluteUri;
                    continue;
                }
                using (var input = response.GetResponseStream())
                using (var output = new FileStream(zip, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None)) {
                    byte[] buffer = new byte[65536];
                    int count;
                    while ((count = input.Read(buffer, 0, buffer.Length)) > 0) {
                        if (output.Length + count > asset.size) throw new InvalidDataException();
                        output.Write(buffer, 0, count);
                    }
                    output.Position = 0;
                    Verify(output, asset);
                }
                return;
            }
        }
        throw new InvalidDataException("Too many redirects.");
    }

    // Only the files shipped by this Windows package may be moved. No absolute paths,
    // extra directories, alternate streams, symlinks or traversal from either manifest.
    static string PackagePath(string relative)
    {
        string name = relative.Replace('\\', '/');
        if (!Regex.IsMatch(name, @"\A(CADscout\.exe|CADscoutUpdate\.exe|CADscout-files\.txt|LICENSE|THIRD-PARTY-NOTICES\.txt|platforms/qwindows\.dll|[a-zA-Z0-9_+-][a-zA-Z0-9_.+-]*\.dll)\z"))
            throw new InvalidDataException("Unexpected package file.");
        return name;
    }

    static HashSet<string> FileList(string root)
    {
        var files = new HashSet<string>(Names);
        foreach (var line in File.ReadAllLines(Path.Combine(root, Manifest)))
            if (line.Length != 0 && !files.Add(PackagePath(line))) throw new InvalidDataException();
        foreach (var name in new[] {Viewer, Helper, Manifest, "Qt6Core.dll", "platforms/qwindows.dll"})
            if (!files.Contains(name)) throw new InvalidDataException("Incomplete CADscout folder.");
        return files;
    }

    static HashSet<string> Extract(Stream file, string stage)
    {
        var names = new HashSet<string>(Names);
        long remaining = 1024L << 20;
        using (var archive = new ZipArchive(file, ZipArchiveMode.Read, true)) {
            foreach (var e in archive.Entries) {
                string path = e.FullName.Replace('\\', '/');
                if (path == "CADscout/" || path == "CADscout/platforms/") continue;
                if (!path.StartsWith("CADscout/", StringComparison.Ordinal)) throw new InvalidDataException();
                string name = PackagePath(path.Substring("CADscout/".Length));
                if (!names.Add(name) || e.Length < 1 || e.Length > remaining) throw new InvalidDataException();
                remaining -= e.Length;
                using (var output = new FileStream(Path.Combine(stage, name), FileMode.CreateNew))
                using (var input = e.Open()) {
                    byte[] buffer = new byte[65536];
                    int count;
                    while ((count = input.Read(buffer, 0, buffer.Length)) > 0) {
                        if (output.Length + count > e.Length) throw new InvalidDataException();
                        output.Write(buffer, 0, count);
                    }
                    if (output.Length != e.Length) throw new InvalidDataException();
                }
            }
        }
        if (!names.SetEquals(FileList(stage))) throw new InvalidDataException("The package file list is incomplete.");
        return names;
    }

    internal static void Replace(string root, Stream zip, Asset asset)
    {
        // Hash and unpack the same open stream, including when Windows has requested administrator approval.
        Verify(zip, asset);
        if ((File.GetAttributes(Path.Combine(root, "platforms")) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidDataException("The platforms folder is a link.");
        var previous = FileList(root);
        string work = Path.Combine(root, ".cadscout-" + Guid.NewGuid().ToString("N"));
        string stage = Path.Combine(work, "new"), backup = Path.Combine(work, "old");
        bool keepBackup = false;
        try {
            Directory.CreateDirectory(Path.Combine(stage, "platforms"));
            Directory.CreateDirectory(Path.Combine(backup, "platforms"));
            var next = Extract(zip, stage);
            foreach (string name in next)
                if (!previous.Contains(name) && File.Exists(Path.Combine(root, name)))
                    throw new IOException("An unrelated file already exists: " + name);

            // Move the old EXE out first and publish the new one last. All renames stay on one volume.
            var saved = new List<string>();
            var installed = new List<string>();
            try {
                previous.Remove(Viewer);
                var old = new List<string>(previous);
                old.Insert(0, Viewer);
                foreach (string name in old) {
                    string path = Path.Combine(root, name);
                    if (!File.Exists(path)) continue;
                    File.Move(path, Path.Combine(backup, name));
                    saved.Add(name);
                }
                next.Remove(Viewer);
                var incoming = new List<string>(next);
                incoming.Add(Viewer);
                foreach (string name in incoming) {
                    File.Move(Path.Combine(stage, name), Path.Combine(root, name));
                    installed.Add(name);
                }
            } catch {
                keepBackup = true;
                foreach (string name in installed) File.Delete(Path.Combine(root, name));
                saved.Reverse();
                foreach (string name in saved) File.Move(Path.Combine(backup, name), Path.Combine(root, name));
                keepBackup = false;
                throw;
            }
        } finally {
            if (!keepBackup) {
                try { Directory.Delete(work, true); } catch (IOException) {} catch (UnauthorizedAccessException) {}
            }
        }
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int MessageBox(IntPtr hwnd, string message, string title, uint flags);

    static void CheckClosed()
    {
        foreach (Process p in Process.GetProcessesByName("CADscout")) {
            using (p) {
                try {
                    if (Names.Equals(p.MainModule.FileName, Path.Combine(Root, Viewer)))
                        throw new IOException("Close the other CADscout windows before updating.");
                } catch (InvalidOperationException) {} // the window just closed
            }
        }
    }

    static void Apply(string version, string zip)
    {
        CheckClosed();
        var asset = Expected(version);
        using (var stream = new FileStream(zip, FileMode.Open, FileAccess.Read, FileShare.Read))
            Replace(Root, stream, asset);
    }

    static void Finish(int pid, string version, string zip)
    {
        try {
            using (var viewer = Process.GetProcessById(pid)) {
                if (!viewer.WaitForExit(60000)) throw new IOException("CADscout is still running.");
            }
        } catch (ArgumentException) {} // viewer already closed

        try {
            CheckClosed();
            try {
                string probe = Path.Combine(Root, Path.GetRandomFileName());
                using (File.Create(probe, 4096, FileOptions.DeleteOnClose)) {}
            } catch (UnauthorizedAccessException) {
                // Elevate only the installed helper. It fetches the trusted digest again itself.
                var info = new ProcessStartInfo(Path.Combine(Root, Helper),
                    "--apply " + version + " \"" + zip + "\"") {
                    WorkingDirectory = Root, UseShellExecute = true, Verb = "runas"
                };
                using (var elevated = Process.Start(info)) elevated.WaitForExit();  // elevated worker reports errors
                return;
            }
            Apply(version, zip);
        } finally {
            // The original, unelevated process reopens the viewer, also after a cancelled UAC prompt.
            if (File.Exists(Path.Combine(Root, Viewer)))
                Process.Start(new ProcessStartInfo(Path.Combine(Root, Viewer)) { WorkingDirectory = Root, UseShellExecute = false });
        }
    }

    static int Main(string[] args)
    {
        bool interactive = false;
        try {
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            if (args.Length == 1 && args[0] == "--version") {
                Console.WriteLine(Assembly.GetExecutingAssembly().GetName().Version.ToString(3));
                return 0;
            }
            if (args.Length == 1 && args[0] == "--check") {
                Console.WriteLine(Latest().Version);
                return 0;
            }
            if (args.Length < 3 || !Regex.IsMatch(args[1], @"\A[0-9]+\.[0-9]+\.[0-9]+\z")) return 1;
            string zip = Path.GetFullPath(args[2]);
            if (Path.GetFileName(zip) != "CADscout.zip") return 1;
            if (args[0] == "--download") {
                Download(Expected(args[1]), zip);
                return 0;
            }
            interactive = true;
            if (args[0] == "--apply") {
                Apply(args[1], zip);
            } else if (args[0] == "--finish" && args.Length == 4) {
                string dir = Path.GetDirectoryName(zip);
                if (!Names.Equals(Path.GetDirectoryName(dir), Path.GetTempPath().TrimEnd(Path.DirectorySeparatorChar)) ||
                    !Regex.IsMatch(Path.GetFileName(dir), @"\ACADscoutUpdate-[A-Za-z0-9]+\z") ||
                    (File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0) return 1;
                try { Finish(int.Parse(args[3]), args[1], zip); }
                finally {
                    try { File.Delete(zip); Directory.Delete(dir); } catch (IOException) {} catch (UnauthorizedAccessException) {}
                }
            } else return 1;
            return 0;
        } catch (Exception ex) {
            if (interactive) MessageBox(IntPtr.Zero, "CADscout could not complete the update.\n\n" + ex.Message +
                "\n\nYou can also download the ZIP from GitHub.", "CADscout update", 0x30);
            return 1;
        }
    }
}
