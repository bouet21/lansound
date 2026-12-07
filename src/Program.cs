using System;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

namespace LANsound
{
    internal static class Program
    {
        [DllImport("kernel32.dll")]
        private static extern bool AttachConsole(int dwProcessId);

        [STAThread]
        private static int Main(string[] args)
        {
            bool startMinimized = false;
            bool autoStart = false;
            bool allowMulti = false;
            bool selfTest = false;
            string cliMode = null;
            string cliTarget = null;
            int cliPort = 0;

            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i].ToLowerInvariant();
                if (a == "--minimized" || a == "-m") startMinimized = true;
                else if (a == "--autostart" || a == "-a") autoStart = true;
                else if (a == "--multi") allowMulti = true;
                else if (a == "--selftest") selfTest = true;
                else if (a == "--mode" && i + 1 < args.Length) cliMode = args[++i].ToLowerInvariant();
                else if (a == "--target" && i + 1 < args.Length) cliTarget = args[++i];
                else if (a == "--port" && i + 1 < args.Length) int.TryParse(args[++i], out cliPort);
            }

            if (selfTest)
            {
                AttachConsole(-1);
                return RunSelfTest();
            }

            WasapiInterop.EnableDpiAwareness();
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            Mutex singleMutex = null;
            if (!allowMulti)
            {
                bool createdNew;
                singleMutex = new Mutex(true, "Local\\LANsound_SingleInstance_Mutex", out createdNew);
                if (!createdNew)
                {
                    MessageBox.Show(
                        "LANsound ya est\u00e1 en ejecuci\u00f3n (revisa la bandeja del sistema cerca del reloj).\n\n" +
                        "Consejo: si quieres abrir dos instancias a la vez en el mismo PC para pruebas, ejec\u00fatalo con --multi.",
                        "LANsound",
                        MessageBoxButtons.OK,
                        MessageBoxIcon.Information);
                    return 0;
                }
            }

