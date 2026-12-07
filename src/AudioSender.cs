using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading;

namespace LANsound
{
    internal sealed class ConnectedClientInfo
    {
        public string Key { get; set; }
        public string Hostname { get; set; }
        public IPEndPoint EndPoint { get; set; }
        public DateTime LastSeenUtc { get; set; }
    }

    internal sealed class SenderStats
    {
        public bool IsRunning { get; set; }
        public bool IsAudioActive { get; set; }
        public string StatusText { get; set; }
        public string ActiveDeviceName { get; set; }
        public float PeakL { get; set; }
        public float PeakR { get; set; }
        public double BitrateKbps { get; set; }
        public long PacketsSent { get; set; }
        public List<ConnectedClientInfo> Clients { get; set; }
    }

    internal sealed class AudioSender : IDisposable
    {
        private readonly object _clientsLock = new object();
        private readonly Dictionary<string, ConnectedClientInfo> _clients = new Dictionary<string, ConnectedClientInfo>();

        private volatile bool _running;
        private Thread _captureThread;
        private Thread _controlThread;
        private Socket _udpSocket;
        private Socket _discoverySocket;

        private string _deviceId;
        private string _streamName;
        private int _audioPort;
        private int _sampleRate;
        private int _channels;
        private bool _useMulticast;
        private IPEndPoint _multicastEndPoint;
        private string _multicastGroup;

        private volatile float _peakL;
        private volatile float _peakR;
        private volatile bool _audioActive;
        private volatile string _statusText = "Detenido";
        private volatile string _activeDeviceName = "";
        private long _packetsSent;
        private long _bytesSentWindow;
        private double _bitrateKbps;
        private Stopwatch _bitrateSw = new Stopwatch();

        public bool IsRunning { get { return _running; } }

        public event Action<string> ErrorOccurred;

        public void Start(
            string deviceId,
            string streamName,
            int audioPort,
            int sampleRate,
            int channels,
            bool useMulticast,
            string multicastGroup)
        {
            if (_running) return;

            _deviceId = deviceId;
            _streamName = string.IsNullOrEmpty(streamName) ? Environment.MachineName : streamName;
            _audioPort = audioPort;
            _sampleRate = (sampleRate == 24000) ? 24000 : 48000;
            _channels = (channels == 1) ? 1 : 2;
            _useMulticast = useMulticast;
            _multicastGroup = string.IsNullOrEmpty(multicastGroup) ? Protocol.DefaultMulticastGroup : multicastGroup;

            IPAddress mcAddr;
            if (!IPAddress.TryParse(_multicastGroup, out mcAddr))
            {
                mcAddr = IPAddress.Parse(Protocol.DefaultMulticastGroup);
                _multicastGroup = Protocol.DefaultMulticastGroup;
            }
            _multicastEndPoint = new IPEndPoint(mcAddr, _audioPort);

            lock (_clientsLock)
            {
                _clients.Clear();
            }

            _packetsSent = 0;
            _bytesSentWindow = 0;
            _bitrateKbps = 0;
            _peakL = 0;
            _peakR = 0;
            _audioActive = false;
            _bitrateSw.Restart();

            try
            {
                _udpSocket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                Protocol.DisableUdpConnReset(_udpSocket);
                _udpSocket.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                _udpSocket.SendBufferSize = 256 * 1024;
                _udpSocket.ReceiveBufferSize = 64 * 1024;
                _udpSocket.ReceiveTimeout = 250;
                _udpSocket.Bind(new IPEndPoint(IPAddress.Any, _audioPort));

                if (_useMulticast)
                {
                    _udpSocket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastTimeToLive, 2);
                    _udpSocket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastLoopback, true);
                }

