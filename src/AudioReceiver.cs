using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading;

namespace LANsound
{
    internal sealed class LanDiscoveryListener : IDisposable
    {
        private readonly object _lock = new object();
        private readonly Dictionary<string, DiscoveredSender> _senders = new Dictionary<string, DiscoveredSender>();
        private volatile bool _running;
        private Socket _socket;
        private Thread _thread;

        public void Start()
        {
            if (_running) return;
            _running = true;

            try
            {
                _socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                Protocol.DisableUdpConnReset(_socket);
                _socket.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                _socket.ReceiveTimeout = 500;
                _socket.Bind(new IPEndPoint(IPAddress.Any, Protocol.DiscoveryPort));

                // Also join discovery multicast group on all active LAN interfaces
                IPAddress mcIp = IPAddress.Parse(Protocol.DiscoveryMulticastGroup);
                TryJoinMulticastAllInterfaces(_socket, mcIp);
            }
            catch
            {
                _running = false;
                try { if (_socket != null) _socket.Close(); } catch { }
                _socket = null;
                return;
            }

            _thread = new Thread(ListenLoop);
            _thread.IsBackground = true;
            _thread.Name = "LANsound-Discovery";
            _thread.Start();
        }

        public static void TryJoinMulticastAllInterfaces(Socket socket, IPAddress group)
        {
            bool joinedAny = false;
            try
            {
                NetworkInterface[] nics = NetworkInterface.GetAllNetworkInterfaces();
                for (int i = 0; i < nics.Length; i++)
                {
                    if (nics[i].OperationalStatus != OperationalStatus.Up) continue;
                    foreach (UnicastIPAddressInformation addr in nics[i].GetIPProperties().UnicastAddresses)
                    {
                        if (addr.Address.AddressFamily == AddressFamily.InterNetwork)
                        {
                            try
                            {
                                socket.SetSocketOption(
                                    SocketOptionLevel.IP,
                                    SocketOptionName.AddMembership,
                                    new MulticastOption(group, addr.Address));
                                joinedAny = true;
                            }
                            catch
                            {
                            }
                        }
                    }
                }
            }
            catch
            {
            }

            if (!joinedAny)
            {
                try
                {
                    socket.SetSocketOption(
                        SocketOptionLevel.IP,
                        SocketOptionName.AddMembership,
                        new MulticastOption(group, IPAddress.Any));
                }
                catch
                {
                }
            }
        }

        public List<DiscoveredSender> GetSenders()
        {
            DateTime now = DateTime.UtcNow;
            var list = new List<DiscoveredSender>();
            lock (_lock)
            {
                var expired = new List<string>();
                foreach (var kv in _senders)
                {
                    if ((now - kv.Value.LastSeenUtc).TotalSeconds > 5.0)
                    {
                        expired.Add(kv.Key);
                    }
                    else
                    {
                        list.Add(kv.Value);
                    }
                }
                for (int i = 0; i < expired.Count; i++)
                {
                    _senders.Remove(expired[i]);
                }
            }
            return list;
        }

