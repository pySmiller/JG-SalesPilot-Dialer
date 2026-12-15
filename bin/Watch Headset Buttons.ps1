param([ValidateRange(1, 300)][int]$Seconds = 60)

$ErrorActionPreference = 'Stop'
$logPath = Join-Path ([System.IO.Path]::GetTempPath()) 'RC headset buttons.txt'

Add-Type -ReferencedAssemblies System.Windows.Forms -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public sealed class HeadsetButtonWatcher : NativeWindow, IDisposable
{
    private const uint Hid = 2;
    private const int WmInput = 0x00FF;
    private const uint ReadInput = 0x10000003;
    private const uint DeviceInfo = 0x2000000B;
    private const uint PreparsedData = 0x20000005;
    private const uint InputSink = 0x100;
    private const int HidSuccess = 0x00110000;
    private readonly Dictionary<IntPtr, Device> devices = new Dictionary<IntPtr, Device>();
    private readonly StreamWriter log;
    private int reports;

    [StructLayout(LayoutKind.Sequential)]
    private struct RawDevice { public IntPtr Handle; public uint Type; }
    [StructLayout(LayoutKind.Sequential, Size = 32)]
    private struct HidInfo
    {
        public uint Size, Type, Vendor, Product, Version;
        public ushort Page, Usage;
    }
    [StructLayout(LayoutKind.Sequential)]
    private struct Registration
    {
        public ushort Page, Usage;
        public uint Flags;
        public IntPtr Target;
    }
    [StructLayout(LayoutKind.Sequential)]
    private struct Header { public uint Type, Size; public IntPtr Device, WParam; }

    private sealed class Device
    {
        public HidInfo Info;
        public IntPtr Descriptor;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern uint GetRawInputDeviceList([Out] RawDevice[] list, ref uint count, uint size);
    [DllImport("user32.dll", EntryPoint = "GetRawInputDeviceInfoW", SetLastError = true)]
    private static extern uint GetHidInfo(IntPtr device, uint command, ref HidInfo info, ref uint size);
    [DllImport("user32.dll", EntryPoint = "GetRawInputDeviceInfoW", SetLastError = true)]
    private static extern uint GetHidData(IntPtr device, uint command, IntPtr data, ref uint size);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool RegisterRawInputDevices(Registration[] devices, uint count, uint size);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern uint GetRawInputData(IntPtr input, uint command, [Out] byte[] data,
                                              ref uint size, uint headerSize);
    [DllImport("hid.dll")]
    private static extern int HidP_GetUsages(int reportType, ushort usagePage, ushort linkCollection,
                                            [Out] ushort[] usages, ref uint count, IntPtr descriptor,
                                            byte[] report, uint reportLength);

    private HeadsetButtonWatcher(StreamWriter log)
    {
        this.log = log;
        CreateHandle(new CreateParams { Parent = new IntPtr(-3) }); // HWND_MESSAGE
    }

    public static void Run(int seconds, string path)
    {
        using (var log = new StreamWriter(path))
        using (var watcher = new HeadsetButtonWatcher(log))
        using (var timer = new Timer { Interval = seconds * 1000 })
        {
            log.AutoFlush = true;
            watcher.Register();
            watcher.Write("Listening for " + seconds + " seconds. Press mute twice, about two seconds apart.");
            watcher.Write("Using a Poly BT700? Keep it connected before starting. Log: " + path);
            timer.Tick += delegate { Application.ExitThread(); };
            timer.Start();
            Application.Run();
            watcher.Write("Finished. HID reports received: " + watcher.reports);
        }
    }

    private void Register()
    {
        uint count = 0;
        uint size = (uint)Marshal.SizeOf(typeof(RawDevice));
        if (GetRawInputDeviceList(null, ref count, size) == uint.MaxValue)
            throw new Win32Exception();
        var list = new RawDevice[count];
        uint returned = GetRawInputDeviceList(list, ref count, size);
        if (returned == uint.MaxValue)
            throw new Win32Exception();

        var registrations = new List<Registration>();
        var seen = new HashSet<int>();
        for (int i = 0; i < returned; i++)
        {
            var raw = list[i];
            if (raw.Type != Hid) continue;
            uint infoSize = (uint)Marshal.SizeOf(typeof(HidInfo));
            var info = new HidInfo { Size = infoSize };
            if (GetHidInfo(raw.Handle, DeviceInfo, ref info, ref infoSize) == uint.MaxValue) continue;
            bool headsetPage = info.Page == 0x0B || info.Page == 0x0C;
            bool polyVendorPage = info.Vendor == 0x047F && info.Page >= 0xFF00;
            if (!headsetPage && !polyVendorPage) continue;

            devices[raw.Handle] = new Device { Info = info, Descriptor = GetDescriptor(raw.Handle) };
            Write("Watching " + Describe(info));
            if (seen.Add((info.Page << 16) | info.Usage))
                registrations.Add(new Registration { Page = info.Page, Usage = info.Usage,
                                                     Flags = InputSink, Target = Handle });
        }
        if (registrations.Count == 0)
        {
            Write("No supported headset HID collections found. Connect the headset or USB adapter and rerun.");
            return;
        }
        if (!RegisterRawInputDevices(registrations.ToArray(), (uint)registrations.Count,
                                     (uint)Marshal.SizeOf(typeof(Registration))))
            throw new Win32Exception();
    }

    private static IntPtr GetDescriptor(IntPtr handle)
    {
        uint size = 0;
        if (GetHidData(handle, PreparsedData, IntPtr.Zero, ref size) == uint.MaxValue || size == 0)
            return IntPtr.Zero;
        IntPtr data = Marshal.AllocHGlobal((int)size);
        if (GetHidData(handle, PreparsedData, data, ref size) != uint.MaxValue) return data;
        Marshal.FreeHGlobal(data);
        return IntPtr.Zero;
    }

    protected override void WndProc(ref Message message)
    {
        if (message.Msg == WmInput) ReadReport(message.LParam);
        base.WndProc(ref message);
    }

    private void ReadReport(IntPtr input)
    {
        uint size = 0;
        uint header = (uint)Marshal.SizeOf(typeof(Header));
        if (GetRawInputData(input, ReadInput, null, ref size, header) == uint.MaxValue || size < header + 8)
            return;
        var data = new byte[size];
        if (GetRawInputData(input, ReadInput, data, ref size, header) != size || BitConverter.ToUInt32(data, 0) != Hid)
            return;
        IntPtr handle = IntPtr.Size == 8 ? new IntPtr(BitConverter.ToInt64(data, 8)) : new IntPtr(BitConverter.ToInt32(data, 8));
        Device device;
        if (!devices.TryGetValue(handle, out device)) return;

        int offset = (int)header;
        int length = BitConverter.ToInt32(data, offset);
        int count = BitConverter.ToInt32(data, offset + 4);
        offset += 8;
        if (length <= 0 || count <= 0 || count > (size - offset) / length) return;
        for (int i = 0; i < count; i++)
        {
            var report = new byte[length];
            Buffer.BlockCopy(data, offset + i * length, report, 0, length);
            var usages = new List<string>();
            ReadUsages(device, report, 0x0B, usages);
            ReadUsages(device, report, 0x0C, usages);
            reports++;
            Write(DateTime.Now.ToString("HH:mm:ss.fff") + "  " + Describe(device.Info) + "  " +
                  BitConverter.ToString(report) + (usages.Count == 0 ? "" : "  " + string.Join(", ", usages)));
        }
    }

    private static void ReadUsages(Device device, byte[] report, ushort page, List<string> output)
    {
        if (device.Descriptor == IntPtr.Zero) return;
        var usages = new ushort[128];
        uint count = (uint)usages.Length;
        if (HidP_GetUsages(0, page, 0, usages, ref count, device.Descriptor, report, (uint)report.Length) != HidSuccess)
            return;
        for (int i = 0; i < count; i++)
        {
            ushort usage = usages[i];
            string label = "";
            if (page == 0x0B && usage == 0x2F) label = " Phone Mute";
            if (page == 0x0B && usage == 0x20) label = " Hook Switch";
            if (page == 0x0C && usage == 0xE2) label = " Speaker Mute";
            if (page == 0x0C && usage == 0xE9) label = " Volume Up";
            if (page == 0x0C && usage == 0xEA) label = " Volume Down";
            output.Add(string.Format("{0:X2}:{1:X2}{2}", page, usage, label));
        }
    }

    private static string Describe(HidInfo info)
    {
        string name = info.Vendor == 0x047F && info.Product == 0x02E6 ? "Poly BT700 " : "";
        return string.Format("{0}{1:X4}:{2:X4} collection {3:X2}:{4:X2}",
                             name, info.Vendor, info.Product, info.Page, info.Usage);
    }

    private void Write(string message)
    {
        Console.WriteLine(message);
        log.WriteLine(message);
    }

    public void Dispose()
    {
        DestroyHandle();
        foreach (var device in devices.Values)
            if (device.Descriptor != IntPtr.Zero) Marshal.FreeHGlobal(device.Descriptor);
    }
}
'@

[HeadsetButtonWatcher]::Run($Seconds, $logPath)
