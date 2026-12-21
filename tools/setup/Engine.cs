using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace CoffeePortSetup
{
    internal enum Phase { Check, Extract, Verify, Finish, Remove }
    internal enum Issue { Changed, Running, Space, Damaged, Path, Shortcut, Access }

    internal sealed class SetupError : Exception
    {
        internal readonly Issue Kind;
        internal SetupError(Issue problem) { Kind = problem; }
    }

    internal sealed class Item
    {
        internal string Digest;
        internal long Length;
        internal string Name;
    }

    internal sealed class Engine
    {
        internal const string Version = "0.4.24";
        internal const string Name = "CoffeePort";
        internal const string Executable = Name + ".exe";
        internal const string Product = Name + " " + Version;
        internal static readonly string Root = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", Name, Version);
        internal static readonly string Running = Assembly.GetExecutingAssembly().Location;
        internal readonly List<Item> Files = new List<Item>();
        internal readonly long Size;
        internal Action<Phase, int> Progress = delegate { };
        internal volatile bool Stop;
        internal bool Retained = false;
        private int last = -1;

        internal Engine()
        {
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            using (var stream = Resource("coffeeport.contents"))
            using (var reader = new StreamReader(stream, new UTF8Encoding(false, true)))
            {
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    var fields = line.Split('\t');
                    if (fields.Length != 3 || fields[0].Length != 64 || !names.Add(fields[2]))
                        throw new SetupError(Issue.Damaged);
                    var entry = new Item {
                        Digest = fields[0], Length = long.Parse(fields[1], CultureInfo.InvariantCulture), Name = fields[2]
                    };
                    if (entry.Length < 0) throw new SetupError(Issue.Damaged);
                    foreach (var part in entry.Name.Split('/'))
                        if (part.Length == 0 || part.EndsWith(".") || part.EndsWith(" ") ||
                            part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                            throw new SetupError(Issue.Damaged);
                    Size += entry.Length;
                    Files.Add(entry);
                }
            }
            if (Size <= 0 || !names.Contains(Executable)) throw new SetupError(Issue.Damaged);
        }

        private static Stream Resource(string name)
        {
            var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name);
            if (stream == null) throw new SetupError(Issue.Damaged);
            return stream;
        }

        private void Report(Phase phase, int percent)
        {
            if (last == percent) return;
            last = percent;
            Progress(phase, percent);
        }

        private void CheckStop()
        {
            if (Stop) throw new OperationCanceledException();
        }

        internal static string Hash(Stream stream)
        {
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "").ToLowerInvariant();
        }

        internal static string Hash(string file)
        {
            using (var input = File.OpenRead(file)) return Hash(input);
        }

        private static bool Same(string path, Item item)
        {
            return new FileInfo(path).Length == item.Length && Hash(path) == item.Digest;
        }

        private static void NoLink(string path)
        {
            try
            {
                if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                    throw new SetupError(Issue.Path);
            }
            catch (FileNotFoundException) { }
            catch (DirectoryNotFoundException) { }
        }

        private static void CheckRoot(string root)
        {
            for (var dir = new DirectoryInfo(root); dir != null; dir = dir.Parent) NoLink(dir.FullName);
        }

        // Every operation uses a relative path from the compiled manifest.
        // Never follow a junction, overwrite unrelated files or remove an entire tree.
        private static string Target(string folder, Item item)
        {
            string path = folder;
            foreach (string part in item.Name.Split('/'))
            {
                path = Path.Combine(path, part);
                if (path.Length >= 259) throw new SetupError(Issue.Path);
                NoLink(path);
            }
            return path;
        }

        private static void EmptyFolders(DirectoryInfo dir, string root)
        {
            while (dir != null && (dir.FullName.Equals(root, StringComparison.OrdinalIgnoreCase) ||
                dir.FullName.StartsWith(root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)))
            {
                try { dir.Delete(false); }
                catch (IOException) { break; }
                catch (UnauthorizedAccessException) { break; }
                dir = dir.Parent;
            }
        }

        private static void RemoveNew(string root, List<string> files)
        {
            foreach (var file in files)
            {
                try
                {
                    File.Delete(file);
                    EmptyFolders(new DirectoryInfo(Path.GetDirectoryName(file)), root);
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            EmptyFolders(new DirectoryInfo(root), root);
        }

        private void CheckApplication(string root)
        {
            CheckRoot(root);
            string exe = Path.Combine(root, Executable);
            foreach (var process in Process.GetProcessesByName(Name))
            {
                using (process)
                {
                    try
                    {
                        if (string.Equals(process.MainModule.FileName, exe, StringComparison.OrdinalIgnoreCase))
                            throw new SetupError(Issue.Running);
                    }
                    catch (InvalidOperationException) { }
                    catch (System.ComponentModel.Win32Exception) { }
                }
            }
        }

#if !REMOVE
        private void Extract(string stage, List<string> staged)
        {
            Report(Phase.Check, 0);
            using (var stream = Resource("coffeeport.package"))
            {
                if (Hash(stream) != BundleHash.Value) throw new SetupError(Issue.Damaged);
                stream.Position = 0;
                using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
                {
                    if (zip.Entries.Count != Files.Count) throw new SetupError(Issue.Damaged);
                    var buffer = new byte[128 * 1024];
                    long total = 0;
                    Report(Phase.Extract, 5);
                    for (int i = 0; i < Files.Count; ++i)
                    {
                        CheckStop();
                        Item item = Files[i];
                        var entry = zip.Entries[i];
                        if (entry.FullName != item.Name || entry.Length != item.Length)
                            throw new SetupError(Issue.Damaged);
                        string path = Target(stage, item);
                        Directory.CreateDirectory(Path.GetDirectoryName(path));
                        using (Stream input = entry.Open())
                        using (var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                        {
                            staged.Add(path);
                            long written = 0;
                            int n;
                            while ((n = input.Read(buffer, 0, buffer.Length)) > 0)
                            {
                                CheckStop();
                                written += n;
                                if (written > item.Length) throw new SetupError(Issue.Damaged);
                                output.Write(buffer, 0, n);
                                total += n;
                                Report(Phase.Extract, 5 + (int)(total * 46 / Size));
                            }
                            if (written != item.Length) throw new SetupError(Issue.Damaged);
                        }
                    }
                }
            }
        }

        private void Verify(string root, int start, int span, bool cancellable)
        {
            Report(Phase.Verify, start);
            long bytes = 0;
            foreach (Item item in Files)
            {
                if (cancellable) CheckStop();
                if (!Same(Target(root, item), item)) throw new SetupError(Issue.Damaged);
                bytes += item.Length;
                Report(Phase.Verify, start + (int)(bytes * span / Size));
            }
        }

        private void Deliver(string root, bool integrate, bool shortcut)
        {
            CheckRoot(root);
            string parent = Path.GetDirectoryName(root);
            var drive = new DriveInfo(Path.GetPathRoot(root));
            if (drive.AvailableFreeSpace < Size + (16L << 20)) throw new SetupError(Issue.Space);
            if (integrate) CheckApplication(root);
            var copied = new List<string>();
            var staged = new List<string>();
            string stage = Path.Combine(parent, ".cp-" + Guid.NewGuid().ToString("N").Substring(0, 12));
            if (Directory.Exists(stage)) throw new SetupError(Issue.Path);
            try
            {
                Directory.CreateDirectory(stage);
                CheckRoot(stage);
                Extract(stage, staged);
                Verify(stage, 52, 21, true);
                // Same build may be installed again to recover missing files.
                // Changed program files and user-created files are never replaced.
                foreach (Item item in Files)
                {
                    CheckStop();
                    string path = Target(root, item);
                    if (Directory.Exists(path) || (File.Exists(path) && !Same(path, item)))
                        throw new SetupError(Issue.Changed);
                }
                CheckStop();
                Report(Phase.Finish, 74);
                try
                {
                    foreach (Item item in Files)
                    {
                        string file = Target(root, item);
                        if (File.Exists(file)) continue;
                        Directory.CreateDirectory(Path.GetDirectoryName(file));
                        File.Move(Target(stage, item), file);
                        copied.Add(file);
                    }
                    Verify(root, 77, 20, false);
                    if (integrate) Shell.Add(root, shortcut, Size);
                }
                catch
                {
                    RemoveNew(root, copied);
                    throw;
                }
                Report(Phase.Finish, 100);
            }
            finally { RemoveNew(stage, staged); }
        }

        internal void Install(bool shortcut) { Deliver(Root, true, shortcut); }

        // Self-check always uses a new private scratch directory. No shortcuts,
        // registry entries, shell notifications or launches are made here.
        internal void Test()
        {
            string folder = Path.Combine(Path.GetTempPath(), "cp-" + Guid.NewGuid().ToString("N").Substring(0, 12));
            string root = Path.Combine(folder, Product);
            if (Directory.Exists(folder)) throw new SetupError(Issue.Path);
            Directory.CreateDirectory(folder);
#if SMOKE
            if (Path.GetFileName(Path.GetDirectoryName(Root)) != "CoffeePort" ||
                Path.GetFileName(Root) != Version || Executable != "CoffeePort.exe")
                throw new InvalidDataException("Unexpected install identity");
            string sibling = Path.Combine(folder, "Other version");
            string siblingApp = Path.Combine(sibling, Executable);
            string siblingLink = sibling + ".lnk";
            Directory.CreateDirectory(sibling);
            File.WriteAllText(siblingApp, "independent version");
            Shell.CreateLink(siblingLink, siblingApp);
            string linkHash = Hash(siblingLink);
#endif
            try
            {
                Deliver(root, false, false);
                Verify(root, 0, 100, false);
#if SMOKE
                TestRemoval(root);
                if (File.ReadAllText(siblingApp) != "independent version" ||
                    Hash(siblingLink) != linkHash || !Shell.Matches(siblingLink, siblingApp))
                    throw new InvalidDataException("A different installation was changed");
#endif
            }
            finally
            {
                var files = new List<string>();
                foreach (Item item in Files) files.Add(Target(root, item));
                RemoveNew(root, files);
#if SMOKE
                File.Delete(siblingLink);
                File.Delete(siblingApp);
                Directory.Delete(sibling);
#endif
                EmptyFolders(new DirectoryInfo(folder), folder);
            }
        }
#endif

#if REMOVE || SMOKE
        private void RemoveFiles(string root, bool integrate)
        {
            if (integrate) CheckApplication(root);
            CheckRoot(root);
            var managed = new List<string>();
            long bytes = 0;
            Report(Phase.Check, 0);
            foreach (var item in Files)
            {
                CheckStop();
                string path = Target(root, item);
                if (File.Exists(path))
                {
                    if (Same(path, item)) managed.Add(path);
                    else Retained = true;
                }
                bytes += item.Length;
                Report(Phase.Check, (int)(bytes * 67 / Size));
            }
            CheckStop();
            Report(Phase.Remove, 68);
            for (int i = 0; i < managed.Count; ++i)
            {
                string path = managed[i];
                File.Delete(path);
                EmptyFolders(new DirectoryInfo(Path.GetDirectoryName(path)), root);
                Report(Phase.Remove, 68 + 30 * (i + 1) / managed.Count);
            }
#if REMOVE
            if (integrate)
            {
                string original = Path.Combine(root, "Uninstall.exe");
                NoLink(original);
                if (Hash(original) != Hash(Running)) throw new SetupError(Issue.Changed);
                Shell.Remove(root);
                File.Delete(original);
            }
#endif
            EmptyFolders(new DirectoryInfo(root), root);
            Retained = Retained || Directory.Exists(root);
            Report(Phase.Remove, 100);
        }
#endif

#if REMOVE
        internal void Uninstall()
        {
            string official = Path.Combine(Root, "Uninstall.exe");
            CheckRoot(Root);
            NoLink(official);
            if (Hash(official) != Hash(Running)) throw new SetupError(Issue.Changed);
            RemoveFiles(Root, true);
        }

        internal static void ConfirmInTemporaryCopy()
        {
            // Windows locks the running image. Use a disposable copy so the
            // entire managed version, including Uninstall.exe, can be removed.
            CheckRoot(Root);
            string official = Path.Combine(Root, "Uninstall.exe");
            if (!Running.Equals(official, StringComparison.OrdinalIgnoreCase)) throw new SetupError(Issue.Path);
            string copy = Path.Combine(Path.GetTempPath(), "CoffeePort-" + Guid.NewGuid().ToString("N") + ".exe");
            File.Copy(Running, copy, false);
            if (Hash(copy) != Hash(Running)) throw new SetupError(Issue.Damaged);
            Process.Start(new ProcessStartInfo(copy, "--confirm") {
                WorkingDirectory = Path.GetTempPath(), UseShellExecute = false
            });
        }
#endif

#if SMOKE
        private void TestRemoval(string root)
        {
            string link = Path.Combine(root, "QA.lnk");
            string app = Path.Combine(root, Executable);
            Shell.CreateLink(link, app);
            if (!Shell.Matches(link, app)) throw new InvalidDataException("Invalid test shortcut");
            File.Delete(app);
            if (!Shell.Matches(link, app)) throw new InvalidDataException("The uninstall shortcut target is missing");
            File.Delete(link);
            Deliver(root, false, false);
            Verify(root, 0, 100, false);
            string keep = Path.Combine(root, "Projects", "data.dat");
            Directory.CreateDirectory(Path.GetDirectoryName(keep));
            File.WriteAllText(keep, "private save");
            string extra = Path.Combine(root, Executable);
            File.AppendAllText(extra, "changed");
            bool rejected = false;
            try { Deliver(root, false, false); }
            catch (SetupError ex) { rejected = ex.Kind == Issue.Changed; }
            if (!rejected) throw new InvalidDataException("A modified installation was overwritten");
            RemoveFiles(root, false);
            if (File.ReadAllText(keep) != "private save" || !File.Exists(extra) ||
                File.Exists(Path.Combine(root, "Uninstall.exe")) || !Retained)
                throw new InvalidDataException("A non-package file was affected");
            File.Delete(keep);
            Directory.Delete(Path.GetDirectoryName(keep));
        }
#endif
    }
}
