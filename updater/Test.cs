// Compile with /main:Test in a disposable directory as CADscoutUpdate.exe so the test
// exercises Windows file locking while replacing the running helper itself.
using System;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;

class Test
{
    static void Check(bool success)
    {
        if (!success) throw new Exception("Update test failed.");
    }

    static Update.Asset Asset(Stream zip)
    {
        zip.Position = 0;
        string digest;
        using (var sha = SHA256.Create())
            digest = BitConverter.ToString(sha.ComputeHash(zip)).Replace("-", "").ToLowerInvariant();
        string release = "{\"tag_name\":\"latest\",\"assets\":[{\"name\":\"CADscout-0.15.0-windows.zip\",\"size\":" +
            zip.Length + ",\"digest\":\"sha256:" + digest + "\"}]}";
        zip.Position = 0;
        using (var json = new MemoryStream(Encoding.UTF8.GetBytes(release))) return Update.Parse(json);
    }

    static void MustFail(Action attempt)
    {
        try { attempt(); }
        catch (InvalidDataException) { return; }
        catch (IOException) { return; }
        catch (UnauthorizedAccessException) { return; }
        throw new Exception("Invalid update was accepted.");
    }

    static void Main(string[] args)
    {
        string root = AppDomain.CurrentDomain.BaseDirectory;
        string exe = Path.Combine(root, "CADscout.exe");
        Check(!File.Exists(exe) && File.Exists(Path.Combine(root, "CADscoutUpdate.exe")));
        Directory.CreateDirectory(Path.Combine(root, "platforms"));
        File.WriteAllText(exe, "previous");
        File.WriteAllText(Path.Combine(root, "Qt6Core.dll"), "old library");
        File.WriteAllText(Path.Combine(root, "personal.stp"), "untouched");
        File.WriteAllText(Path.Combine(root, "CADscout-files.txt"),
            "CADscout.exe\nCADscoutUpdate.exe\nCADscout-files.txt\nQt6Core.dll\nplatforms/qwindows.dll\n");
        using (var malformed = new MemoryStream()) {
            using (var archive = new ZipArchive(malformed, ZipArchiveMode.Create, true))
                using (var entry = archive.CreateEntry("CADscout/../escape.dll").Open()) entry.WriteByte(1);
            MustFail(delegate { Update.Replace(root, malformed, Asset(malformed)); });
        }
        using (var zip = File.OpenRead(args[0])) {
            var a = Asset(zip);
            Check(a.Version.ToString() == "0.15.0");
            a.digest = "sha256:invalid";
            MustFail(delegate { Update.Replace(root, zip, a); });
            // Simulate an interrupted installation with a directory blocking a package file.
            string conflict = Path.Combine(root, "LICENSE");
            Directory.CreateDirectory(conflict);
            MustFail(delegate { Update.Replace(root, zip, Asset(zip)); });
            Check(File.ReadAllText(exe) == "previous");
            Check(File.ReadAllText(Path.Combine(root, "Qt6Core.dll")) == "old library");
            Directory.Delete(conflict);
            Update.Replace(root, zip, Asset(zip));
        }
        Check(new FileInfo(exe).Length > 1024);
        Check(File.Exists(Path.Combine(root, "platforms/qwindows.dll")));
        Check(File.ReadAllText(Path.Combine(root, "personal.stp")) == "untouched");
        Console.WriteLine("Passed update, checksum, unsafe path, rollback and user file checks.");
    }
}