            try
            {
                AppConfig cfg = AppConfig.Load();
                if (cliMode == "sender" || cliMode == "receiver") cfg.Mode = cliMode;
                if (!string.IsNullOrEmpty(cliTarget)) cfg.LastTargetIp = cliTarget;
                if (cliPort >= 1024 && cliPort <= 65535) cfg.AudioPort = cliPort;

                Application.Run(new MainForm(cfg, startMinimized, autoStart));
                return 0;
            }
            finally
            {
                if (singleMutex != null)
                {
                    try { singleMutex.ReleaseMutex(); } catch { }
                    singleMutex.Dispose();
                }
            }
        }

        private static int RunSelfTest()
        {
            string logPath = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "selftest.log");
            using (var log = new StreamWriter(logPath, false))
            {
                Action<string> write = delegate(string line)
                {
                    log.WriteLine(line);
                    log.Flush();
                    try { Console.WriteLine(line); } catch { }
                };

                try
                {
                    write("=== LANsound Self-Test ===");

                    // 1. Enumerate WASAPI audio endpoints
                    var devices = AudioDevices.GetRenderDevices();
                    write(string.Format("[1/5] Audio endpoints found: {0}", devices.Count - 1));
                    for (int i = 0; i < devices.Count; i++)
                    {
                        write("   - " + devices[i].Name);
                    }
                    if (devices.Count < 1) throw new Exception("No render devices list returned.");

                    // 2. Test Protocol serialization & discovery beacon
                    byte[] hdr = new byte[Protocol.HeaderSize];
                    Protocol.WriteHeader(hdr, Protocol.PacketAudioPcm16, 2, 16, 123456, 48000);
                    byte pt, ch, bits;
                    uint seq, rate;
                    if (!Protocol.TryParseHeader(hdr, hdr.Length, out pt, out ch, out bits, out seq, out rate) ||
                        pt != Protocol.PacketAudioPcm16 || ch != 2 || bits != 16 || seq != 123456 || rate != 48000)
                    {
                        throw new Exception("Protocol header round-trip failed.");
                    }

                    byte[] beacon = Protocol.BuildDiscoveryBeacon("StudioPC", "HOST1", 55199, 48000, 2, "unicast", "239.255.77.77");
                    DiscoveredSender parsed;
                    if (!Protocol.TryParseDiscoveryBeacon(beacon, beacon.Length, IPAddress.Parse("192.168.1.42"), out parsed) ||
                        parsed.StreamName != "StudioPC" || parsed.AudioPort != 55199 || parsed.IpAddress != "192.168.1.42")
                    {
                        throw new Exception("Discovery beacon parse failed.");
                    }
                    write("[2/5] Protocol & Discovery round-trip: OK");

                    // 3. Test AudioResampler (44.1 kHz Float32 Stereo -> 48 kHz Int16 Stereo)
                    var resampler = new AudioResampler(44100, 2, 32, true, 48000, 2);
                    int srcFrames = 441;
                    float[] srcTone = new float[srcFrames * 2];
                    for (int i = 0; i < srcFrames; i++)
                    {
                        float s = (float)Math.Sin(2.0 * Math.PI * 1000.0 * i / 44100.0) * 0.5f;
                        srcTone[i * 2] = s;
                        srcTone[i * 2 + 1] = s;
                    }
                    short[] dstPcm = new short[600 * 2];
                    float pL, pR;
                    GCHandle pin = GCHandle.Alloc(srcTone, GCHandleType.Pinned);
                    int outFrames;
                    try
                    {
                        outFrames = resampler.Convert(pin.AddrOfPinnedObject(), srcFrames, false, dstPcm, 0, out pL, out pR);
                    }
                    finally
                    {
                        pin.Free();
                    }
                    if (outFrames < 475 || outFrames > 485 || pL < 0.45f)
                    {
                        throw new Exception(string.Format("Resampler unexpected output: frames={0}, peak={1:0.00}", outFrames, pL));
                    }
                    write(string.Format("[3/5] Resampler 44.1k->48k: OK (outFrames={0}, peakL={1:0.00})", outFrames, pL));

                    // 4. Test AudioJitterBuffer push & resampled PLL read
                    var jb = new AudioJitterBuffer(48000, 1440);
                    byte[] pkt = new byte[Protocol.HeaderSize + 240 * 4];
                    for (int p = 0; p < 10; p++)
                    {
                        for (int f = 0; f < 240; f++)
                        {
                            short val = 10000;
                            int off = Protocol.HeaderSize + f * 4;
                            pkt[off] = (byte)(val & 0xFF);
                            pkt[off + 1] = (byte)((val >> 8) & 0xFF);
                            pkt[off + 2] = pkt[off];
                            pkt[off + 3] = pkt[off + 1];
                        }
                        jb.PushPcm16(pkt, Protocol.HeaderSize, 240, 2);
                    }
                    float[] rL = new float[480];
                    float[] rR = new float[480];
                    float rpL, rpR;
                    double bufF;
                    bool got = jb.ReadResampled(rL, rR, 480, 1.0, 1.0f, out rpL, out rpR, out bufF);
                    if (!got || rpL < 0.25f)
                    {
                        throw new Exception("JitterBuffer ReadResampled failed.");
                    }
                    write(string.Format("[4/5] JitterBuffer PLL read: OK (peak={0:0.00}, bufferedFrames={1:0})", rpL, bufF));

                    // 5. Live End-to-End WASAPI + UDP Loopback + LAN Discovery test (if audio device exists)
                    int testPort = 55197;
                    using (var disc = new LanDiscoveryListener())
                    using (var sender = new AudioSender())
                    using (var receiver = new AudioReceiver())
                    {
                        disc.Start();
                        sender.Start(AudioDevices.DefaultDeviceId, "SelfTestPC", testPort, 48000, 2, false, Protocol.DefaultMulticastGroup);
                        receiver.Start(AudioDevices.DefaultDeviceId, "127.0.0.1", testPort, false, Protocol.DefaultMulticastGroup, 30, 0, true);

                        Thread.Sleep(2200);

                        var sStats = sender.GetStats();
                        var rStats = receiver.GetStats();
                        var found = disc.GetSenders();

                        bool sawSelf = false;
                        for (int i = 0; i < found.Count; i++)
                        {
                            if (found[i].StreamName == "SelfTestPC") sawSelf = true;
                        }

                        var proc = Process.GetCurrentProcess();
                        double memMb = proc.WorkingSet64 / (1024.0 * 1024.0);

                        write(string.Format("[5/5] Live WASAPI+UDP: Sender='{0}' (clients={1}, pkts={2}) | Receiver='{3}' (rx={4}, lost={5}) | Discovered={6} | RAM={7:0.0} MB",
                            sStats.StatusText, sStats.Clients.Count, sStats.PacketsSent,
                            rStats.StatusText, rStats.PacketsReceived, rStats.PacketsLost,
                            sawSelf, memMb));

                        if (sStats.Clients.Count < 1)
                        {
                            throw new Exception("Receiver failed to register with Sender over UDP localhost.");
                        }
                        if (!sawSelf)
                        {
                            throw new Exception("LAN Discovery failed to detect local Sender beacon.");
                        }
                    }

                    write("ALL SELF-TESTS PASSED!");
                    return 0;
                }
                catch (Exception ex)
                {
                    write("SELF-TEST FAILED: " + ex.ToString());
                    return 1;
                }
            }
        }
    }
}
