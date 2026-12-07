using System;
using System.Net;
using System.Net.Sockets;
using System.Text;

namespace LANsound
{
    internal static class Protocol
    {
        public const int DefaultAudioPort = 55123;
        public const int DiscoveryPort = 55124;
        public const string DefaultMulticastGroup = "239.255.77.77";
        public const string DiscoveryMulticastGroup = "239.255.77.78";

        public const byte Version = 1;
        public const int HeaderSize = 16;

        public const byte Magic0 = (byte)'L';
        public const byte Magic1 = (byte)'N';
        public const byte Magic2 = (byte)'S';
        public const byte Magic3 = (byte)'A';

        public const byte PacketAudioPcm16 = 1;
        public const byte PacketSilence = 2;
        public const byte PacketClientHello = 3;
        public const byte PacketClientBye = 4;
        public const byte PacketServerAck = 5;

        public const int SIO_UDP_CONNRESET = -1744830452;

        public static void DisableUdpConnReset(Socket socket)
        {
            try
            {
                socket.IOControl(SIO_UDP_CONNRESET, new byte[] { 0 }, null);
            }
            catch
            {
            }
        }

        public static int WriteHeader(
            byte[] buf,
            byte packetType,
            byte channels,
            byte bitsPerSample,
            uint sequence,
            uint sampleRate)
        {
            buf[0] = Magic0;
            buf[1] = Magic1;
            buf[2] = Magic2;
            buf[3] = Magic3;
            buf[4] = Version;
            buf[5] = packetType;
            buf[6] = channels;
            buf[7] = bitsPerSample;

            buf[8] = (byte)(sequence & 0xFF);
            buf[9] = (byte)((sequence >> 8) & 0xFF);
            buf[10] = (byte)((sequence >> 16) & 0xFF);
            buf[11] = (byte)((sequence >> 24) & 0xFF);

            buf[12] = (byte)(sampleRate & 0xFF);
            buf[13] = (byte)((sampleRate >> 8) & 0xFF);
            buf[14] = (byte)((sampleRate >> 16) & 0xFF);
            buf[15] = (byte)((sampleRate >> 24) & 0xFF);

            return HeaderSize;
        }

        public static bool TryParseHeader(
            byte[] buf,
            int length,
            out byte packetType,
            out byte channels,
            out byte bitsPerSample,
            out uint sequence,
            out uint sampleRate)
        {
            packetType = 0;
            channels = 0;
            bitsPerSample = 0;
            sequence = 0;
            sampleRate = 0;

            if (length < HeaderSize) return false;
            if (buf[0] != Magic0 || buf[1] != Magic1 || buf[2] != Magic2 || buf[3] != Magic3) return false;
            if (buf[4] != Version) return false;

            packetType = buf[5];
            channels = buf[6];
            bitsPerSample = buf[7];
            sequence = (uint)(buf[8] | (buf[9] << 8) | (buf[10] << 16) | (buf[11] << 24));
            sampleRate = (uint)(buf[12] | (buf[13] << 8) | (buf[14] << 16) | (buf[15] << 24));
            return true;
        }

        public static byte[] BuildControlPacket(byte packetType, string textPayload)
        {
            byte[] textBytes = string.IsNullOrEmpty(textPayload)
                ? new byte[0]
                : Encoding.UTF8.GetBytes(textPayload);
            byte[] pkt = new byte[HeaderSize + textBytes.Length];
            WriteHeader(pkt, packetType, 0, 0, 0, 0);
            if (textBytes.Length > 0)
            {
                Buffer.BlockCopy(textBytes, 0, pkt, HeaderSize, textBytes.Length);
            }
            return pkt;
        }

        public static string ExtractControlText(byte[] buf, int length)
        {
            if (length <= HeaderSize) return "";
            try
            {
                return Encoding.UTF8.GetString(buf, HeaderSize, length - HeaderSize).Trim();
            }
            catch
            {
                return "";
            }
        }

        public static byte[] BuildDiscoveryBeacon(
            string streamName,
            string hostname,
            int audioPort,
            int sampleRate,
            int channels,
            string deliveryMode,
            string multicastGroup)
        {
            string safeName = (streamName ?? hostname ?? "PC").Replace("|", " ");
            string safeHost = (hostname ?? "PC").Replace("|", " ");
            string payload = string.Format(
                "LNS_BEACON|v1|{0}|{1}|{2}|{3}|{4}|{5}|{6}",
                safeName,
                safeHost,
                audioPort,
                sampleRate,
                channels,
                deliveryMode ?? "unicast",
                multicastGroup ?? DefaultMulticastGroup);
            return Encoding.UTF8.GetBytes(payload);
        }

        public static bool TryParseDiscoveryBeacon(byte[] data, int length, IPAddress sourceIp, out DiscoveredSender sender)
        {
            sender = null;
            if (length < 15 || length > 512) return false;
            try
            {
                string text = Encoding.UTF8.GetString(data, 0, length);
                if (!text.StartsWith("LNS_BEACON|v1|")) return false;
                string[] parts = text.Split('|');
                if (parts.Length < 9) return false;

                int port, rate, ch;
                if (!int.TryParse(parts[4], out port)) return false;
                if (!int.TryParse(parts[5], out rate)) return false;
                if (!int.TryParse(parts[6], out ch)) return false;

                sender = new DiscoveredSender
                {
                    StreamName = parts[2],
                    Hostname = parts[3],
                    IpAddress = sourceIp.ToString(),
                    AudioPort = port,
                    SampleRate = rate,
                    Channels = ch,
                    DeliveryMode = parts[7],
                    MulticastGroup = parts[8],
                    LastSeenUtc = DateTime.UtcNow
                };
                return true;
            }
            catch
            {
                return false;
            }
        }
    }

    internal sealed class DiscoveredSender
    {
        public string StreamName { get; set; }
        public string Hostname { get; set; }
        public string IpAddress { get; set; }
        public int AudioPort { get; set; }
        public int SampleRate { get; set; }
        public int Channels { get; set; }
        public string DeliveryMode { get; set; }
        public string MulticastGroup { get; set; }
        public DateTime LastSeenUtc { get; set; }

        public string Key
        {
            get { return IpAddress + ":" + AudioPort; }
        }

        public override string ToString()
        {
            string modeLabel = (DeliveryMode == "multicast") ? "Multicast" : "Unicast";
            string chLabel = (Channels == 1) ? "Mono" : "Est\u00e9reo";
            return string.Format("{0} ({1}:{2}) - {3} kHz {4} [{5}]",
                StreamName, IpAddress, AudioPort, SampleRate / 1000, chLabel, modeLabel);
        }
    }
}
