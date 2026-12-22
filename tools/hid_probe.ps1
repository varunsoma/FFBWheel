<#
.SYNOPSIS
  Checks how Windows sees the wheel's force-feedback (PID) interface and exercises the effect handshake.
  Creates a constant-force effect, sets it, and frees it again. Nothing moves unless you pass -Move.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\hid_probe.ps1          # no motor movement
  powershell -ExecutionPolicy Bypass -File tools\hid_probe.ps1 -Move    # also plays ~10% torque for 1 s (hold the wheel)

  Close EmuWheel / games first so nothing else is using the device.
#>
param([switch]$Move)

$code = @'
using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class HidProbe
{
    [StructLayout(LayoutKind.Sequential)] struct HIDD_ATTRIBUTES { public uint Size; public ushort VendorID; public ushort ProductID; public ushort VersionNumber; }
    [StructLayout(LayoutKind.Sequential)] struct HIDP_CAPS
    {
        public ushort Usage, UsagePage, InputReportByteLength, OutputReportByteLength, FeatureReportByteLength;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 17)] public ushort[] Reserved;
        public ushort NumberLinkCollectionNodes, NumberInputButtonCaps, NumberInputValueCaps, NumberInputDataIndices,
                      NumberOutputButtonCaps, NumberOutputValueCaps, NumberOutputDataIndices,
                      NumberFeatureButtonCaps, NumberFeatureValueCaps, NumberFeatureDataIndices;
    }
    [StructLayout(LayoutKind.Sequential)] struct SP_DEVICE_INTERFACE_DATA { public uint cbSize; public Guid InterfaceClassGuid; public uint Flags; public IntPtr Reserved; }

    [DllImport("hid.dll")] static extern void HidD_GetHidGuid(out Guid g);
    [DllImport("hid.dll", SetLastError = true)] static extern bool HidD_GetAttributes(IntPtr h, ref HIDD_ATTRIBUTES a);
    [DllImport("hid.dll", SetLastError = true)] static extern bool HidD_GetPreparsedData(IntPtr h, out IntPtr pp);
    [DllImport("hid.dll")] static extern bool HidD_FreePreparsedData(IntPtr pp);
    [DllImport("hid.dll")] static extern int HidP_GetCaps(IntPtr pp, out HIDP_CAPS caps);
    [DllImport("hid.dll", SetLastError = true)] static extern bool HidD_GetFeature(IntPtr h, byte[] buf, int len);
    [DllImport("hid.dll", SetLastError = true)] static extern bool HidD_SetFeature(IntPtr h, byte[] buf, int len);
    [DllImport("hid.dll", SetLastError = true)] static extern bool HidD_SetOutputReport(IntPtr h, byte[] buf, int len);
    [DllImport("hid.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool HidD_GetProductString(IntPtr h, StringBuilder s, int len);
    [DllImport("setupapi.dll", SetLastError = true)] static extern IntPtr SetupDiGetClassDevs(ref Guid g, IntPtr enumerator, IntPtr hwnd, uint flags);
    [DllImport("setupapi.dll", SetLastError = true)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr devInfo, ref Guid g, uint index, ref SP_DEVICE_INTERFACE_DATA data);
    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr set, ref SP_DEVICE_INTERFACE_DATA data, IntPtr detail, uint size, out uint required, IntPtr devInfo);
    [DllImport("setupapi.dll")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFile(string name, uint access, uint share, IntPtr sec, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte[] buf, uint n, out uint written, IntPtr ov);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);

    const uint GENERIC_READ = 0x80000000, GENERIC_WRITE = 0x40000000, FILE_SHARE_RW = 3, OPEN_EXISTING = 3;
    static readonly IntPtr INVALID = new IntPtr(-1);

    static string Hex(byte[] b, int n) { var s = new StringBuilder(); for (int i = 0; i < n && i < b.Length; i++) s.Append(b[i].ToString("X2")).Append(' '); return s.ToString().Trim(); }
    static void Result(string name, bool ok, string extra) { Console.WriteLine("  [{0}] {1} {2}", ok ? " OK " : "FAIL", name, extra); }

    static string FindDevice(ushort vid, ushort pid)
    {
        Guid g; HidD_GetHidGuid(out g);
        IntPtr set = SetupDiGetClassDevs(ref g, IntPtr.Zero, IntPtr.Zero, 0x12); // PRESENT | DEVICEINTERFACE
        string found = null;
        for (uint i = 0; found == null; i++)
        {
            var d = new SP_DEVICE_INTERFACE_DATA(); d.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVICE_INTERFACE_DATA));
            if (!SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref g, i, ref d)) break;
            uint req; SetupDiGetDeviceInterfaceDetail(set, ref d, IntPtr.Zero, 0, out req, IntPtr.Zero);
            IntPtr buf = Marshal.AllocHGlobal((int)req);
            Marshal.WriteInt32(buf, IntPtr.Size == 8 ? 8 : 6);
            if (SetupDiGetDeviceInterfaceDetail(set, ref d, buf, req, out req, IntPtr.Zero))
            {
                string path = Marshal.PtrToStringUni(new IntPtr(buf.ToInt64() + 4));
                IntPtr h = CreateFile(path, 0, FILE_SHARE_RW, IntPtr.Zero, OPEN_EXISTING, 0, IntPtr.Zero);
                if (h != INVALID)
                {
                    var a = new HIDD_ATTRIBUTES(); a.Size = (uint)Marshal.SizeOf(typeof(HIDD_ATTRIBUTES));
                    if (HidD_GetAttributes(h, ref a) && a.VendorID == vid && a.ProductID == pid) found = path;
                    CloseHandle(h);
                }
            }
            Marshal.FreeHGlobal(buf);
        }
        SetupDiDestroyDeviceInfoList(set);
        return found;
    }

    public static int Run(bool moveMotor)
    {
        Console.WriteLine("HID / PID probe for the FFB wheel (VID 0483, PID 5750)");
        string path = FindDevice(0x0483, 0x5750);
        if (path == null) { Console.WriteLine("Device not found. Is the wheel plugged in?"); return 1; }
        IntPtr h = CreateFile(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_RW, IntPtr.Zero, OPEN_EXISTING, 0, IntPtr.Zero);
        if (h == INVALID) { Console.WriteLine("Cannot open the device (error {0}). Close games / EmuWheel and retry.", Marshal.GetLastWin32Error()); return 1; }
        var name = new StringBuilder(128); HidD_GetProductString(h, name, 256);
        Console.WriteLine("Found: {0}", name);
        IntPtr pp; HidD_GetPreparsedData(h, out pp);
        HIDP_CAPS caps; HidP_GetCaps(pp, out caps);
        Console.WriteLine("Windows' parse of the report descriptor:");
        Console.WriteLine("  top-level usage page 0x{0:X2} usage 0x{1:X2}; report bytes IN={2} OUT={3} FEATURE={4}", caps.UsagePage, caps.Usage, caps.InputReportByteLength, caps.OutputReportByteLength, caps.FeatureReportByteLength);
        Console.WriteLine("  value caps: in={0} out={1} feature={2}   (expected bytes IN=11 OUT=18 FEATURE=5)", caps.NumberInputValueCaps, caps.NumberOutputValueCaps, caps.NumberFeatureValueCaps);
        int outLen = caps.OutputReportByteLength, featLen = caps.FeatureReportByteLength;
        bool sizesOk = caps.InputReportByteLength == 11 && outLen == 18 && featLen == 5;
        Result("descriptor sizes as designed", sizesOk, "");
        int fails = sizesOk ? 0 : 1;

        // 1) PID Pool (feature 0x0D)
        var b = new byte[featLen]; b[0] = 0x0D;
        bool ok = HidD_GetFeature(h, b, featLen);
        Result("GET_FEATURE Pool (0x0D)", ok, ok ? Hex(b, featLen) + "  -> pool size " + (b[1] | b[2] << 8) + ", max simultaneous " + b[3] : "error " + Marshal.GetLastWin32Error());
        if (!ok) fails++;

        // 2) Create New Effect (constant force) then read Block Load
        b = new byte[featLen]; b[0] = 0x0A; b[1] = 1; b[2] = 0x08; // constant force, byte count 8
        ok = HidD_SetFeature(h, b, featLen);
        Result("SET_FEATURE Create New Effect (constant)", ok, ok ? "" : "error " + Marshal.GetLastWin32Error());
        if (!ok) fails++;
        b = new byte[featLen]; b[0] = 0x0B;
        ok = HidD_GetFeature(h, b, featLen);
        int ebi = ok ? b[1] : 0;
        bool loaded = ok && b[2] == 1 && ebi >= 1;
        Result("GET_FEATURE Block Load (0x0B)", loaded, ok ? Hex(b, featLen) + "  -> effect block " + b[1] + ", status " + b[2] + " (1=success)" : "error " + Marshal.GetLastWin32Error());
        if (!loaded) { fails++; CloseHandle(h); Console.WriteLine("Cannot continue without an effect block."); return 2; }

        // 3) Set Effect + Set Constant Force via the control pipe
        var se = new byte[outLen]; se[0] = 0x02; se[1] = (byte)ebi; se[2] = 1; se[3] = 0xFF; se[4] = 0x7F; se[9] = 255; se[11] = 0x01;
        ok = HidD_SetOutputReport(h, se, outLen); Result("SET_REPORT(output) Set Effect (control pipe)", ok, ok ? "" : "error " + Marshal.GetLastWin32Error()); if (!ok) fails++;
        var sc = new byte[outLen]; sc[0] = 0x06; sc[1] = (byte)ebi; short mag = 1200; sc[2] = (byte)(mag & 0xFF); sc[3] = (byte)(mag >> 8);
        ok = HidD_SetOutputReport(h, sc, outLen); Result("SET_REPORT(output) Set Constant Force", ok, ok ? "" : "error " + Marshal.GetLastWin32Error()); if (!ok) fails++;

        // 4) Interrupt OUT endpoint (what DirectInput normally uses): Device Gain = 255
        var dg = new byte[outLen]; dg[0] = 0x09; dg[1] = 255;
        uint written; ok = WriteFile(h, dg, (uint)outLen, out written, IntPtr.Zero);
        Result("WriteFile (interrupt OUT) Device Gain", ok, ok ? "" : "error " + Marshal.GetLastWin32Error()); if (!ok) fails++;

        // 5) Optional: actually play the effect for one second
        if (moveMotor)
        {
            Console.WriteLine("  Playing constant force 1 s - keep a hand on the wheel...");
            var st = new byte[outLen]; st[0] = 0x07; st[1] = (byte)ebi; st[2] = 1;
            HidD_SetOutputReport(h, st, outLen);
            Thread.Sleep(1000);
            st[2] = 3; HidD_SetOutputReport(h, st, outLen);
        }

        // 6) Block Free
        var bf = new byte[outLen]; bf[0] = 0x0E; bf[1] = (byte)ebi;
        ok = HidD_SetOutputReport(h, bf, outLen); Result("SET_REPORT(output) Block Free", ok, ok ? "" : "error " + Marshal.GetLastWin32Error()); if (!ok) fails++;

        HidD_FreePreparsedData(pp); CloseHandle(h);
        Console.WriteLine(fails == 0 ? "ALL PROBE STEPS PASSED: Windows parses the PID descriptor and the device answers the effect handshake." : fails + " step(s) failed - send me this output.");
        return fails;
    }
}
'@
Add-Type -TypeDefinition $code -Language CSharp
exit ([HidProbe]::Run([bool]$Move))
