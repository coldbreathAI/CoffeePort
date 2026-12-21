using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using Microsoft.Win32;

namespace CoffeePortSetup
{
    internal static class Shell
    {
        private const string UninstallKeys = @"Software\Microsoft\Windows\CurrentVersion\Uninstall";
        private const string ProductKey = "CoffeePort-" + Engine.Version;

        // Keep the original identity for the per-user default. Custom locations
        // use stable keys so a repair does not depend on installation order.
        private static string KeyName(string root)
        {
            string key = UninstallKeys + "\\" + ProductKey;
            string path = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar);
            if (string.Equals(path, Engine.DefaultRoot, StringComparison.OrdinalIgnoreCase)) return key;
            using (var bytes = new MemoryStream(Encoding.UTF8.GetBytes(path.ToUpperInvariant())))
                return key + "-" + Engine.Hash(bytes).Substring(0, 16);
        }

        private static string DisplayName(string root, int slot)
        {
            if (slot == 0) return Engine.Product;
            return Engine.Product + " (" + char.ToUpperInvariant(root[0]) + ")" +
                (slot == 1 ? "" : " (" + slot.ToString(CultureInfo.InvariantCulture) + ")");
        }

        private static string DesktopShortcut(string name)
        {
            string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
            if (string.IsNullOrEmpty(desktop)) throw new SetupError(Issue.Shortcut);
            return Path.Combine(desktop, name + ".lnk");
        }

        private static int RegisteredSlot(RegistryKey key, string root)
        {
            if (string.Equals(root, Engine.DefaultRoot, StringComparison.OrdinalIgnoreCase)) return 0;
            object slot = key.GetValue("CoffeePortSlot");
            if (!(slot is int) || (int)slot < 1) throw new SetupError(Issue.Changed);
            return (int)slot;
        }

        internal static bool IsRegistered(string root)
        {
            using (var key = Registry.CurrentUser.OpenSubKey(KeyName(root)))
                return key != null && IsOurs(key, root);
        }

#if !REMOVE
        private static int FirstAvailable(string root, Func<string, bool> taken)
        {
            if (string.Equals(root, Engine.DefaultRoot, StringComparison.OrdinalIgnoreCase)) return 0;
            int slot = 1;
            while (taken(DisplayName(root, slot))) ++slot;
            return slot;
        }

        private static int NewSlot(string root, bool shortcut)
        {
            if (string.Equals(root, Engine.DefaultRoot, StringComparison.OrdinalIgnoreCase)) return 0;
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            using (var keys = Registry.CurrentUser.OpenSubKey(UninstallKeys))
            {
                if (keys != null)
                    foreach (string key in keys.GetSubKeyNames())
                    {
                        if (!key.StartsWith(ProductKey + "-", StringComparison.OrdinalIgnoreCase)) continue;
                        using (var copy = keys.OpenSubKey(key))
                            if (copy != null) names.Add(copy.GetValue("DisplayName") as string);
                    }
            }
            return FirstAvailable(root, delegate(string name)
            {
                if (names.Contains(name)) return true;
                if (!shortcut) return false;
                string path = DesktopShortcut(name);
                return File.Exists(path) || Directory.Exists(path);
            });
        }
#endif

#if SMOKE
        internal static void TestLocations(string root)
        {
            string other = Path.Combine(root, "Second copy");
            if (KeyName(Engine.DefaultRoot) != UninstallKeys + "\\" + ProductKey ||
                KeyName(root) == KeyName(Engine.DefaultRoot) || KeyName(root) == KeyName(other) ||
                KeyName(root) != KeyName(root.ToUpperInvariant() + "\\"))
                throw new InvalidDataException("Installation keys must identify one folder.");
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            int first = FirstAvailable(root, names.Contains);
            names.Add(DisplayName(root, first));
            int second = FirstAvailable(other, names.Contains);
            if (first != 1 || second != 2 || !names.Add(DisplayName(other, second)) ||
                !names.Add(DisplayName(Engine.DefaultRoot, 0)) ||
                DisplayName(Engine.DefaultRoot, 0) != Engine.Product)
                throw new InvalidDataException("Shortcut names must be distinct.");
        }
#endif

        [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
        private class ShellLink { }

        [ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellLink
        {
            void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int max, IntPtr find, int flags);
            void GetIDList(out IntPtr list);
            void SetIDList(IntPtr list);
            void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int max);
            void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string value);
            void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int max);
            void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string path);
            void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int max);
            void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string value);
            void GetHotkey(out short key);
            void SetHotkey(short key);
            void GetShowCmd(out int value);
            void SetShowCmd(int value);
            void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int max, out int index);
            void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string path, int index);
            void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string path, int flags);
            void Resolve(IntPtr window, int flags);
            void SetPath([MarshalAs(UnmanagedType.LPWStr)] string path);
        }

        internal static bool Matches(string link, string exe)
        {
            if (!File.Exists(link) || (File.GetAttributes(link) & FileAttributes.ReparsePoint) != 0) return false;
            var shell = (IShellLink)new ShellLink();
            try
            {
                ((IPersistFile)shell).Load(link, 0);
                var value = new StringBuilder(1024);
                shell.GetPath(value, value.Capacity, IntPtr.Zero, 4); // SLGP_RAWPATH
                if (!string.Equals(value.ToString(), exe, StringComparison.OrdinalIgnoreCase)) return false;
                var args = new StringBuilder(1024);
                shell.GetArguments(args, args.Capacity);
                return args.Length == 0;
            }
            finally { Marshal.FinalReleaseComObject(shell); }
        }

