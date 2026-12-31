// Hosts the HTML Help viewer in the calling process, where its controls can be read directly.
// Used by viewer-tests.ps1 and preview.ps1. The process must not have been started hidden:
// Windows passes that on to the viewer's window.
using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;

public static class HelpViewer
{
    [DllImport("hhctrl.ocx", CharSet = CharSet.Unicode)] public static extern IntPtr HtmlHelpW(IntPtr h, string file, uint command, IntPtr data);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out Bounds r);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);

    struct Bounds { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    struct LvItem
    {
        public uint mask; public int item, sub; public uint state, stateMask; public IntPtr text; public int max, image;
        public IntPtr param; public int indent, group; public uint columns; public IntPtr columnList, formats; public int groupIndex;
    }

    // Opens a file and returns the viewer's window.
    public static IntPtr Open(string chm) { return HtmlHelpW(IntPtr.Zero, chm, 0, IntPtr.Zero); }

    static bool Is(IntPtr h, string cls, string text)
    {
        var s = new StringBuilder(400);
        GetClassNameW(h, s, 400);
        if (s.ToString() != cls) return false;
        GetWindowTextW(h, s, 400);
        return s.ToString().Replace("&", "").StartsWith(text);
    }

    // The first visible control of a class whose caption starts with the text.
    public static IntPtr Child(IntPtr root, string cls, string text)
    {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(root, (h, l) => { if (!IsWindowVisible(h) || !Is(h, cls, text)) return true; found = h; return false; }, IntPtr.Zero);
        return found;
    }

    public static IntPtr MessageBox()
    {
        IntPtr found = IntPtr.Zero;
        uint me = (uint)System.Diagnostics.Process.GetCurrentProcess().Id;
        EnumWindows((h, l) =>
        {
            uint pid;
            GetWindowThreadProcessId(h, out pid);
            if (pid != me || !IsWindowVisible(h) || !Is(h, "#32770", "")) return true;
            found = h;
            return false;
        }, IntPtr.Zero);
        return found;
    }

    public static int Count(IntPtr list) { return (int)SendMessageW(list, 0x1004, IntPtr.Zero, IntPtr.Zero); }

    public static string Item(IntPtr list, int i)
    {
        IntPtr text = Marshal.AllocHGlobal(1024), p = Marshal.AllocHGlobal(200);
        Marshal.StructureToPtr(new LvItem { mask = 1, item = i, text = text, max = 500 }, p, false);
        SendMessageW(list, 0x1073, (IntPtr)i, p);
        var s = Marshal.PtrToStringUni(((LvItem)Marshal.PtrToStructure(p, typeof(LvItem))).text);
        Marshal.FreeHGlobal(text);
        Marshal.FreeHGlobal(p);
        return s;
    }

    // Saves a picture of the window, also when other windows cover it.
    public static void Photograph(IntPtr window, string png)
    {
        Bounds r;
        if (!GetWindowRect(window, out r)) throw new InvalidOperationException("the viewer has no window");
        using (var picture = new Bitmap(r.Right - r.Left, r.Bottom - r.Top))
        {
            using (var g = Graphics.FromImage(picture))
            {
                IntPtr dc = g.GetHdc();
                PrintWindow(window, dc, 2);
                g.ReleaseHdc(dc);
            }
            picture.Save(png);
        }
    }
}
