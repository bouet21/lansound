using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Windows.Forms;
using Microsoft.Win32;

namespace LANsound
{
    internal sealed class AppConfig
    {
        public string Mode { get; set; }                  // "sender" or "receiver"
        public string StreamName { get; set; }
        public int AudioPort { get; set; }
        public string DeliveryMode { get; set; }          // "unicast" or "multicast"
        public string MulticastGroup { get; set; }
        public int SampleRate { get; set; }               // 48000 or 24000
        public int Channels { get; set; }                 // 2 or 1
        public string SenderDeviceId { get; set; }
        public string ReceiverDeviceId { get; set; }
        public string LastTargetIp { get; set; }
        public int LatencyMs { get; set; }                // 15, 30, 60, 120
        public int VolumePercent { get; set; }            // 0..150
        public bool MinimizeToTray { get; set; }
        public bool AutoStartStream { get; set; }

        public AppConfig()
        {
            Mode = "sender";
            StreamName = Environment.MachineName;
            AudioPort = Protocol.DefaultAudioPort;
            DeliveryMode = "unicast";
            MulticastGroup = Protocol.DefaultMulticastGroup;
            SampleRate = 48000;
            Channels = 2;
            SenderDeviceId = AudioDevices.DefaultDeviceId;
            ReceiverDeviceId = AudioDevices.DefaultDeviceId;
            LastTargetIp = "";
            LatencyMs = 30;
            VolumePercent = 100;
            MinimizeToTray = true;
            AutoStartStream = false;
        }

        public static string ConfigFilePath
        {
            get
            {
                string dir = Path.Combine(
                    Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                    "LANsound");
                return Path.Combine(dir, "config.ini");
            }
        }

        public static AppConfig Load()
        {
            var cfg = new AppConfig();
            try
            {
                string path = ConfigFilePath;
                if (!File.Exists(path)) return cfg;

                string[] lines = File.ReadAllLines(path);
                for (int i = 0; i < lines.Length; i++)
                {
                    string line = lines[i].Trim();
                    if (line.Length == 0 || line.StartsWith("#") || line.StartsWith(";")) continue;
                    int eq = line.IndexOf('=');
                    if (eq <= 0) continue;

                    string k = line.Substring(0, eq).Trim();
                    string v = line.Substring(eq + 1).Trim();

                    int intVal;
                    bool boolVal;

                    switch (k)
                    {
                        case "Mode": if (v == "sender" || v == "receiver") cfg.Mode = v; break;
                        case "StreamName": if (v.Length > 0) cfg.StreamName = v; break;
                        case "AudioPort": if (int.TryParse(v, out intVal) && intVal >= 1024 && intVal <= 65535) cfg.AudioPort = intVal; break;
                        case "DeliveryMode": if (v == "unicast" || v == "multicast") cfg.DeliveryMode = v; break;
                        case "MulticastGroup": if (v.Length > 0) cfg.MulticastGroup = v; break;
                        case "SampleRate": if (int.TryParse(v, out intVal) && (intVal == 48000 || intVal == 24000)) cfg.SampleRate = intVal; break;
                        case "Channels": if (int.TryParse(v, out intVal) && (intVal == 1 || intVal == 2)) cfg.Channels = intVal; break;
                        case "SenderDeviceId": if (v.Length > 0) cfg.SenderDeviceId = v; break;
                        case "ReceiverDeviceId": if (v.Length > 0) cfg.ReceiverDeviceId = v; break;
                        case "LastTargetIp": cfg.LastTargetIp = v; break;
                        case "LatencyMs": if (int.TryParse(v, out intVal) && intVal >= 10 && intVal <= 250) cfg.LatencyMs = intVal; break;
                        case "VolumePercent": if (int.TryParse(v, out intVal) && intVal >= 0 && intVal <= 150) cfg.VolumePercent = intVal; break;
                        case "MinimizeToTray": if (bool.TryParse(v, out boolVal)) cfg.MinimizeToTray = boolVal; break;
                        case "AutoStartStream": if (bool.TryParse(v, out boolVal)) cfg.AutoStartStream = boolVal; break;
                    }
                }
            }
            catch
            {
            }
            return cfg;
        }

        public void Save()
        {
            try
            {
                string path = ConfigFilePath;
                string dir = Path.GetDirectoryName(path);
                if (!Directory.Exists(dir))
                {
                    Directory.CreateDirectory(dir);
                }

                var lines = new List<string>();
                lines.Add("# LANsound configuration");
                lines.Add("Mode=" + Mode);
                lines.Add("StreamName=" + StreamName);
                lines.Add("AudioPort=" + AudioPort);
                lines.Add("DeliveryMode=" + DeliveryMode);
                lines.Add("MulticastGroup=" + MulticastGroup);
                lines.Add("SampleRate=" + SampleRate);
                lines.Add("Channels=" + Channels);
                lines.Add("SenderDeviceId=" + SenderDeviceId);
                lines.Add("ReceiverDeviceId=" + ReceiverDeviceId);
                lines.Add("LastTargetIp=" + LastTargetIp);
                lines.Add("LatencyMs=" + LatencyMs);
                lines.Add("VolumePercent=" + VolumePercent);
                lines.Add("MinimizeToTray=" + MinimizeToTray);
                lines.Add("AutoStartStream=" + AutoStartStream);

                File.WriteAllLines(path, lines.ToArray());
            }
            catch
            {
            }
        }
    }