#if !REMOVE
        internal static void CreateLink(string link, string exe)
        {
            string temp = Path.Combine(Path.GetDirectoryName(link), "CoffeePort-" + Guid.NewGuid().ToString("N") + ".lnk");
            var shell = (IShellLink)new ShellLink();
            try
            {
                shell.SetPath(exe);
                shell.SetWorkingDirectory(Path.GetDirectoryName(exe));
                shell.SetIconLocation(exe, 0);
                shell.SetDescription(Engine.Product);
                ((IPersistFile)shell).Save(temp, true);
                if (!Matches(temp, exe)) throw new SetupError(Issue.Shortcut);
                File.Move(temp, link);
            }
            finally
            {
                Marshal.FinalReleaseComObject(shell);
                if (File.Exists(temp)) File.Delete(temp);
            }
        }

        internal static void Add(string root, bool shortcut, long size)
        {
            string keyName = KeyName(root);
            string exe = Path.Combine(root, Engine.Executable);
            string remove = "\"" + Path.Combine(root, "Uninstall.exe") + "\"";
            bool newLink = false;
            bool alreadyRegistered;
            int slot;
            using (var old = Registry.CurrentUser.OpenSubKey(keyName))
            {
                alreadyRegistered = old != null;
                if (alreadyRegistered && !IsOurs(old, root)) throw new SetupError(Issue.Changed);
                slot = alreadyRegistered ? RegisteredSlot(old, root) : NewSlot(root, shortcut);
            }
            string name = DisplayName(root, slot);
            string link = shortcut ? DesktopShortcut(name) : null;
            bool createdKey = false;
            try
            {
                if (shortcut)
                {
                    if (!File.Exists(link)) { CreateLink(link, exe); newLink = true; }
                    if (!Matches(link, exe)) throw new SetupError(Issue.Shortcut);
                }
                using (var key = Registry.CurrentUser.CreateSubKey(keyName))
                {
                    if (key == null) throw new SetupError(Issue.Access);
                    createdKey = !alreadyRegistered && key.ValueCount == 0;
                    if (!createdKey && !IsOurs(key, root)) throw new SetupError(Issue.Changed);
                    if (slot > 0) key.SetValue("CoffeePortSlot", slot, RegistryValueKind.DWord);
                    key.SetValue("DisplayName", name);
                    key.SetValue("DisplayVersion", Engine.Version);
                    key.SetValue("InstallLocation", root);
                    key.SetValue("DisplayIcon", exe);
                    key.SetValue("UninstallString", remove);
                    key.SetValue("EstimatedSize", (int)((size + 1023) / 1024), RegistryValueKind.DWord);
                    key.SetValue("NoModify", 1, RegistryValueKind.DWord);
                    key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
                    if (newLink) key.SetValue("CoffeePortShortcut", link);
                    if (!IsOurs(key, root)) throw new SetupError(Issue.Access);
                }
            }
            catch
            {
                if (newLink && Matches(link, exe)) File.Delete(link);
                if (createdKey) Registry.CurrentUser.DeleteSubKey(keyName, false);
                throw;
            }
        }
#else
        internal static void Remove(string root)
        {
            string keyName = KeyName(root);
            using (var key = Registry.CurrentUser.OpenSubKey(keyName))
            {
                if (key == null || !IsOurs(key, root)) return;
                string owned = key.GetValue("CoffeePortShortcut") as string;
                if (!string.IsNullOrWhiteSpace(owned))
                {
                    try
                    {
                        string name = DisplayName(root, RegisteredSlot(key, root));
                        if (string.Equals(owned, DesktopShortcut(name), StringComparison.OrdinalIgnoreCase) &&
                            Matches(owned, Path.Combine(root, Engine.Executable))) File.Delete(owned);
                    }
                    catch (COMException) { }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                    catch (SetupError) { }
                }
            }
            Registry.CurrentUser.DeleteSubKey(keyName, false);
        }
#endif

        private static bool IsOurs(RegistryKey key, string root)
        {
            return string.Equals(root, key.GetValue("InstallLocation") as string, StringComparison.OrdinalIgnoreCase) &&
                string.Equals("\"" + Path.Combine(root, "Uninstall.exe") + "\"",
                              key.GetValue("UninstallString") as string, StringComparison.OrdinalIgnoreCase);
        }
    }
}
