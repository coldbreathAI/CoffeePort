#if !REMOVE
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace CoffeePortSetup
{
    // Use the Windows file dialog in folder mode for its address bar, drive
    // navigation and New Folder command. The framework tree is a fallback.
    internal static class FolderPicker
    {
        [ComImport, Guid("DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7")]
        private class FileOpenDialog { }

        // IFileDialog methods in COM vtable order, through GetResult.
        [ComImport, Guid("42F85136-DB7E-439C-85F1-E4075D135FC8"),
         InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IFileDialog
        {
            [PreserveSig] int Show(IntPtr owner);
            void SetFileTypes(uint count, IntPtr filters);
            void SetFileTypeIndex(uint index);
            void GetFileTypeIndex(out uint index);
            void Advise(IntPtr events, out uint cookie);
            void Unadvise(uint cookie);
            void SetOptions(uint options);
            void GetOptions(out uint options);
            void SetDefaultFolder(IShellItem item);
            void SetFolder(IShellItem item);
            void GetFolder(out IShellItem item);
            void GetCurrentSelection(out IShellItem item);
            void SetFileName([MarshalAs(UnmanagedType.LPWStr)] string name);
            void GetFileName(out IntPtr name);
            void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title);
            void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string label);
            void SetFileNameLabel([MarshalAs(UnmanagedType.LPWStr)] string label);
            void GetResult(out IShellItem item);
        }

        [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"),
         InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellItem
        {
            void BindToHandler(IntPtr context, ref Guid handler, ref Guid id, out IntPtr result);
            void GetParent(out IShellItem item);
            void GetDisplayName(uint kind, [MarshalAs(UnmanagedType.LPWStr)] out string name);
        }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
        private static extern int SHCreateItemFromParsingName(string path, IntPtr context,
            ref Guid id, out IShellItem item);

        internal static string Pick(IWin32Window owner, string value, string title, string accept)
        {
            string start = null;
            try { start = Engine.ResolveFolder(value); }
            catch (SetupError) { }
            catch (ArgumentException) { }
            catch (IOException) { }
            while (!string.IsNullOrEmpty(start) && !Directory.Exists(start))
                start = Path.GetDirectoryName(start);
            try
            {
                return Native(owner.Handle, start, title, accept);
            }
            catch (COMException)
            {
                using (var dialog = new FolderBrowserDialog())
                {
                    dialog.Description = title;
                    dialog.SelectedPath = start ?? "";
                    dialog.ShowNewFolderButton = true;
                    return dialog.ShowDialog(owner) == DialogResult.OK ? dialog.SelectedPath : null;
                }
            }
        }

        private static string Native(IntPtr owner, string start, string title, string accept)
        {
            const uint PickFolders = 0x20, FileSystem = 0x40, NoChangeDir = 0x8,
                       PathMustExist = 0x800, NoRecent = 0x02000000;
            var dialog = (IFileDialog)new FileOpenDialog();
            IShellItem initial = null, result = null;
            try
            {
                uint options;
                dialog.GetOptions(out options);
                dialog.SetOptions(options | PickFolders | FileSystem | NoChangeDir | PathMustExist | NoRecent);
                dialog.SetTitle(title);
                dialog.SetOkButtonLabel(accept);
                Guid id = typeof(IShellItem).GUID;
                if (!string.IsNullOrEmpty(start) &&
                    SHCreateItemFromParsingName(start, IntPtr.Zero, ref id, out initial) == 0)
                    dialog.SetFolder(initial);
                int hr = dialog.Show(owner);
                if (hr == unchecked((int)0x800704C7)) return null; // Cancel
                Marshal.ThrowExceptionForHR(hr);
                dialog.GetResult(out result);
                string path;
                result.GetDisplayName(0x80058000, out path); // SIGDN_FILESYSPATH
                return path;
            }
            finally
            {
                if (result != null) Marshal.ReleaseComObject(result);
                if (initial != null) Marshal.ReleaseComObject(initial);
                Marshal.ReleaseComObject(dialog);
            }
        }
    }
}
#endif