        private void ListenLoop()
        {
            byte[] buf = new byte[1024];
            while (_running)
            {
                Socket s = _socket;
                if (s == null) break;
                try
                {
                    EndPoint remote = new IPEndPoint(IPAddress.Any, 0);
                    int n = s.ReceiveFrom(buf, ref remote);
                    var ipEp = remote as IPEndPoint;
                    if (n > 0 && ipEp != null)
                    {
                        DiscoveredSender sender;
                        if (Protocol.TryParseDiscoveryBeacon(buf, n, ipEp.Address, out sender))
                        {
                            lock (_lock)
                            {
                                _senders[sender.Key] = sender;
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

        public void Stop()
        {
            _running = false;
            try { if (_socket != null) _socket.Close(); } catch { }
            _socket = null;
            if (_thread != null && _thread.IsAlive)
            {
                _thread.Join(800);
            }
            _thread = null;
        }

        public void Dispose()
        {
            Stop();
        }
    }

    internal sealed class ReceiverStats
    {
        public bool IsRunning { get; set; }
        public bool IsReceivingAudio { get; set; }
        public string StatusText { get; set; }
        public string ActiveDeviceName { get; set; }
        public float PeakL { get; set; }
        public float PeakR { get; set; }
        public double BufferMs { get; set; }
        public double BitrateKbps { get; set; }
        public double PacketLossPercent { get; set; }
        public long PacketsReceived { get; set; }
        public long PacketsLost { get; set; }
        public int StreamSampleRate { get; set; }
        public int StreamChannels { get; set; }
    }

    /// <summary>
    /// Ring buffer storing stereo float32 frames (normalized -1..+1) with smooth fractional reading
    /// for inaudible PLL clock-drift compensation between LAN sender and receiver audio clocks.
    /// </summary>
    internal sealed class AudioJitterBuffer
    {
        private readonly object _lock = new object();
        private readonly float[] _ringL;
        private readonly float[] _ringR;
        private readonly int _capacity;

        private long _writePos;
        private double _readPos;
        private bool _primed;
        private int _targetFrames;

        public AudioJitterBuffer(int capacityFrames, int targetFrames)
        {
            _capacity = capacityFrames;
            _ringL = new float[capacityFrames];
            _ringR = new float[capacityFrames];
            _targetFrames = targetFrames;
            Reset();
        }

        public void SetTargetFrames(int targetFrames)
        {
            lock (_lock)
            {
                _targetFrames = Math.Max(240, Math.Min(_capacity / 2, targetFrames));
            }
        }

        public void Reset()
        {
            lock (_lock)
            {
                _writePos = 0;
                _readPos = 0.0;
                _primed = false;
                Array.Clear(_ringL, 0, _capacity);
                Array.Clear(_ringR, 0, _capacity);
            }
        }

        public double BufferedFrames
        {
            get
            {
                lock (_lock)
                {
                    if (!_primed) return 0;
                    double avail = _writePos - _readPos;
                    return avail > 0 ? avail : 0;
                }
            }
        }

        public void PushPcm16(byte[] packet, int byteOffset, int frameCount, int channels)
        {
            if (frameCount <= 0) return;

            lock (_lock)
            {
                // Prevent extreme latency build-up (hard cap at 3x target + 40ms)
                double avail = _writePos - _readPos;
                int maxAllowed = Math.Min(_capacity - frameCount - 64, _targetFrames * 3 + 1920);
                if (avail > maxAllowed)
                {
                    _readPos = _writePos - _targetFrames;
                }

                int idx = byteOffset;
                for (int i = 0; i < frameCount; i++)
                {
                    int slot = (int)(_writePos % _capacity);
                    short sL = (short)(packet[idx] | (packet[idx + 1] << 8));
                    idx += 2;
                    float fL = sL / 32768f;
                    float fR;
                    if (channels == 2)
                    {
                        short sR = (short)(packet[idx] | (packet[idx + 1] << 8));
                        idx += 2;
                        fR = sR / 32768f;
                    }
                    else
                    {
                        fR = fL;
                    }

                    _ringL[slot] = fL;
                    _ringR[slot] = fR;
                    _writePos++;
                }

                if (!_primed && (_writePos - _readPos) >= _targetFrames)
                {
                    _primed = true;
                }
            }
        }

        public void PushSilence(int frameCount)
        {
            if (frameCount <= 0) return;
            lock (_lock)
            {
                for (int i = 0; i < frameCount; i++)
                {
                    int slot = (int)(_writePos % _capacity);
                    _ringL[slot] = 0f;
                    _ringR[slot] = 0f;
                    _writePos++;
                }
            }
        }

        /// <summary>
        /// Reads frames for playback at baseStep = streamRate / deviceRate with smooth PLL drift adjustment.
        /// Returns true if audio was read (false if underrun / waiting to prime).
        /// </summary>
        public bool ReadResampled(
            float[] outL,
            float[] outR,
            int outFrames,
            double baseStep,
            float gain,
            out float peakL,
            out float peakR,
            out double currentBufferedFrames)
        {
            peakL = 0f;
            peakR = 0f;

            lock (_lock)
            {
                double avail = _writePos - _readPos;
                currentBufferedFrames = avail > 0 ? avail : 0;

                if (!_primed || avail < (outFrames * baseStep + 4))
                {
                    _primed = false;
                    // Re-sync read position near write position so we re-prime cleanly
                    if (avail < 0) _readPos = _writePos;
                    Array.Clear(outL, 0, outFrames);
                    Array.Clear(outR, 0, outFrames);
                    return false;
                }

                // Gentle proportional clock-drift correction (max +/-0.15% pitch shift -> completely inaudible!)
                double errorFrames = avail - _targetFrames;
                double driftAdjust = errorFrames * 0.0000015;
                if (driftAdjust > 0.0015) driftAdjust = 0.0015;
                if (driftAdjust < -0.0015) driftAdjust = -0.0015;
                double step = baseStep * (1.0 + driftAdjust);

                for (int i = 0; i < outFrames; i++)
                {
                    long i0 = (long)Math.Floor(_readPos);
                    float frac = (float)(_readPos - i0);
                    int s0 = (int)(i0 % _capacity);
                    int s1 = (s0 + 1) % _capacity;

                    float l = (_ringL[s0] + (_ringL[s1] - _ringL[s0]) * frac) * gain;
                    float r = (_ringR[s0] + (_ringR[s1] - _ringR[s0]) * frac) * gain;

                    if (l > 1f) l = 1f; else if (l < -1f) l = -1f;
                    if (r > 1f) r = 1f; else if (r < -1f) r = -1f;

                    outL[i] = l;
                    outR[i] = r;

                    float al = l < 0f ? -l : l;
                    float ar = r < 0f ? -r : r;
                    if (al > peakL) peakL = al;
                    if (ar > peakR) peakR = ar;

                    _readPos += step;
                }

                currentBufferedFrames = Math.Max(0, _writePos - _readPos);
                return true;
            }
        }
    }

    internal sealed class AudioReceiver : IDisposable
    {
        private volatile bool _running;
        private Thread _networkThread;
        private Thread _playbackThread;
        private Socket _udpSocket;

        private string _deviceId;
        private string _targetIp;
        private int _audioPort;
        private bool _useMulticast;
        private string _multicastGroup;
        private int _latencyMs;

        private volatile float _volumeGain = 1.0f;
        private volatile bool _muted;

        private volatile int _streamSampleRate = 48000;
        private volatile int _streamChannels = 2;
        private volatile float _peakL;
        private volatile float _peakR;
        private volatile bool _receivingAudio;
        private volatile string _statusText = "Desconectado";
        private volatile string _activeDeviceName = "";

        private long _packetsReceived;
        private long _packetsLost;
        private long _bytesReceivedWindow;
        private double _bitrateKbps;
        private double _bufferMs;
        private Stopwatch _bitrateSw = new Stopwatch();
        private DateTime _lastPacketUtc = DateTime.MinValue;

        private AudioJitterBuffer _jitter;

        public bool IsRunning { get { return _running; } }

        public event Action<string> ErrorOccurred;

        public void SetVolume(int volumePercent, bool muted)
        {
            _muted = muted;
            _volumeGain = Math.Max(0f, Math.Min(1.5f, volumePercent / 100f));
        }

        public void SetLatencyMs(int latencyMs)
        {
            _latencyMs = Math.Max(10, Math.Min(250, latencyMs));
            var jb = _jitter;
            if (jb != null)
            {
                jb.SetTargetFrames((_streamSampleRate * _latencyMs) / 1000);
            }
        }

        public void Start(
            string deviceId,
            string targetIp,
            int audioPort,
            bool useMulticast,
            string multicastGroup,
            int latencyMs,
            int volumePercent,
            bool muted)
        {
            if (_running) return;

            _deviceId = deviceId;
            _targetIp = (targetIp ?? "").Trim();
            _audioPort = audioPort;
            _useMulticast = useMulticast;
            _multicastGroup = string.IsNullOrEmpty(multicastGroup) ? Protocol.DefaultMulticastGroup : multicastGroup;
            _latencyMs = Math.Max(10, Math.Min(250, latencyMs));
            SetVolume(volumePercent, muted);

            if (!_useMulticast)
            {
                IPAddress parsed;
                if (!IPAddress.TryParse(_targetIp, out parsed))
                {
                    try
                    {
                        var addrs = Dns.GetHostAddresses(_targetIp);
                        IPAddress v4 = null;
                        for (int i = 0; i < addrs.Length; i++)
                        {
                            if (addrs[i].AddressFamily == AddressFamily.InterNetwork) { v4 = addrs[i]; break; }
                        }
                        if (v4 == null) throw new InvalidOperationException("No se pudo resolver la direcci\u00f3n IP del emisor.");
                        _targetIp = v4.ToString();
                    }
                    catch (Exception ex)
                    {
                        throw new InvalidOperationException("Direcci\u00f3n IP o nombre de equipo inv\u00e1lido: " + ex.Message, ex);
                    }
                }
            }

            _streamSampleRate = 48000;
            _streamChannels = 2;
            _jitter = new AudioJitterBuffer(48000, (48000 * _latencyMs) / 1000);
            _packetsReceived = 0;
            _packetsLost = 0;
            _bytesReceivedWindow = 0;
            _bitrateKbps = 0;
            _bufferMs = 0;
            _peakL = 0;
            _peakR = 0;
            _receivingAudio = false;
            _lastPacketUtc = DateTime.MinValue;
            _bitrateSw.Restart();

            try
            {
                _udpSocket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                Protocol.DisableUdpConnReset(_udpSocket);
                _udpSocket.ReceiveBufferSize = 512 * 1024;
                _udpSocket.ReceiveTimeout = 250;

                if (_useMulticast)
                {
                    _udpSocket.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                    _udpSocket.Bind(new IPEndPoint(IPAddress.Any, _audioPort));
                    LanDiscoveryListener.TryJoinMulticastAllInterfaces(_udpSocket, IPAddress.Parse(_multicastGroup));
                }
                else
                {
                    _udpSocket.Bind(new IPEndPoint(IPAddress.Any, 0));
                }
            }
            catch (Exception ex)
            {
                try { if (_udpSocket != null) _udpSocket.Close(); } catch { }
                _udpSocket = null;
                throw new InvalidOperationException("No se pudo abrir el socket UDP de recepci\u00f3n: " + ex.Message, ex);
            }

            _running = true;
            _statusText = _useMulticast
                ? string.Format("Escuchando Multicast {0}:{1}...", _multicastGroup, _audioPort)
                : string.Format("Conectando con {0}:{1}...", _targetIp, _audioPort);

            _networkThread = new Thread(NetworkReceiveLoop);
            _networkThread.IsBackground = true;
            _networkThread.Name = "LANsound-ReceiverNet";
            _networkThread.Priority = ThreadPriority.AboveNormal;
            _networkThread.Start();

            _playbackThread = new Thread(PlaybackLoop);
            _playbackThread.IsBackground = true;
            _playbackThread.Name = "LANsound-WasapiRender";
            _playbackThread.Priority = ThreadPriority.Highest;
            _playbackThread.Start();
        }

        public void Stop()
        {
            if (!_running) return;

            // Politely tell unicast sender we're disconnecting
            if (!_useMulticast && _udpSocket != null && !string.IsNullOrEmpty(_targetIp))
            {
                try
                {
                    byte[] bye = Protocol.BuildControlPacket(Protocol.PacketClientBye, Environment.MachineName);
                    _udpSocket.SendTo(bye, new IPEndPoint(IPAddress.Parse(_targetIp), _audioPort));
                }
                catch
                {
                }
            }

            _running = false;
            try { if (_udpSocket != null) _udpSocket.Close(); } catch { }
            _udpSocket = null;

            if (_networkThread != null && _networkThread.IsAlive) _networkThread.Join(1000);
            if (_playbackThread != null && _playbackThread.IsAlive) _playbackThread.Join(1500);

            _networkThread = null;
            _playbackThread = null;
            _peakL = 0;
            _peakR = 0;
            _receivingAudio = false;
            _bitrateKbps = 0;
            _bufferMs = 0;
            _statusText = "Desconectado";
        }

        public ReceiverStats GetStats()
        {
            double elapsed = _bitrateSw.Elapsed.TotalSeconds;
            if (elapsed >= 0.5)
            {
                long bytes = Interlocked.Exchange(ref _bytesReceivedWindow, 0);
                _bitrateKbps = (bytes * 8.0) / (elapsed * 1000.0);
                _bitrateSw.Restart();
            }

            long rx = Interlocked.Read(ref _packetsReceived);
            long lost = Interlocked.Read(ref _packetsLost);
            double lossPct = (rx + lost) > 0 ? (lost * 100.0) / (rx + lost) : 0.0;

            return new ReceiverStats
            {
                IsRunning = _running,
                IsReceivingAudio = _receivingAudio,
                StatusText = _statusText,
                ActiveDeviceName = _activeDeviceName,
                PeakL = _peakL,
                PeakR = _peakR,
                BufferMs = _bufferMs,
                BitrateKbps = _bitrateKbps,
                PacketLossPercent = lossPct,
                PacketsReceived = rx,
                PacketsLost = lost,
                StreamSampleRate = _streamSampleRate,
                StreamChannels = _streamChannels
            };
        }

        private void NetworkReceiveLoop()
        {
            byte[] rxBuf = new byte[4096];
            byte[] helloPkt = Protocol.BuildControlPacket(Protocol.PacketClientHello, Environment.MachineName);
            IPEndPoint senderEp = _useMulticast ? null : new IPEndPoint(IPAddress.Parse(_targetIp), _audioPort);

            DateTime lastHello = DateTime.MinValue;
            bool hasSeq = false;
            uint expectedSeq = 0;

            while (_running)
            {
                Socket sock = _udpSocket;
                if (sock == null) break;

                DateTime now = DateTime.UtcNow;
                if (!_useMulticast && (now - lastHello).TotalSeconds >= 2.0)
                {
                    lastHello = now;
                    try { sock.SendTo(helloPkt, senderEp); } catch { }
                }

                if (_lastPacketUtc != DateTime.MinValue && (now - _lastPacketUtc).TotalSeconds > 3.5)
                {
                    _receivingAudio = false;
                    _statusText = _useMulticast
                        ? string.Format("Esperando audio en Multicast {0}:{1}...", _multicastGroup, _audioPort)
                        : string.Format("Esperando respuesta de {0}:{1}...", _targetIp, _audioPort);
                }

                try
                {
                    EndPoint remote = new IPEndPoint(IPAddress.Any, 0);
                    int n = sock.ReceiveFrom(rxBuf, ref remote);
                    if (n < Protocol.HeaderSize) continue;

                    byte pktType, ch, bits;
                    uint seq, rate;
                    if (!Protocol.TryParseHeader(rxBuf, n, out pktType, out ch, out bits, out seq, out rate))
                    {
                        continue;
                    }

                    if (pktType == Protocol.PacketServerAck)
                    {
                        _lastPacketUtc = DateTime.UtcNow;
                        if (!_receivingAudio)
                        {
                            _statusText = string.Format("Conectado a {0}:{1} (en espera de audio)", _targetIp, _audioPort);
                        }
                        continue;
                    }

                    if (pktType == Protocol.PacketSilence)
                    {
                        _lastPacketUtc = DateTime.UtcNow;
                        _receivingAudio = false;
                        _statusText = _useMulticast
                            ? string.Format("Conectado Multicast {0} (silencio)", _multicastGroup)
                            : string.Format("Conectado a {0} (silencio)", _targetIp);
                        expectedSeq = seq + 1;
                        hasSeq = true;
                        continue;
                    }

                    if (pktType == Protocol.PacketAudioPcm16 && bits == 16 && (ch == 1 || ch == 2) && (rate == 48000 || rate == 24000))
                    {
                        int payloadBytes = n - Protocol.HeaderSize;
                        int bytesPerFrame = ch * 2;
                        if (payloadBytes <= 0 || (payloadBytes % bytesPerFrame) != 0) continue;

                        int frames = payloadBytes / bytesPerFrame;

                        if ((int)rate != _streamSampleRate || ch != _streamChannels)
                        {
                            _streamSampleRate = (int)rate;
                            _streamChannels = ch;
                            _jitter.SetTargetFrames((_streamSampleRate * _latencyMs) / 1000);
                            _jitter.Reset();
                            hasSeq = false;
                        }

                        if (hasSeq)
                        {
                            int diff = unchecked((int)(seq - expectedSeq));
                            if (diff < 0 && diff > -50)
                            {
                                // Late/duplicate packet: discard
                                continue;
                            }
                            if (diff > 0 && diff <= 20)
                            {
                                Interlocked.Add(ref _packetsLost, diff);
                                // Small gap concealment: insert brief silence for missing packets (capped)
                                if (diff <= 4)
                                {
                                    _jitter.PushSilence(frames * diff);
                                }
                            }
                        }

                        expectedSeq = seq + 1;
                        hasSeq = true;

                        _jitter.PushPcm16(rxBuf, Protocol.HeaderSize, frames, ch);

                        Interlocked.Increment(ref _packetsReceived);
                        Interlocked.Add(ref _bytesReceivedWindow, n);
                        _lastPacketUtc = DateTime.UtcNow;
                        _receivingAudio = true;
                        _statusText = _useMulticast
                            ? string.Format("Recibiendo Multicast ({0} kHz {1})", rate / 1000, ch == 2 ? "Est\u00e9reo" : "Mono")
                            : string.Format("Recibiendo de {0} ({1} kHz {2})", _targetIp, rate / 1000, ch == 2 ? "Est\u00e9reo" : "Mono");
                    }
                }
                catch (SocketException ex)
                {
                    if (ex.SocketErrorCode != SocketError.TimedOut && _running)
                    {
                        Thread.Sleep(25);
                    }
                }
                catch (ObjectDisposedException)
                {
                    break;
                }
                catch
                {
                    Thread.Sleep(25);
                }
            }
        }

        private void PlaybackLoop()
        {
            WasapiInterop.timeBeginPeriod(1);
            uint mmcssTaskIndex = 0;
            IntPtr mmcssHandle = WasapiInterop.AvSetMmThreadCharacteristics("Pro Audio", ref mmcssTaskIndex);

            try
            {
                while (_running)
                {
                    bool invalidated = false;
                    try
                    {
                        invalidated = RunWasapiRenderSession();
                    }
                    catch (Exception ex)
                    {
                        if (_running)
                        {
                            _statusText = "Error de reproducci\u00f3n: " + ex.Message;
                            var handler = ErrorOccurred;
                            if (handler != null) handler(ex.Message);
                            Thread.Sleep(1000);
                        }
                    }

                    if (invalidated && _running)
                    {
                        _statusText = "Cambio de dispositivo de salida, reconectando...";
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

        private unsafe bool RunWasapiRenderSession()
        {
            WasapiInterop.IMMDeviceEnumerator enumerator = null;
            WasapiInterop.IMMDevice device = null;
            WasapiInterop.IAudioClient audioClient = null;
            WasapiInterop.IAudioRenderClient renderClient = null;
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
                int devRate = (int)mixFmt.nSamplesPerSec;
                int devChannels = mixFmt.nChannels;
                int devBits = mixFmt.wBitsPerSample;

                // 30 ms WASAPI render buffer for low latency without glitches
                long hnsBufferDuration = 300000;
                hr = audioClient.Initialize(
                    WasapiInterop.AUDCLNT_SHAREMODE.AUDCLNT_SHAREMODE_SHARED,
                    0,
                    hnsBufferDuration,
                    0,
                    mixFormatPtr,
                    IntPtr.Zero);

                if (hr != WasapiInterop.S_OK)
                {
                    throw new InvalidOperationException(string.Format("IAudioClient.Initialize render fall\u00f3 (0x{0:X8})", hr));
                }

                uint bufferFrameCount;
                audioClient.GetBufferSize(out bufferFrameCount);

                Guid iidRender = WasapiInterop.IID_IAudioRenderClient;
                object renObj;
                hr = audioClient.GetService(ref iidRender, out renObj);
                if (hr != WasapiInterop.S_OK || renObj == null)
                {
                    throw new InvalidOperationException(string.Format("GetService IAudioRenderClient fall\u00f3 (0x{0:X8})", hr));
                }
                renderClient = (WasapiInterop.IAudioRenderClient)renObj;

                // Pre-fill silence before starting
                IntPtr initPtr;
                if (renderClient.GetBuffer(bufferFrameCount, out initPtr) == WasapiInterop.S_OK)
                {
                    renderClient.ReleaseBuffer(bufferFrameCount, WasapiInterop.AUDCLNT_BUFFERFLAGS_SILENT);
                }

                hr = audioClient.Start();
                if (hr != WasapiInterop.S_OK)
                {
                    throw new InvalidOperationException(string.Format("IAudioClient.Start render fall\u00f3 (0x{0:X8})", hr));
                }

                float[] outL = new float[bufferFrameCount + 64];
                float[] outR = new float[bufferFrameCount + 64];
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

                    uint paddingFrames;
                    hr = audioClient.GetCurrentPadding(out paddingFrames);
                    if (hr == WasapiInterop.AUDCLNT_E_DEVICE_INVALIDATED)
                    {
                        return true;
                    }
                    if (hr != WasapiInterop.S_OK)
                    {
                        Thread.Sleep(4);
                        continue;
                    }

                    uint framesAvailable = bufferFrameCount - paddingFrames;
                    if (framesAvailable < 64)
                    {
                        Thread.Sleep(2);
                        continue;
                    }

                    IntPtr dstPtr;
                    hr = renderClient.GetBuffer(framesAvailable, out dstPtr);
                    if (hr == WasapiInterop.AUDCLNT_E_DEVICE_INVALIDATED)
                    {
                        return true;
                    }
                    if (hr != WasapiInterop.S_OK)
                    {
                        Thread.Sleep(2);
                        continue;
                    }

                    int count = (int)framesAvailable;
                    double baseStep = (double)_streamSampleRate / (double)devRate;
                    float gain = _muted ? 0f : _volumeGain;
                    float pL, pR;
                    double bufferedFrames;

                    bool hasAudio = _jitter.ReadResampled(
                        outL, outR, count, baseStep, gain,
                        out pL, out pR, out bufferedFrames);

                    _bufferMs = (_streamSampleRate > 0) ? (bufferedFrames * 1000.0 / _streamSampleRate) : 0;

                    if (!hasAudio)
                    {
                        _peakL *= 0.8f;
                        _peakR *= 0.8f;
                        renderClient.ReleaseBuffer(framesAvailable, WasapiInterop.AUDCLNT_BUFFERFLAGS_SILENT);
                    }
                    else
                    {
                        _peakL = pL;
                        _peakR = pR;
                        WriteToWasapiBuffer((byte*)dstPtr.ToPointer(), outL, outR, count, devChannels, devBits, isFloat);
                        renderClient.ReleaseBuffer(framesAvailable, 0);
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
                if (renderClient != null) Marshal.ReleaseComObject(renderClient);
                if (audioClient != null) Marshal.ReleaseComObject(audioClient);
                if (device != null) Marshal.ReleaseComObject(device);
                if (enumerator != null) Marshal.ReleaseComObject(enumerator);
            }

            return false;
        }

        private static unsafe void WriteToWasapiBuffer(
            byte* dst,
            float[] srcL,
            float[] srcR,
            int frames,
            int channels,
            int bits,
            bool isFloat)
        {
            int bytesPerSample = bits / 8;
            int stride = channels * bytesPerSample;

            for (int f = 0; f < frames; f++)
            {
                byte* fp = dst + f * stride;
                float l = srcL[f];
                float r = srcR[f];

                if (isFloat && bits == 32)
                {
                    float* fdst = (float*)fp;
                    if (channels == 1)
                    {
                        fdst[0] = 0.5f * (l + r);
                    }
                    else
                    {
                        fdst[0] = l;
                        fdst[1] = r;
                        for (int c = 2; c < channels; c++) fdst[c] = 0f;
                    }
                }
                else if (bits == 16)
                {
                    short* sdst = (short*)fp;
                    if (channels == 1)
                    {
                        sdst[0] = AudioResampler.FloatToInt16(0.5f * (l + r));
                    }
                    else
                    {
                        sdst[0] = AudioResampler.FloatToInt16(l);
                        sdst[1] = AudioResampler.FloatToInt16(r);
                        for (int c = 2; c < channels; c++) sdst[c] = 0;
                    }
                }
                else if (bits == 32)
                {
                    int* idst = (int*)fp;
                    if (channels == 1)
                    {
                        idst[0] = (int)(0.5f * (l + r) * 2147483647.0f);
                    }
                    else
                    {
                        idst[0] = (int)(l * 2147483647.0f);
                        idst[1] = (int)(r * 2147483647.0f);
                        for (int c = 2; c < channels; c++) idst[c] = 0;
                    }
                }
            }
        }

        public void Dispose()
        {
            Stop();
        }
    }
}