    internal static class WindowsIntegration
    {
        private const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string AppValueName = "LANsound";

        public static bool IsStartupEnabled()
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(RunKeyPath, false))
                {
                    if (key == null) return false;
                    object val = key.GetValue(AppValueName);
                    return val != null && !string.IsNullOrEmpty(val.ToString());
                }
            }
            catch
            {
                return false;
            }
        }

        public static bool SetStartupEnabled(bool enable, bool autoStartStream)
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(RunKeyPath, true))
                {
                    if (key == null) return false;
                    if (enable)
                    {
                        string exe = Application.ExecutablePath;
                        string args = autoStartStream ? " --minimized --autostart" : " --minimized";
                        key.SetValue(AppValueName, "\"" + exe + "\"" + args);
                    }
                    else
                    {
                        key.DeleteValue(AppValueName, false);
                    }
                    return true;
                }
            }
            catch
            {
                return false;
            }
        }

        public static bool ConfigureFirewall(int audioPort, out string message)
        {
            try
            {
                string exe = Application.ExecutablePath;
                string script = string.Format(
                    "/c netsh advfirewall firewall delete rule name=\"LANsound UDP\" >nul 2>&1 & " +
                    "netsh advfirewall firewall add rule name=\"LANsound UDP\" dir=in action=allow protocol=UDP localport={0},{1} profile=private,domain & " +
                    "netsh advfirewall firewall delete rule name=\"LANsound App\" >nul 2>&1 & " +
                    "netsh advfirewall firewall add rule name=\"LANsound App\" dir=in action=allow program=\"{2}\" profile=private,domain",
                    audioPort,
                    Protocol.DiscoveryPort,
                    exe);

                var psi = new ProcessStartInfo("cmd.exe", script);
                psi.Verb = "runas";
                psi.UseShellExecute = true;
                psi.WindowStyle = ProcessWindowStyle.Hidden;

                using (Process p = Process.Start(psi))
                {
                    if (p != null)
                    {
                        p.WaitForExit(15000);
                        if (p.ExitCode == 0)
                        {
                            message = string.Format("Reglas de Firewall agregadas (UDP {0} y {1} en red privada).", audioPort, Protocol.DiscoveryPort);
                            return true;
                        }
                    }
                }
                message = "No se pudieron aplicar las reglas de Firewall.";
                return false;
            }
            catch (Exception ex)
            {
                message = "Operaci\u00f3n cancelada o sin permisos: " + ex.Message;
                return false;
            }
        }

        public static List<string> GetLocalLanIPv4Addresses()
        {
            var result = new List<string>();
            try
            {
                NetworkInterface[] nics = NetworkInterface.GetAllNetworkInterfaces();
                for (int i = 0; i < nics.Length; i++)
                {
                    NetworkInterface nic = nics[i];
                    if (nic.OperationalStatus != OperationalStatus.Up) continue;
                    if (nic.NetworkInterfaceType == NetworkInterfaceType.Loopback ||
                        nic.NetworkInterfaceType == NetworkInterfaceType.Tunnel) continue;

                    IPInterfaceProperties props = nic.GetIPProperties();
                    foreach (UnicastIPAddressInformation addr in props.UnicastAddresses)
                    {
                        if (addr.Address.AddressFamily == AddressFamily.InterNetwork &&
                            !IPAddress.IsLoopback(addr.Address))
                        {
                            string ip = addr.Address.ToString();
                            if (!ip.StartsWith("169.254.") && !result.Contains(ip))
                            {
                                result.Add(ip);
                            }
                        }
                    }
                }
            }
            catch
            {
            }
            return result;
        }

        public static List<IPAddress> GetBroadcastAddresses()
        {
            var list = new List<IPAddress>();
            list.Add(IPAddress.Broadcast);
            try
            {
                NetworkInterface[] nics = NetworkInterface.GetAllNetworkInterfaces();
                for (int i = 0; i < nics.Length; i++)
                {
                    NetworkInterface nic = nics[i];
                    if (nic.OperationalStatus != OperationalStatus.Up) continue;
                    if (nic.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;

                    IPInterfaceProperties props = nic.GetIPProperties();
                    foreach (UnicastIPAddressInformation addr in props.UnicastAddresses)
                    {
                        if (addr.Address.AddressFamily == AddressFamily.InterNetwork && addr.IPv4Mask != null)
                        {
                            byte[] ipBytes = addr.Address.GetAddressBytes();
                            byte[] maskBytes = addr.IPv4Mask.GetAddressBytes();
                            byte[] bcast = new byte[4];
                            for (int b = 0; b < 4; b++)
                            {
                                bcast[b] = (byte)(ipBytes[b] | (~maskBytes[b] & 0xFF));
                            }
                            var bcastIp = new IPAddress(bcast);
                            if (!list.Contains(bcastIp))
                            {
                                list.Add(bcastIp);
                            }
                        }
                    }
                }
            }
            catch
            {
            }
            return list;
        }
    }
}