                _discoverySocket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                Protocol.DisableUdpConnReset(_discoverySocket);
                _discoverySocket.EnableBroadcast = true;
                _discoverySocket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastTimeToLive, 2);
                _discoverySocket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastLoopback, true);
            }
            catch (Exception ex)
            {
                CleanupSockets();
                throw new InvalidOperationException(
                    string.Format("No se pudo abrir el puerto UDP {0}: {1}", _audioPort, ex.Message), ex);
            }

            _running = true;
            _statusText = "Iniciando captura WASAPI...";

            _controlThread = new Thread(ControlAndDiscoveryLoop);
            _controlThread.IsBackground = true;
            _controlThread.Name = "LANsound-SenderControl";
            _controlThread.Start();

            _captureThread = new Thread(CaptureLoop);
            _captureThread.IsBackground = true;
            _captureThread.Name = "LANsound-WasapiCapture";
            _captureThread.Priority = ThreadPriority.Highest;
            _captureThread.Start();
        }

        public void Stop()
        {
            if (!_running) return;
            _running = false;

            CleanupSockets();

            if (_captureThread != null && _captureThread.IsAlive)
            {
                _captureThread.Join(1500);
            }
            if (_controlThread != null && _controlThread.IsAlive)
            {
                _controlThread.Join(1000);
            }

            _captureThread = null;
            _controlThread = null;
            _peakL = 0;
            _peakR = 0;
            _audioActive = false;
            _bitrateKbps = 0;
            _statusText = "Detenido";

            lock (_clientsLock)
            {
                _clients.Clear();
            }
        }

        public SenderStats GetStats()
        {
            double elapsed = _bitrateSw.Elapsed.TotalSeconds;
            if (elapsed >= 0.5)
            {
                long bytes = Interlocked.Exchange(ref _bytesSentWindow, 0);
                _bitrateKbps = (bytes * 8.0) / (elapsed * 1000.0);
                _bitrateSw.Restart();
            }

            var clientsCopy = new List<ConnectedClientInfo>();
            lock (_clientsLock)
            {
                foreach (var kv in _clients)
                {
                    clientsCopy.Add(kv.Value);
                }
            }

            return new SenderStats
            {
                IsRunning = _running,
                IsAudioActive = _audioActive,
                StatusText = _statusText,
                ActiveDeviceName = _activeDeviceName,
                PeakL = _peakL,
                PeakR = _peakR,
                BitrateKbps = _bitrateKbps,
                PacketsSent = Interlocked.Read(ref _packetsSent),
                Clients = clientsCopy
            };
        }

        private void CleanupSockets()
        {
            try { if (_udpSocket != null) _udpSocket.Close(); } catch { }
            try { if (_discoverySocket != null) _discoverySocket.Close(); } catch { }
            _udpSocket = null;
            _discoverySocket = null;
        }

        private void ControlAndDiscoveryLoop()
        {
            byte[] rxBuf = new byte[1024];
            byte[] ackPkt = Protocol.BuildControlPacket(Protocol.PacketServerAck, _streamName);
            byte[] beacon = Protocol.BuildDiscoveryBeacon(
                _streamName,
                Environment.MachineName,
                _audioPort,
                _sampleRate,
                _channels,
                _useMulticast ? "multicast" : "unicast",
                _multicastGroup);

            var mcDiscoveryEp = new IPEndPoint(IPAddress.Parse(Protocol.DiscoveryMulticastGroup), Protocol.DiscoveryPort);
            var lastBeacon = DateTime.MinValue;
            var lastPrune = DateTime.UtcNow;

            while (_running)
            {
                DateTime now = DateTime.UtcNow;

                // Send LAN discovery beacon every 1.2s
                if ((now - lastBeacon).TotalMilliseconds >= 1200)
                {
                    lastBeacon = now;
                    SendDiscoveryBeacon(beacon, mcDiscoveryEp);
                }

                // Prune inactive unicast clients (>8s without keepalive)
                if ((now - lastPrune).TotalSeconds >= 2.0)
                {
                    lastPrune = now;
                    lock (_clientsLock)
                    {
                        var stale = new List<string>();
                        foreach (var kv in _clients)
                        {
                            if ((now - kv.Value.LastSeenUtc).TotalSeconds > 8.0)
                            {
                                stale.Add(kv.Key);
                            }
                        }
                        for (int i = 0; i < stale.Count; i++)
                        {
                            _clients.Remove(stale[i]);
                        }
                    }
                }

                // Listen for ClientHello / ClientBye on _udpSocket
                Socket sock = _udpSocket;
                if (sock == null) break;

                try
                {
                    EndPoint remote = new IPEndPoint(IPAddress.Any, 0);
                    int received = sock.ReceiveFrom(rxBuf, ref remote);
                    if (received >= Protocol.HeaderSize)
                    {
                        byte pktType, ch, bits;
                        uint seq, rate;
                        if (Protocol.TryParseHeader(rxBuf, received, out pktType, out ch, out bits, out seq, out rate))
                        {
                            var ipEp = remote as IPEndPoint;
                            if (ipEp != null)
                            {
                                string key = ipEp.Address + ":" + ipEp.Port;
                                if (pktType == Protocol.PacketClientHello)
                                {
                                    string host = Protocol.ExtractControlText(rxBuf, received);
                                    if (string.IsNullOrEmpty(host)) host = ipEp.Address.ToString();

                                    lock (_clientsLock)
                                    {
                                        ConnectedClientInfo info;
                                        if (!_clients.TryGetValue(key, out info))
                                        {
                                            info = new ConnectedClientInfo
                                            {
                                                Key = key,
                                                EndPoint = ipEp
                                            };
                                            _clients[key] = info;
                                        }
                                        info.Hostname = host;
                                        info.LastSeenUtc = DateTime.UtcNow;
                                    }

                                    try { sock.SendTo(ackPkt, ipEp); } catch { }
                                }
                                else if (pktType == Protocol.PacketClientBye)
                                {
                                    lock (_clientsLock)
                                    {
                                        _clients.Remove(key);
                                    }
                                }
                            }
                        }
                    }
                }
                catch (SocketException ex)
                {
                    if (ex.SocketErrorCode != SocketError.TimedOut && _running)
                    {
                        Thread.Sleep(50);
                    }
                }
                catch (ObjectDisposedException)
                {
                    break;
                }
                catch
                {
                    Thread.Sleep(50);
                }
            }
        }

        private void SendDiscoveryBeacon(byte[] beacon, IPEndPoint mcEp)
        {
            Socket ds = _discoverySocket;
            if (ds == null) return;

            var bcasts = WindowsIntegration.GetBroadcastAddresses();
            for (int i = 0; i < bcasts.Count; i++)
            {
                try
                {
                    ds.SendTo(beacon, new IPEndPoint(bcasts[i], Protocol.DiscoveryPort));
                }
                catch
                {
                }
            }

            try
            {
                ds.SendTo(beacon, mcEp);
            }
            catch
            {
            }
        }

        private void CaptureLoop()
        {
            WasapiInterop.timeBeginPeriod(1);
            uint mmcssTaskIndex = 0;
            IntPtr mmcssHandle = WasapiInterop.AvSetMmThreadCharacteristics("Pro Audio", ref mmcssTaskIndex);

            uint sequence = 0;

            try
            {
                while (_running)
                {
                    bool invalidated = false;
                    try
                    {
                        invalidated = RunWasapiLoopbackSession(ref sequence);
                    }
                    catch (Exception ex)
                    {
                        if (_running)
                        {
                            _statusText = "Error de audio: " + ex.Message;
                            var handler = ErrorOccurred;
                            if (handler != null) handler(ex.Message);
                            Thread.Sleep(1000);
                        }
                    }

                    if (invalidated && _running)
                    {
                        _statusText = "Cambio de dispositivo detectado, reconectando...";
                        Thread.Sleep(300);
                    }
                }
            }
            finally
            {
                if (mmcssHandle != IntPtr.Zero)
                {
                    WasapiInterop.AvRevertMmThreadCharacteristics(mmcssHandle);
                }
                WasapiInterop.timeEndPeriod(1);
            }
        }

        private bool RunWasapiLoopbackSession(ref uint sequence)
        {
            WasapiInterop.IMMDeviceEnumerator enumerator = null;
            WasapiInterop.IMMDevice device = null;
            WasapiInterop.IAudioClient audioClient = null;
            WasapiInterop.IAudioCaptureClient captureClient = null;
            IntPtr mixFormatPtr = IntPtr.Zero;

            try
            {
                enumerator = WasapiInterop.CreateEnumerator();
                device = AudioDevices.ResolveRenderDevice(enumerator, _deviceId);
                string openDeviceId = null;
                device.GetId(out openDeviceId);
                bool followDefault = string.IsNullOrEmpty(_deviceId) || _deviceId == AudioDevices.DefaultDeviceId;
                _activeDeviceName = AudioDevices.GetFriendlyName(device);

                Guid iidAudioClient = WasapiInterop.IID_IAudioClient;
                object clientObj;
                int hr = device.Activate(ref iidAudioClient, WasapiInterop.CLSCTX_ALL, IntPtr.Zero, out clientObj);
                if (hr != WasapiInterop.S_OK || clientObj == null)
                {
                    throw new InvalidOperationException(string.Format("Activate IAudioClient fall\u00f3 (0x{0:X8})", hr));
                }
                audioClient = (WasapiInterop.IAudioClient)clientObj;

                hr = audioClient.GetMixFormat(out mixFormatPtr);
                if (hr != WasapiInterop.S_OK || mixFormatPtr == IntPtr.Zero)
                {
                    throw new InvalidOperationException(string.Format("GetMixFormat fall\u00f3 (0x{0:X8})", hr));
                }

                var mixFmt = (WasapiInterop.WAVEFORMATEX)Marshal.PtrToStructure(mixFormatPtr, typeof(WasapiInterop.WAVEFORMATEX));
                bool isFloat = WasapiInterop.IsFloatFormat(mixFormatPtr);

                // 50 ms capture ring buffer in WASAPI shared loopback mode
                long hnsBufferDuration = 500000; // 50 ms in 100-ns units
                hr = audioClient.Initialize(
                    WasapiInterop.AUDCLNT_SHAREMODE.AUDCLNT_SHAREMODE_SHARED,
                    WasapiInterop.AUDCLNT_STREAMFLAGS_LOOPBACK,
                    hnsBufferDuration,
                    0,
                    mixFormatPtr,
                    IntPtr.Zero);

                if (hr != WasapiInterop.S_OK)
                {
                    throw new InvalidOperationException(string.Format("IAudioClient.Initialize loopback fall\u00f3 (0x{0:X8})", hr));
                }

                Guid iidCapture = WasapiInterop.IID_IAudioCaptureClient;
                object capObj;
                hr = audioClient.GetService(ref iidCapture, out capObj);
                if (hr != WasapiInterop.S_OK || capObj == null)
                {
                    throw new InvalidOperationException(string.Format("GetService IAudioCaptureClient fall\u00f3 (0x{0:X8})", hr));
                }
                captureClient = (WasapiInterop.IAudioCaptureClient)capObj;

                hr = audioClient.Start();
                if (hr != WasapiInterop.S_OK)
                {
                    throw new InvalidOperationException(string.Format("IAudioClient.Start fall\u00f3 (0x{0:X8})", hr));
                }

                _statusText = _useMulticast
                    ? string.Format("Transmitiendo (Multicast {0}:{1})", _multicastGroup, _audioPort)
                    : string.Format("Transmitiendo (Puerto UDP {0})", _audioPort);

                var resampler = new AudioResampler(
                    (int)mixFmt.nSamplesPerSec,
                    mixFmt.nChannels,
                    mixFmt.wBitsPerSample,
                    isFloat,
                    _sampleRate,
                    _channels);

                // 5 ms per UDP packet -> 240 frames @ 48 kHz = 960 bytes stereo (fits cleanly in 1 Ethernet frame)
                int packetFrames = _sampleRate / 200;
                int packetSamples = packetFrames * _channels;
                int packetPayloadBytes = packetSamples * 2;

                short[] accumBuf = new short[packetSamples * 16];
                int accumFrames = 0;

                byte[] udpPacket = new byte[Protocol.HeaderSize + packetPayloadBytes];
                byte[] silencePacket = new byte[Protocol.HeaderSize];

                var idleSw = Stopwatch.StartNew();
                var lastSilenceSent = Stopwatch.StartNew();
                var lastDefaultCheck = Stopwatch.StartNew();

                while (_running)
                {
                    if (followDefault && lastDefaultCheck.ElapsedMilliseconds >= 1000)
                    {
                        lastDefaultCheck.Restart();
                        string curDef = AudioDevices.GetDefaultRenderDeviceId(enumerator);
                        if (!string.IsNullOrEmpty(curDef) && !string.IsNullOrEmpty(openDeviceId) &&
                            !string.Equals(curDef, openDeviceId, StringComparison.OrdinalIgnoreCase))
                        {
                            return true;
                        }
                    }

                    uint nextPacketFrames;
                    hr = captureClient.GetNextPacketSize(out nextPacketFrames);
                    if (hr == WasapiInterop.AUDCLNT_E_DEVICE_INVALIDATED)
                    {
                        return true;
                    }
                    if (hr != WasapiInterop.S_OK)
                    {
                        Thread.Sleep(5);
                        continue;
                    }

                    if (nextPacketFrames == 0)
                    {
                        // Decay VU meters smoothly when no audio packets arrive
                        _peakL *= 0.85f;
                        _peakR *= 0.85f;
                        if (idleSw.ElapsedMilliseconds > 250)
                        {
                            _audioActive = false;
                            if (lastSilenceSent.ElapsedMilliseconds >= 150)
                            {
                                lastSilenceSent.Restart();
                                Protocol.WriteHeader(
                                    silencePacket,
                                    Protocol.PacketSilence,
                                    (byte)_channels,
                                    16,
                                    sequence++,
                                    (uint)_sampleRate);
                                DispatchPacket(silencePacket, Protocol.HeaderSize);
                            }
                        }
                        Thread.Sleep(2);
                        continue;
                    }

                    while (nextPacketFrames > 0 && _running)
                    {
                        IntPtr dataPtr;
                        uint framesAvailable;
                        uint flags;
                        ulong devPos, qpcPos;

                        hr = captureClient.GetBuffer(out dataPtr, out framesAvailable, out flags, out devPos, out qpcPos);
                        if (hr == WasapiInterop.AUDCLNT_E_DEVICE_INVALIDATED)
                        {
                            return true;
                        }
                        if (hr != WasapiInterop.S_OK)
                        {
                            break;
                        }

                        bool isSilent = (flags & WasapiInterop.AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                        float pL = 0f, pR = 0f;

                        try
                        {
                            // Ensure accumBuf has space
                            int neededFrames = accumFrames + (int)framesAvailable + 256;
                            if (accumBuf.Length < neededFrames * _channels)
                            {
                                var bigger = new short[neededFrames * _channels * 2];
                                Array.Copy(accumBuf, 0, bigger, 0, accumFrames * _channels);
                                accumBuf = bigger;
                            }

                            int written = resampler.Convert(
                                dataPtr,
                                (int)framesAvailable,
                                isSilent,
                                accumBuf,
                                accumFrames,
                                out pL,
                                out pR);

                            accumFrames += written;
                        }
                        finally
                        {
                            captureClient.ReleaseBuffer(framesAvailable);
                        }

                        if (!isSilent && (pL > 0.0005f || pR > 0.0005f))
                        {
                            idleSw.Restart();
                            _audioActive = true;
                            _peakL = pL;
                            _peakR = pR;
                        }
                        else
                        {
                            _peakL *= 0.8f;
                            _peakR *= 0.8f;
                        }

                        // Flush complete 5 ms packets
                        int readFrameOffset = 0;
                        while (accumFrames - readFrameOffset >= packetFrames)
                        {
                            Protocol.WriteHeader(
                                udpPacket,
                                Protocol.PacketAudioPcm16,
                                (byte)_channels,
                                16,
                                sequence++,
                                (uint)_sampleRate);

                            Buffer.BlockCopy(
                                accumBuf,
                                readFrameOffset * _channels * 2,
                                udpPacket,
                                Protocol.HeaderSize,
                                packetPayloadBytes);

                            DispatchPacket(udpPacket, Protocol.HeaderSize + packetPayloadBytes);
                            readFrameOffset += packetFrames;
                        }

                        // Shift remaining partial frames to front
                        int remaining = accumFrames - readFrameOffset;
                        if (remaining > 0 && readFrameOffset > 0)
                        {
                            Buffer.BlockCopy(
                                accumBuf,
                                readFrameOffset * _channels * 2,
                                accumBuf,
                                0,
                                remaining * _channels * 2);
                        }
                        accumFrames = remaining;

                        hr = captureClient.GetNextPacketSize(out nextPacketFrames);
                        if (hr == WasapiInterop.AUDCLNT_E_DEVICE_INVALIDATED)
                        {
                            return true;
                        }
                        if (hr != WasapiInterop.S_OK) break;
                    }
                }
            }
            finally
            {
                if (audioClient != null)
                {
                    try { audioClient.Stop(); } catch { }
                }
                if (mixFormatPtr != IntPtr.Zero) Marshal.FreeCoTaskMem(mixFormatPtr);
                if (captureClient != null) Marshal.ReleaseComObject(captureClient);
                if (audioClient != null) Marshal.ReleaseComObject(audioClient);
                if (device != null) Marshal.ReleaseComObject(device);
                if (enumerator != null) Marshal.ReleaseComObject(enumerator);
            }

            return false;
        }

        private void DispatchPacket(byte[] packet, int length)
        {
            Socket sock = _udpSocket;
            if (sock == null) return;

            if (_useMulticast)
            {
                try
                {
                    sock.SendTo(packet, 0, length, SocketFlags.None, _multicastEndPoint);
                    Interlocked.Increment(ref _packetsSent);
                    Interlocked.Add(ref _bytesSentWindow, length);
                }
                catch
                {
                }
                return;
            }

            // Unicast fan-out to all subscribed receivers
            IPEndPoint[] targets = null;
            lock (_clientsLock)
            {
                if (_clients.Count == 0) return;
                targets = new IPEndPoint[_clients.Count];
                int idx = 0;
                foreach (var kv in _clients)
                {
                    targets[idx++] = kv.Value.EndPoint;
                }
            }

            for (int i = 0; i < targets.Length; i++)
            {
                try
                {
                    sock.SendTo(packet, 0, length, SocketFlags.None, targets[i]);
                    Interlocked.Increment(ref _packetsSent);
                    Interlocked.Add(ref _bytesSentWindow, length);
                }
                catch
                {
                }
            }
        }

        public void Dispose()
        {
            Stop();
        }
    }
}
