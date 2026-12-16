using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using Microsoft.Win32;

namespace CoffeePortSetup
{
    internal static class Shell
    {
        private const string KeyName = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\CoffeePort-" + Engine.Version;
        private static string DesktopShortcut
        {
            get
            {
                string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                if (string.IsNullOrEmpty(desktop)) throw new SetupError(Issue.Shortcut);
                return Path.Combine(desktop, Engine.Product + ".lnk");
            }
        }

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
            string exe = Path.Combine(root, Engine.Executable);
            string remove = "\"" + Path.Combine(root, "Uninstall.exe") + "\"";
            string link = shortcut ? DesktopShortcut : null;
            bool newLink = false;
            bool alreadyRegistered;
            using (var old = Registry.CurrentUser.OpenSubKey(KeyName))
            {
                alreadyRegistered = old != null;
                if (alreadyRegistered && !IsOurs(old, root)) throw new SetupError(Issue.Changed);
            }
            try
            {
                if (shortcut)
                {
                    if (!File.Exists(link)) { CreateLink(link, exe); newLink = true; }
                    if (!Matches(link, exe)) throw new SetupError(Issue.Shortcut);
                }
                using (var key = Registry.CurrentUser.CreateSubKey(KeyName))
                {
                    if (key == null) throw new SetupError(Issue.Access);
                    key.SetValue("DisplayName", Engine.Product);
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
                if (!alreadyRegistered) Registry.CurrentUser.DeleteSubKey(KeyName, false);
                throw;
            }
        }
#else
        internal static void Remove(string root)
        {
            using (var key = Registry.CurrentUser.OpenSubKey(KeyName))
            {
                if (key == null || !IsOurs(key, root)) return;
                string owned = key.GetValue("CoffeePortShortcut") as string;
                if (!string.IsNullOrWhiteSpace(owned))
                {
                    try
                    {
                        if (string.Equals(owned, DesktopShortcut, StringComparison.OrdinalIgnoreCase) &&
                            Matches(owned, Path.Combine(root, Engine.Executable))) File.Delete(owned);
                    }
                    catch (COMException) { }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                    catch (SetupError) { }
                }
            }
            Registry.CurrentUser.DeleteSubKey(KeyName, false);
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
