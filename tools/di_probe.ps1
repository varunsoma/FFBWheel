<#
.SYNOPSIS
  Asks DirectInput (what EmuWheel and games use) whether it treats the wheel as force-feedback capable,
  and which effect types it exposes.  Nothing is sent to the wheel.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File di_probe.ps1
#>
$code = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class DiProbe
{
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int EnumDevCb(IntPtr inst, IntPtr pv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int EnumEffCb(IntPtr info, IntPtr pv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DiEnumDevices(IntPtr self, uint devType, EnumDevCb cb, IntPtr pv, uint flags);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DiCreateDevice(IntPtr self, ref Guid g, out IntPtr dev, IntPtr outer);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DevGetCaps(IntPtr self, ref DIDEVCAPS caps);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DevEnumEffects(IntPtr self, EnumEffCb cb, IntPtr pv, uint effType);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint ComRelease(IntPtr self);

    [StructLayout(LayoutKind.Sequential)] struct DIDEVCAPS
    {
        public uint dwSize, dwFlags, dwDevType, dwAxes, dwButtons, dwPOVs, dwFFSamplePeriod, dwFFMinTimeResolution,
                    dwFirmwareRevision, dwHardwareRevision, dwFFDriverVersion;
    }

    [DllImport("dinput8.dll")] static extern int DirectInput8Create(IntPtr hinst, uint version, ref Guid riid, out IntPtr ppv, IntPtr outer);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandle(string name);

    static T Method<T>(IntPtr obj, int index) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, index * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    class Dev { public Guid Instance; public Guid Product; public string Name; public bool Ff; }
    static string EffType(uint t)
    {
        switch (t & 0xFF) { case 1: return "ConstantForce"; case 2: return "Ramp"; case 3: return "Periodic"; case 4: return "Condition"; case 5: return "Custom"; default: return "type " + (t & 0xFF); }
    }

    public static int Run()
    {
        Guid iid = new Guid("BF798031-483A-4DA2-AA99-5D64ED369700"); // IID_IDirectInput8W
        IntPtr di;
        int hr = DirectInput8Create(GetModuleHandle(null), 0x0800, ref iid, out di, IntPtr.Zero);
        if (hr != 0) { Console.WriteLine("DirectInput8Create failed: 0x{0:X8}", hr); return 1; }

        var enumDev = Method<DiEnumDevices>(di, 4);
        // all attached game controllers, then only the force-feedback ones
        var all = new List<Dev>();
        EnumDevCb cb1 = delegate(IntPtr inst, IntPtr pv)
        {
            var d = new Dev();
            d.Instance = (Guid)Marshal.PtrToStructure(new IntPtr(inst.ToInt64() + 4), typeof(Guid));
            d.Product = (Guid)Marshal.PtrToStructure(new IntPtr(inst.ToInt64() + 20), typeof(Guid));
            d.Name = Marshal.PtrToStringUni(new IntPtr(inst.ToInt64() + 560));
            all.Add(d); return 1;
        };
        enumDev(di, 4, cb1, IntPtr.Zero, 1);
        var ffGuids = new List<Guid>();
        EnumDevCb cb2 = delegate(IntPtr inst, IntPtr pv)
        {
            ffGuids.Add((Guid)Marshal.PtrToStructure(new IntPtr(inst.ToInt64() + 4), typeof(Guid))); return 1;
        };
        enumDev(di, 4, cb2, IntPtr.Zero, 0x101);

        Console.WriteLine("Game controllers seen by DirectInput:");
        foreach (var d in all)
        {
            d.Ff = ffGuids.Contains(d.Instance);
            byte[] pb = d.Product.ToByteArray();
            Console.WriteLine("  {0,-28} VID/PID {1:X4}/{2:X4}   force feedback: {3}", d.Name, pb[0] | pb[1] << 8, pb[2] | pb[3] << 8, d.Ff ? "YES" : "no");
        }

        int rc = 0;
        foreach (var d in all)
        {
            if (!(d.Name ?? "").Contains("FFB Steering Wheel")) continue;
            Console.WriteLine();
            Console.WriteLine("Details for '{0}':", d.Name);
            IntPtr dev; Guid g = d.Instance;
            hr = Method<DiCreateDevice>(di, 3)(di, ref g, out dev, IntPtr.Zero);
            if (hr != 0) { Console.WriteLine("  CreateDevice failed: 0x{0:X8}", hr); rc = 1; continue; }
            var caps = new DIDEVCAPS(); caps.dwSize = (uint)Marshal.SizeOf(typeof(DIDEVCAPS));
            hr = Method<DevGetCaps>(dev, 3)(dev, ref caps);
            if (hr == 0)
                Console.WriteLine("  caps: axes={0} buttons={1} POVs={2} flags=0x{3:X}  (0x100 = force feedback)  FFSamplePeriod={4}us FFMinTimeRes={5}us",
                                  caps.dwAxes, caps.dwButtons, caps.dwPOVs, caps.dwFlags, caps.dwFFSamplePeriod, caps.dwFFMinTimeResolution);
            else Console.WriteLine("  GetCapabilities failed: 0x{0:X8}", hr);

            int n = 0;
            EnumEffCb cb3 = delegate(IntPtr info, IntPtr pv)
            {
                Guid eg = (Guid)Marshal.PtrToStructure(new IntPtr(info.ToInt64() + 4), typeof(Guid));
                uint et = (uint)Marshal.ReadInt32(info, 20);
                string en = Marshal.PtrToStringUni(new IntPtr(info.ToInt64() + 32));
                Console.WriteLine("    effect: {0,-22} {1,-14} {2}", en, EffType(et), eg);
                n++; return 1;
            };
            hr = Method<DevEnumEffects>(dev, 19)(dev, cb3, IntPtr.Zero, 0);
            Console.WriteLine("  EnumEffects returned 0x{0:X8}, {1} effect type(s) exposed", hr, n);
            if (n == 0) rc = 2;
            Method<ComRelease>(dev, 2)(dev);
        }
        Method<ComRelease>(di, 2)(di);
        return rc;
    }
}
'@
Add-Type -TypeDefinition $code -Language CSharp
exit ([DiProbe]::Run())
