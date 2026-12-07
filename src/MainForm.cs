using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;

namespace LANsound
{
    internal sealed class VuMeterControl : Control
    {
        private float _levelL;
        private float _levelR;
        private float _peakHoldL;
        private float _peakHoldR;

        public VuMeterControl()
        {
            SetStyle(
                ControlStyles.AllPaintingInWmPaint |
                ControlStyles.UserPaint |
                ControlStyles.OptimizedDoubleBuffer |
                ControlStyles.ResizeRedraw,
                true);
            Height = 28;
            BackColor = Color.FromArgb(24, 24, 27);
        }

        public void SetLevels(float left, float right)
        {
            // Perceptual dB scaling for responsive visual meter
            float scaledL = ToPerceptual(left);
            float scaledR = ToPerceptual(right);

            _levelL = scaledL > _levelL ? scaledL : (_levelL * 0.78f + scaledL * 0.22f);
            _levelR = scaledR > _levelR ? scaledR : (_levelR * 0.78f + scaledR * 0.22f);

            if (_levelL >= _peakHoldL) _peakHoldL = _levelL; else _peakHoldL = Math.Max(0f, _peakHoldL - 0.015f);
            if (_levelR >= _peakHoldR) _peakHoldR = _levelR; else _peakHoldR = Math.Max(0f, _peakHoldR - 0.015f);

            Invalidate();
        }

        private static float ToPerceptual(float linear)
        {
            if (linear <= 0.0005f) return 0f;
            if (linear >= 1f) return 1f;
            double db = 20.0 * Math.Log10(linear); // -66..0 dB
            double norm = (db + 54.0) / 54.0;
            if (norm < 0.0) return 0f;
            if (norm > 1.0) return 1f;
            return (float)norm;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;

            using (var bg = new SolidBrush(Color.FromArgb(24, 24, 27)))
            {
                g.FillRectangle(bg, ClientRectangle);
            }

            int barHeight = Math.Max(6, (Height - 8) / 2);
            DrawChannel(g, 0, 2, Width, barHeight, _levelL, _peakHoldL, "L");
            DrawChannel(g, 0, 4 + barHeight, Width, barHeight, _levelR, _peakHoldR, "R");
        }

        private void DrawChannel(Graphics g, int x, int y, int w, int h, float level, float peak, string label)
        {
            int labelW = 16;
            using (var font = new Font("Segoe UI", 7.5f, FontStyle.Bold))
            using (var tb = new SolidBrush(Color.FromArgb(148, 163, 184)))
            {
                g.DrawString(label, font, tb, x, y - 1);
            }

            int bx = x + labelW;
            int bw = Math.Max(10, w - labelW - 2);
            var trackRect = new Rectangle(bx, y + 1, bw, h - 2);

            using (var trackBrush = new SolidBrush(Color.FromArgb(39, 39, 46)))
            {
                g.FillRectangle(trackBrush, trackRect);
            }

            int fillW = (int)(bw * level);
            if (fillW > 1)
            {
                var fillRect = new Rectangle(bx, y + 1, fillW, h - 2);
                using (var grad = new LinearGradientBrush(
                    new Rectangle(bx, y + 1, bw, h - 2),
                    Color.FromArgb(34, 197, 94),
                    Color.FromArgb(239, 68, 68),
                    LinearGradientMode.Horizontal))
                {
                    var blend = new ColorBlend(3);
                    blend.Colors = new Color[]
                    {
                        Color.FromArgb(34, 197, 94),
                        Color.FromArgb(234, 179, 8),
                        Color.FromArgb(239, 68, 68)
                    };
                    blend.Positions = new float[] { 0f, 0.75f, 1f };
                    grad.InterpolationColors = blend;
                    g.FillRectangle(grad, fillRect);
                }
            }

            if (peak > 0.02f)
            {
                int px = bx + Math.Min(bw - 2, (int)(bw * peak));
                using (var peakBrush = new SolidBrush(Color.FromArgb(244, 244, 245)))
                {
                    g.FillRectangle(peakBrush, px, y + 1, 2, h - 2);
                }
            }
        }
    }

    internal sealed class MainForm : Form
    {
        private static readonly Color ColBg = Color.FromArgb(24, 24, 27);
        private static readonly Color ColCard = Color.FromArgb(34, 34, 40);
        private static readonly Color ColBorder = Color.FromArgb(52, 52, 62);
        private static readonly Color ColInput = Color.FromArgb(26, 26, 32);
        private static readonly Color ColText = Color.FromArgb(244, 244, 245);
        private static readonly Color ColMuted = Color.FromArgb(161, 161, 170);
        private static readonly Color ColBlue = Color.FromArgb(59, 130, 246);
        private static readonly Color ColGreen = Color.FromArgb(34, 197, 94);
        private static readonly Color ColRed = Color.FromArgb(220, 38, 38);

        private readonly AppConfig _config;
        private readonly AudioSender _sender = new AudioSender();
        private readonly AudioReceiver _receiver = new AudioReceiver();
        private readonly LanDiscoveryListener _discovery = new LanDiscoveryListener();
        private readonly Timer _uiTimer;

        private bool _forceExit;
        private bool _isSenderMode = true;
        private bool _receiverMuted;

        // Icons & Tray
        private Icon _iconIdle;
        private Icon _iconSending;
        private Icon _iconReceiving;
        private NotifyIcon _trayIcon;
        private ToolStripMenuItem _trayToggleItem;
        private ToolStripMenuItem _trayMuteItem;
        private ToolStripMenuItem _trayStartupItem;

        // Header / Mode Switcher
        private Button _btnTabSender;
        private Button _btnTabReceiver;
        private Label _lblHeaderStatus;

        // Sender UI
        private Panel _pnlSender;
        private ComboBox _cmbSenderDevice;
        private TextBox _txtStreamName;
        private NumericUpDown _numSenderPort;
        private ComboBox _cmbDeliveryMode;
        private ComboBox _cmbQuality;
        private Button _btnSenderStartStop;
        private VuMeterControl _vuSender;
        private Label _lblSenderStats;
        private Label _lblLocalIps;
        private ListBox _lstClients;

        // Receiver UI
        private Panel _pnlReceiver;
        private ListBox _lstDiscovered;
        private TextBox _txtTargetIp;
        private NumericUpDown _numReceiverPort;
        private CheckBox _chkReceiverMulticast;
        private ComboBox _cmbReceiverDevice;
        private ComboBox _cmbLatency;
        private TrackBar _trkVolume;
        private Label _lblVolumeVal;
        private Button _btnMute;
        private Button _btnReceiverStartStop;
        private VuMeterControl _vuReceiver;
        private Label _lblReceiverStats;

        // Footer Windows Integration
        private CheckBox _chkStartup;
        private CheckBox _chkMinimizeTray;
        private Button _btnFirewall;

        private List<DiscoveredSender> _lastDiscovered = new List<DiscoveredSender>();

        public MainForm(AppConfig config, bool startMinimized, bool autoStart)
        {
            _config = config;
            _isSenderMode = (_config.Mode != "receiver");

            _iconIdle = TrayIconGenerator.CreateIcon(TrayState.Idle, 32);
            _iconSending = TrayIconGenerator.CreateIcon(TrayState.Sending, 32);
            _iconReceiving = TrayIconGenerator.CreateIcon(TrayState.Receiving, 32);

            InitializeWindow();
            InitializeTray();
            BuildLayout();
            LoadDevices();
            ApplyConfigToUi();
            SwitchMode(_isSenderMode, false);

            _sender.ErrorOccurred += OnAudioEngineError;
            _receiver.ErrorOccurred += OnAudioEngineError;

            _discovery.Start();

            _uiTimer = new Timer();
            _uiTimer.Interval = 50; // 20 fps smooth VU & telemetry
            _uiTimer.Tick += OnUiTimerTick;
            _uiTimer.Start();

            bool shouldAutoStart = autoStart || _config.AutoStartStream;
            if (startMinimized)
            {
                Opacity = 0;
                ShowInTaskbar = false;
                WindowState = FormWindowState.Minimized;
            }

            Load += delegate
            {
                if (startMinimized)
                {
                    BeginInvoke((Action)delegate
                    {
                        Hide();
                        Opacity = 1;
                    });
                }

                if (shouldAutoStart)
                {
                    BeginInvoke((Action)delegate
                    {
                        if (_isSenderMode) ToggleSender();
                        else if (!string.IsNullOrEmpty(_txtTargetIp.Text.Trim()) || _chkReceiverMulticast.Checked) ToggleReceiver();
                    });
                }
            };
        }

        private void InitializeWindow()
        {
            Text = "LANsound \u2014 Audio por Red Local";
            Icon = _iconIdle;
            ClientSize = new Size(520, 620);
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = ColBg;
            ForeColor = ColText;
            Font = new Font("Segoe UI", 9.25f, FontStyle.Regular);
            DoubleBuffered = true;
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            WasapiInterop.EnableDarkTitleBar(Handle);
        }

        private void InitializeTray()
        {
            var menu = new ContextMenuStrip();
            menu.ShowImageMargin = false;

            var openItem = new ToolStripMenuItem("Abrir LANsound");
            openItem.Font = new Font(menu.Font, FontStyle.Bold);
            openItem.Click += delegate { RestoreFromTray(); };

            _trayToggleItem = new ToolStripMenuItem("Iniciar transmisi\u00f3n");
            _trayToggleItem.Click += delegate
            {
                if (_isSenderMode) ToggleSender(); else ToggleReceiver();
            };

            _trayMuteItem = new ToolStripMenuItem("Silenciar receptor");
            _trayMuteItem.Click += delegate { ToggleMute(); };

            _trayStartupItem = new ToolStripMenuItem("Iniciar con Windows");
            _trayStartupItem.CheckOnClick = true;
            _trayStartupItem.Checked = WindowsIntegration.IsStartupEnabled();
            _trayStartupItem.Click += delegate
            {
                _chkStartup.Checked = _trayStartupItem.Checked;
            };

            var exitItem = new ToolStripMenuItem("Salir");
            exitItem.Click += delegate
            {
                _forceExit = true;
                Close();
            };

            menu.Items.Add(openItem);
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add(_trayToggleItem);
            menu.Items.Add(_trayMuteItem);
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add(_trayStartupItem);
            menu.Items.Add(exitItem);

            _trayIcon = new NotifyIcon();
            _trayIcon.Icon = _iconIdle;
            _trayIcon.Text = "LANsound - Inactivo";
            _trayIcon.ContextMenuStrip = menu;
            _trayIcon.Visible = true;
            _trayIcon.DoubleClick += delegate { RestoreFromTray(); };
        }

        private void BuildLayout()
        {
            // Header
            var lblTitle = new Label
            {
                Text = "LANsound",
                Font = new Font("Segoe UI", 16f, FontStyle.Bold),
                ForeColor = ColText,
                Location = new Point(18, 12),
                AutoSize = true
            };
            Controls.Add(lblTitle);

            var lblSub = new Label
            {
                Text = "Audio en tiempo real por LAN (WASAPI)",
                Font = new Font("Segoe UI", 8.5f),
                ForeColor = ColMuted,
                Location = new Point(20, 41),
                AutoSize = true
            };
            Controls.Add(lblSub);

            _lblHeaderStatus = new Label
            {
                Text = "\u25cf Inactivo",
                Font = new Font("Segoe UI", 9f, FontStyle.Bold),
                ForeColor = ColMuted,
                Location = new Point(300, 22),
                Size = new Size(202, 22),
                TextAlign = ContentAlignment.MiddleRight
            };
            Controls.Add(_lblHeaderStatus);

            // Segmented Mode Tabs
            var tabBox = CreateCard(18, 66, 484, 42);
            Controls.Add(tabBox);

            _btnTabSender = CreateFlatButton("Transmitir (Emisor)", 4, 4, 236, 32, ColBlue);
            _btnTabSender.Click += delegate { SwitchMode(true, true); };
            tabBox.Controls.Add(_btnTabSender);

            _btnTabReceiver = CreateFlatButton("Recibir (Receptor)", 242, 4, 236, 32, ColCard);
            _btnTabReceiver.Click += delegate { SwitchMode(false, true); };
            tabBox.Controls.Add(_btnTabReceiver);

            // Content panels
            _pnlSender = new Panel { Location = new Point(18, 116), Size = new Size(484, 444), BackColor = ColBg };
            _pnlReceiver = new Panel { Location = new Point(18, 116), Size = new Size(484, 444), BackColor = ColBg, Visible = false };
            Controls.Add(_pnlSender);
            Controls.Add(_pnlReceiver);

            BuildSenderPanel();
            BuildReceiverPanel();

            // Footer Windows Integration
            var footer = CreateCard(18, 568, 484, 40);
            Controls.Add(footer);

            _chkStartup = new CheckBox
            {
                Text = "Iniciar con Windows",
                ForeColor = ColText,
                Location = new Point(10, 10),
                AutoSize = true,
                Checked = WindowsIntegration.IsStartupEnabled()
            };
            _chkStartup.CheckedChanged += delegate
            {
                _config.AutoStartStream = _chkStartup.Checked;
                _config.Save();
                WindowsIntegration.SetStartupEnabled(_chkStartup.Checked, true);
                if (_trayStartupItem != null) _trayStartupItem.Checked = _chkStartup.Checked;
            };
            footer.Controls.Add(_chkStartup);

            _chkMinimizeTray = new CheckBox
            {
                Text = "Ocultar en bandeja",
                ForeColor = ColText,
                Location = new Point(172, 10),
                AutoSize = true,
                Checked = _config.MinimizeToTray
            };
            _chkMinimizeTray.CheckedChanged += delegate
            {
                _config.MinimizeToTray = _chkMinimizeTray.Checked;
                _config.Save();
            };
            footer.Controls.Add(_chkMinimizeTray);

            _btnFirewall = CreateFlatButton("Firewall LAN", 364, 6, 110, 26, Color.FromArgb(46, 46, 56));
            _btnFirewall.Font = new Font("Segoe UI", 8.5f, FontStyle.Bold);
            _btnFirewall.Click += OnConfigureFirewallClick;
            footer.Controls.Add(_btnFirewall);
        }

        private void BuildSenderPanel()
        {
            // Card 1: Audio & Network Settings
            var card1 = CreateCard(0, 0, 484, 188);
            _pnlSender.Controls.Add(card1);

            card1.Controls.Add(CreateFieldLabel("Dispositivo de audio a capturar (Loopback):", 12, 10));
            _cmbSenderDevice = CreateDarkCombo(12, 30, 422);
            card1.Controls.Add(_cmbSenderDevice);

            var btnRef = CreateFlatButton("\u21bb", 440, 29, 32, 26, Color.FromArgb(46, 46, 56));
            btnRef.Click += delegate { LoadDevices(); };
            card1.Controls.Add(btnRef);

            card1.Controls.Add(CreateFieldLabel("Nombre visible en LAN:", 12, 66));
            _txtStreamName = CreateDarkTextBox(12, 86, 286);
            card1.Controls.Add(_txtStreamName);

            card1.Controls.Add(CreateFieldLabel("Puerto UDP:", 310, 66));
            _numSenderPort = CreateDarkNumeric(310, 86, 162, 1024, 65535, Protocol.DefaultAudioPort);
            card1.Controls.Add(_numSenderPort);

            card1.Controls.Add(CreateFieldLabel("Modo de env\u00edo:", 12, 122));
            _cmbDeliveryMode = CreateDarkCombo(12, 142, 224);
            _cmbDeliveryMode.Items.Add("Unicast (Recomendado Wi-Fi/LAN)");
            _cmbDeliveryMode.Items.Add("Multicast (239.255.77.77)");
            _cmbDeliveryMode.SelectedIndex = 0;
            card1.Controls.Add(_cmbDeliveryMode);

            card1.Controls.Add(CreateFieldLabel("Calidad de audio:", 248, 122));
            _cmbQuality = CreateDarkCombo(248, 142, 224);
            _cmbQuality.Items.Add("Estudio 48 kHz Est\u00e9reo (1.5 Mbps)");
            _cmbQuality.Items.Add("Compacto 48 kHz Mono (768 kbps)");
            _cmbQuality.Items.Add("Ligero 24 kHz Est\u00e9reo (768 kbps)");
            _cmbQuality.SelectedIndex = 0;
            card1.Controls.Add(_cmbQuality);

            // Start / Stop Button
            _btnSenderStartStop = CreateFlatButton("Iniciar transmisi\u00f3n", 0, 198, 484, 42, ColGreen);
            _btnSenderStartStop.Font = new Font("Segoe UI", 10.5f, FontStyle.Bold);
            _btnSenderStartStop.Click += delegate { ToggleSender(); };
            _pnlSender.Controls.Add(_btnSenderStartStop);

            // Card 2: VU Meter & Stats
            var card2 = CreateCard(0, 250, 484, 72);
            _pnlSender.Controls.Add(card2);

            _vuSender = new VuMeterControl { Location = new Point(12, 10), Size = new Size(460, 28) };
            card2.Controls.Add(_vuSender);

            _lblSenderStats = new Label
            {
                Text = "Listo para transmitir el audio de este PC.",
                ForeColor = ColMuted,
                Font = new Font("Segoe UI", 8.5f),
                Location = new Point(12, 44),
                Size = new Size(460, 20)
            };
            card2.Controls.Add(_lblSenderStats);

            // Card 3: Local IP & Connected Clients
            var card3 = CreateCard(0, 330, 484, 114);
            _pnlSender.Controls.Add(card3);

            var ips = WindowsIntegration.GetLocalLanIPv4Addresses();
            string ipText = ips.Count > 0 ? string.Join("  |  ", ips.ToArray()) : "Sin red LAN detectada";

            _lblLocalIps = new Label
            {
                Text = "Tu IP LAN: " + ipText,
                ForeColor = Color.FromArgb(147, 197, 253),
                Font = new Font("Segoe UI", 8.75f, FontStyle.Bold),
                Location = new Point(12, 8),
                Size = new Size(375, 20)
            };
            card3.Controls.Add(_lblLocalIps);

            var btnCopyIp = CreateFlatButton("Copiar IP", 396, 6, 76, 22, Color.FromArgb(46, 46, 56));
            btnCopyIp.Font = new Font("Segoe UI", 8f);
            btnCopyIp.Click += delegate
            {
                var curIps = WindowsIntegration.GetLocalLanIPv4Addresses();
                if (curIps.Count > 0)
                {
                    try { Clipboard.SetText(curIps[0]); } catch { }
                    _lblSenderStats.Text = "IP copiada al portapapeles: " + curIps[0];
                }
            };
            card3.Controls.Add(btnCopyIp);

            card3.Controls.Add(CreateFieldLabel("Equipos conectados escuchando:", 12, 32));
            _lstClients = new ListBox
            {
                Location = new Point(12, 52),
                Size = new Size(460, 54),
                BackColor = ColInput,
                ForeColor = ColText,
                BorderStyle = BorderStyle.FixedSingle,
                IntegralHeight = false
            };
            _lstClients.Items.Add("Ning\u00fan receptor conectado a\u00fan.");
            card3.Controls.Add(_lstClients);
        }

        private void BuildReceiverPanel()
        {
            // Card 1: Auto-discovered LAN senders
            var cardDisc = CreateCard(0, 0, 484, 108);
            _pnlReceiver.Controls.Add(cardDisc);

            cardDisc.Controls.Add(CreateFieldLabel("Emisores detectados autom\u00e1ticamente en la red LAN (doble clic para conectar):", 12, 8));
            _lstDiscovered = new ListBox
            {
                Location = new Point(12, 28),
                Size = new Size(460, 70),
                BackColor = ColInput,
                ForeColor = Color.FromArgb(147, 197, 253),
                BorderStyle = BorderStyle.FixedSingle,
                IntegralHeight = false
            };
            _lstDiscovered.SelectedIndexChanged += OnDiscoveredSelected;
            _lstDiscovered.DoubleClick += delegate
            {
                OnDiscoveredSelected(null, EventArgs.Empty);
                if (_receiver.IsRunning) _receiver.Stop();
                ToggleReceiver();
            };
            cardDisc.Controls.Add(_lstDiscovered);

            // Card 2: Connection & Audio Output Settings
            var cardConn = CreateCard(0, 116, 484, 152);
            _pnlReceiver.Controls.Add(cardConn);

            cardConn.Controls.Add(CreateFieldLabel("IP o nombre del PC emisor:", 12, 8));
            _txtTargetIp = CreateDarkTextBox(12, 28, 206);
            cardConn.Controls.Add(_txtTargetIp);

            cardConn.Controls.Add(CreateFieldLabel("Puerto:", 228, 8));
            _numReceiverPort = CreateDarkNumeric(228, 28, 94, 1024, 65535, Protocol.DefaultAudioPort);
            cardConn.Controls.Add(_numReceiverPort);

            _chkReceiverMulticast = new CheckBox
            {
                Text = "Multicast",
                ForeColor = ColText,
                Location = new Point(336, 30),
                AutoSize = true
            };
            _chkReceiverMulticast.CheckedChanged += delegate
            {
                _txtTargetIp.Enabled = !_chkReceiverMulticast.Checked;
            };
            cardConn.Controls.Add(_chkReceiverMulticast);

            cardConn.Controls.Add(CreateFieldLabel("Dispositivo de salida (altavoces / auriculares):", 12, 60));
            _cmbReceiverDevice = CreateDarkCombo(12, 80, 422);
            cardConn.Controls.Add(_cmbReceiverDevice);

            var btnRef = CreateFlatButton("\u21bb", 440, 79, 32, 26, Color.FromArgb(46, 46, 56));
            btnRef.Click += delegate { LoadDevices(); };
            cardConn.Controls.Add(btnRef);

            cardConn.Controls.Add(CreateFieldLabel("Buffer / Latencia:", 12, 114));
            _cmbLatency = CreateDarkCombo(126, 111, 186);
            _cmbLatency.Items.Add("Ultra baja (15 ms - Cable)");
            _cmbLatency.Items.Add("Baja (30 ms - Recomendado)");
            _cmbLatency.Items.Add("Equilibrada (60 ms)");
            _cmbLatency.Items.Add("Estable (120 ms - Wi-Fi lento)");
            _cmbLatency.SelectedIndex = 1;
            _cmbLatency.SelectedIndexChanged += delegate
            {
                _receiver.SetLatencyMs(GetSelectedLatencyMs());
            };
            cardConn.Controls.Add(_cmbLatency);

            _btnMute = CreateFlatButton("Silenciar", 326, 110, 146, 26, Color.FromArgb(46, 46, 56));
            _btnMute.Click += delegate { ToggleMute(); };
            cardConn.Controls.Add(_btnMute);

            // Connect / Disconnect Button
            _btnReceiverStartStop = CreateFlatButton("Conectar y escuchar", 0, 276, 484, 42, ColBlue);
            _btnReceiverStartStop.Font = new Font("Segoe UI", 10.5f, FontStyle.Bold);
            _btnReceiverStartStop.Click += delegate { ToggleReceiver(); };
            _pnlReceiver.Controls.Add(_btnReceiverStartStop);

            // Card 3: Volume, VU Meter & Telemetry
            var cardStats = CreateCard(0, 326, 484, 118);
            _pnlReceiver.Controls.Add(cardStats);

            cardStats.Controls.Add(CreateFieldLabel("Volumen local:", 12, 10));
            _trkVolume = new TrackBar
            {
                Location = new Point(108, 4),
                Size = new Size(310, 32),
                Minimum = 0,
                Maximum = 150,
                Value = 100,
                TickStyle = TickStyle.None,
                BackColor = ColCard
            };
            _trkVolume.ValueChanged += delegate
            {
                _lblVolumeVal.Text = _trkVolume.Value + "%";
                _receiver.SetVolume(_trkVolume.Value, _receiverMuted);
            };
            cardStats.Controls.Add(_trkVolume);

            _lblVolumeVal = new Label
            {
                Text = "100%",
                ForeColor = ColText,
                Font = new Font("Segoe UI", 9f, FontStyle.Bold),
                Location = new Point(422, 10),
                Size = new Size(50, 20),
                TextAlign = ContentAlignment.MiddleRight
            };
            cardStats.Controls.Add(_lblVolumeVal);

            _vuReceiver = new VuMeterControl { Location = new Point(12, 44), Size = new Size(460, 28) };
            cardStats.Controls.Add(_vuReceiver);

            _lblReceiverStats = new Label
            {
                Text = "Desconectado. Selecciona un emisor o escribe su IP.",
                ForeColor = ColMuted,
                Font = new Font("Segoe UI", 8.5f),
                Location = new Point(12, 82),
                Size = new Size(460, 28)
            };
            cardStats.Controls.Add(_lblReceiverStats);
        }

        private void LoadDevices()
        {
            string prevSendId = GetSelectedDeviceId(_cmbSenderDevice, _config.SenderDeviceId);
            string prevRecvId = GetSelectedDeviceId(_cmbReceiverDevice, _config.ReceiverDeviceId);

            var devices = AudioDevices.GetRenderDevices();

            _cmbSenderDevice.Items.Clear();
            _cmbReceiverDevice.Items.Clear();

            int sendIdx = 0;
            int recvIdx = 0;

            for (int i = 0; i < devices.Count; i++)
            {
                _cmbSenderDevice.Items.Add(devices[i]);
                _cmbReceiverDevice.Items.Add(devices[i]);
                if (devices[i].Id == prevSendId) sendIdx = i;
                if (devices[i].Id == prevRecvId) recvIdx = i;
            }

            if (_cmbSenderDevice.Items.Count > 0) _cmbSenderDevice.SelectedIndex = sendIdx;
            if (_cmbReceiverDevice.Items.Count > 0) _cmbReceiverDevice.SelectedIndex = recvIdx;
        }

        private void ApplyConfigToUi()
        {
            _txtStreamName.Text = _config.StreamName;
            _numSenderPort.Value = Math.Max(1024, Math.Min(65535, _config.AudioPort));
            _numReceiverPort.Value = Math.Max(1024, Math.Min(65535, _config.AudioPort));
            _cmbDeliveryMode.SelectedIndex = (_config.DeliveryMode == "multicast") ? 1 : 0;

            if (_config.SampleRate == 24000) _cmbQuality.SelectedIndex = 2;
            else if (_config.Channels == 1) _cmbQuality.SelectedIndex = 1;
            else _cmbQuality.SelectedIndex = 0;

            _txtTargetIp.Text = _config.LastTargetIp;
            _chkReceiverMulticast.Checked = (_config.DeliveryMode == "multicast" && string.IsNullOrEmpty(_config.LastTargetIp));

            if (_config.LatencyMs <= 20) _cmbLatency.SelectedIndex = 0;
            else if (_config.LatencyMs <= 45) _cmbLatency.SelectedIndex = 1;
            else if (_config.LatencyMs <= 90) _cmbLatency.SelectedIndex = 2;
            else _cmbLatency.SelectedIndex = 3;

            _trkVolume.Value = Math.Max(0, Math.Min(150, _config.VolumePercent));
            _lblVolumeVal.Text = _trkVolume.Value + "%";
        }

        private void SaveUiToConfig()
        {
            _config.Mode = _isSenderMode ? "sender" : "receiver";
            _config.StreamName = _txtStreamName.Text.Trim();
            _config.AudioPort = (int)(_isSenderMode ? _numSenderPort.Value : _numReceiverPort.Value);
            _config.DeliveryMode = (_cmbDeliveryMode.SelectedIndex == 1) ? "multicast" : "unicast";

            if (_cmbQuality.SelectedIndex == 2) { _config.SampleRate = 24000; _config.Channels = 2; }
            else if (_cmbQuality.SelectedIndex == 1) { _config.SampleRate = 48000; _config.Channels = 1; }
            else { _config.SampleRate = 48000; _config.Channels = 2; }

            _config.SenderDeviceId = GetSelectedDeviceId(_cmbSenderDevice, AudioDevices.DefaultDeviceId);
            _config.ReceiverDeviceId = GetSelectedDeviceId(_cmbReceiverDevice, AudioDevices.DefaultDeviceId);
            _config.LastTargetIp = _txtTargetIp.Text.Trim();
            _config.LatencyMs = GetSelectedLatencyMs();
            _config.VolumePercent = _trkVolume.Value;
            _config.MinimizeToTray = _chkMinimizeTray.Checked;
            _config.Save();
        }

        private void SwitchMode(bool senderMode, bool save)
        {
            if (senderMode && _receiver.IsRunning) _receiver.Stop();
            if (!senderMode && _sender.IsRunning) _sender.Stop();

            _isSenderMode = senderMode;
            _pnlSender.Visible = senderMode;
            _pnlReceiver.Visible = !senderMode;

            _btnTabSender.BackColor = senderMode ? ColBlue : ColCard;
            _btnTabSender.ForeColor = senderMode ? Color.White : ColMuted;

            _btnTabReceiver.BackColor = !senderMode ? ColBlue : ColCard;
            _btnTabReceiver.ForeColor = !senderMode ? Color.White : ColMuted;

            UpdateActionButtons();
            if (save) SaveUiToConfig();
        }

        private void ToggleSender()
        {
            if (_sender.IsRunning)
            {
                _sender.Stop();
                UpdateActionButtons();
                return;
            }

            if (_receiver.IsRunning) _receiver.Stop();
            SaveUiToConfig();

            try
            {
                _sender.Start(
                    _config.SenderDeviceId,
                    _config.StreamName,
                    (int)_numSenderPort.Value,
                    _config.SampleRate,
                    _config.Channels,
                    _cmbDeliveryMode.SelectedIndex == 1,
                    _config.MulticastGroup);
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, ex.Message, "LANsound - Error al iniciar emisor",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }

            UpdateActionButtons();
        }

        private void ToggleReceiver()
        {
            if (_receiver.IsRunning)
            {
                _receiver.Stop();
                UpdateActionButtons();
                return;
            }

            if (_sender.IsRunning) _sender.Stop();
            SaveUiToConfig();

            bool mc = _chkReceiverMulticast.Checked;
            string ip = _txtTargetIp.Text.Trim();
            if (!mc && string.IsNullOrEmpty(ip))
            {
                MessageBox.Show(this, "Selecciona un emisor de la lista o escribe la direcci\u00f3n IP del PC emisor.",
                    "LANsound", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }

            try
            {
                _receiver.Start(
                    _config.ReceiverDeviceId,
                    ip,
                    (int)_numReceiverPort.Value,
                    mc,
                    _config.MulticastGroup,
                    GetSelectedLatencyMs(),
                    _trkVolume.Value,
                    _receiverMuted);
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, ex.Message, "LANsound - Error al conectar",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }

            UpdateActionButtons();
        }

        private void ToggleMute()
        {
            _receiverMuted = !_receiverMuted;
            _receiver.SetVolume(_trkVolume.Value, _receiverMuted);
            _btnMute.Text = _receiverMuted ? "Activar sonido" : "Silenciar";
            _btnMute.BackColor = _receiverMuted ? ColRed : Color.FromArgb(46, 46, 56);
            if (_trayMuteItem != null) _trayMuteItem.Checked = _receiverMuted;
        }

        private void UpdateActionButtons()
        {
            bool sending = _sender.IsRunning;
            bool receiving = _receiver.IsRunning;

            _btnSenderStartStop.Text = sending ? "Detener transmisi\u00f3n" : "Iniciar transmisi\u00f3n";
            _btnSenderStartStop.BackColor = sending ? ColRed : ColGreen;

            _cmbSenderDevice.Enabled = !sending;
            _txtStreamName.Enabled = !sending;
            _numSenderPort.Enabled = !sending;
            _cmbDeliveryMode.Enabled = !sending;
            _cmbQuality.Enabled = !sending;

            _btnReceiverStartStop.Text = receiving ? "Desconectar" : "Conectar y escuchar";
            _btnReceiverStartStop.BackColor = receiving ? ColRed : ColBlue;

            _txtTargetIp.Enabled = !receiving && !_chkReceiverMulticast.Checked;
            _numReceiverPort.Enabled = !receiving;
            _chkReceiverMulticast.Enabled = !receiving;
            _cmbReceiverDevice.Enabled = !receiving;

            if (sending)
            {
                _lblHeaderStatus.Text = "\u25cf Transmitiendo";
                _lblHeaderStatus.ForeColor = ColGreen;
                _trayIcon.Icon = _iconSending;
                _trayIcon.Text = "LANsound - Transmitiendo audio";
                _trayToggleItem.Text = "Detener transmisi\u00f3n";
            }
            else if (receiving)
            {
                _lblHeaderStatus.Text = "\u25cf Escuchando";
                _lblHeaderStatus.ForeColor = ColBlue;
                _trayIcon.Icon = _iconReceiving;
                _trayIcon.Text = "LANsound - Recibiendo audio";
                _trayToggleItem.Text = "Desconectar";
            }
            else
            {
                _lblHeaderStatus.Text = "\u25cf Inactivo";
                _lblHeaderStatus.ForeColor = ColMuted;
                _trayIcon.Icon = _iconIdle;
                _trayIcon.Text = "LANsound - Inactivo";
                _trayToggleItem.Text = _isSenderMode ? "Iniciar transmisi\u00f3n" : "Conectar y escuchar";
            }
        }

        private void OnUiTimerTick(object sender, EventArgs e)
        {
            if (_sender.IsRunning)
            {
                SenderStats st = _sender.GetStats();
                _vuSender.SetLevels(st.PeakL, st.PeakR);

                string activity = st.IsAudioActive ? "Audio activo" : "Silencio";
                _lblSenderStats.Text = string.Format("{0}  |  {1}  |  {2:0.0} kbps  |  {3} pkts",
                    st.StatusText, activity, st.BitrateKbps, st.PacketsSent);

                UpdateClientsList(st.Clients, _cmbDeliveryMode.SelectedIndex == 1);
            }
            else
            {
                _vuSender.SetLevels(0f, 0f);
            }

            if (_receiver.IsRunning)
            {
                ReceiverStats st = _receiver.GetStats();
                _vuReceiver.SetLevels(st.PeakL, st.PeakR);
                _lblReceiverStats.Text = string.Format(
                    "{0}\nBuffer: {1:0.0} ms  |  {2:0.0} kbps  |  P\u00e9rdida: {3:0.00}% ({4} pkts)",
                    st.StatusText, st.BufferMs, st.BitrateKbps, st.PacketLossPercent, st.PacketsReceived);
            }
            else
            {
                _vuReceiver.SetLevels(0f, 0f);
            }

            // Refresh auto-discovered LAN senders list
            if (!_isSenderMode)
            {
                RefreshDiscoveredSenders();
            }
        }

        private void UpdateClientsList(List<ConnectedClientInfo> clients, bool isMulticast)
        {
            if (isMulticast)
            {
                if (_lstClients.Items.Count != 1 || !_lstClients.Items[0].ToString().StartsWith("Modo Multicast"))
                {
                    _lstClients.Items.Clear();
                    _lstClients.Items.Add("Modo Multicast activo: cualquier PC en la LAN puede sintonizar.");
                }
                return;
            }

            if (clients.Count == 0)
            {
                if (_lstClients.Items.Count != 1 || !_lstClients.Items[0].ToString().StartsWith("Esperando"))
                {
                    _lstClients.Items.Clear();
                    _lstClients.Items.Add("Esperando receptores... Abre LANsound en otro PC en modo Receptor.");
                }
                return;
            }

            var lines = new List<string>(clients.Count);
            for (int i = 0; i < clients.Count; i++)
            {
                lines.Add(string.Format("\u25cf {0}  ({1})", clients[i].Hostname, clients[i].EndPoint.Address));
            }

            bool changed = lines.Count != _lstClients.Items.Count;
            if (!changed)
            {
                for (int i = 0; i < lines.Count; i++)
                {
                    if (_lstClients.Items[i].ToString() != lines[i]) { changed = true; break; }
                }
            }

            if (changed)
            {
                _lstClients.BeginUpdate();
                _lstClients.Items.Clear();
                for (int i = 0; i < lines.Count; i++) _lstClients.Items.Add(lines[i]);
                _lstClients.EndUpdate();
            }
        }

        private void RefreshDiscoveredSenders()
        {
            var found = _discovery.GetSenders();
            bool changed = found.Count != _lastDiscovered.Count;
            if (!changed)
            {
                for (int i = 0; i < found.Count; i++)
                {
                    if (found[i].Key != _lastDiscovered[i].Key ||
                        found[i].StreamName != _lastDiscovered[i].StreamName ||
                        found[i].DeliveryMode != _lastDiscovered[i].DeliveryMode)
                    {
                        changed = true;
                        break;
                    }
                }
            }

            if (!changed && _lstDiscovered.Items.Count > 0) return;

            _lastDiscovered = found;
            _lstDiscovered.BeginUpdate();
            _lstDiscovered.Items.Clear();
            if (found.Count == 0)
            {
                _lstDiscovered.Items.Add("Buscando emisores LANsound en la red local...");
            }
            else
            {
                for (int i = 0; i < found.Count; i++)
                {
                    _lstDiscovered.Items.Add(found[i]);
                }
            }
            _lstDiscovered.EndUpdate();
        }

        private void OnDiscoveredSelected(object sender, EventArgs e)
        {
            var sel = _lstDiscovered.SelectedItem as DiscoveredSender;
            if (sel == null) return;

            _txtTargetIp.Text = sel.IpAddress;
            _numReceiverPort.Value = Math.Max(1024, Math.Min(65535, sel.AudioPort));
            _chkReceiverMulticast.Checked = (sel.DeliveryMode == "multicast");
        }

        private void OnConfigureFirewallClick(object sender, EventArgs e)
        {
            string msg;
            int port = (int)(_isSenderMode ? _numSenderPort.Value : _numReceiverPort.Value);
            bool ok = WindowsIntegration.ConfigureFirewall(port, out msg);
            MessageBox.Show(this, msg, "LANsound - Firewall de Windows",
                MessageBoxButtons.OK, ok ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
        }

        private void OnAudioEngineError(string msg)
        {
            if (IsDisposed) return;
            try
            {
                BeginInvoke((Action)delegate
                {
                    if (_isSenderMode) _lblSenderStats.Text = "Aviso: " + msg;
                    else _lblReceiverStats.Text = "Aviso: " + msg;
                });
            }
            catch
            {
            }
        }

        private int GetSelectedLatencyMs()
        {
            switch (_cmbLatency.SelectedIndex)
            {
                case 0: return 15;
                case 1: return 30;
                case 2: return 60;
                case 3: return 120;
                default: return 30;
            }
        }

        private static string GetSelectedDeviceId(ComboBox cmb, string fallback)
        {
            var dev = cmb != null ? cmb.SelectedItem as AudioDeviceInfo : null;
            return dev != null ? dev.Id : fallback;
        }

        private void RestoreFromTray()
        {
            Show();
            ShowInTaskbar = true;
            WindowState = FormWindowState.Normal;
            Activate();
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (!_forceExit && _config.MinimizeToTray && e.CloseReason == CloseReason.UserClosing)
            {
                e.Cancel = true;
                Hide();
                ShowInTaskbar = false;
                return;
            }

            SaveUiToConfig();
            _uiTimer.Stop();
            _sender.Dispose();
            _receiver.Dispose();
            _discovery.Dispose();

            if (_trayIcon != null)
            {
                _trayIcon.Visible = false;
                _trayIcon.Dispose();
            }
            if (_iconIdle != null) _iconIdle.Dispose();
            if (_iconSending != null) _iconSending.Dispose();
            if (_iconReceiving != null) _iconReceiving.Dispose();

            base.OnFormClosing(e);
        }

        // UI Helpers
        private static Panel CreateCard(int x, int y, int w, int h)
        {
            var p = new Panel
            {
                Location = new Point(x, y),
                Size = new Size(w, h),
                BackColor = ColCard
            };
            p.Paint += delegate(object s, PaintEventArgs e)
            {
                using (var pen = new Pen(ColBorder, 1))
                {
                    e.Graphics.DrawRectangle(pen, 0, 0, p.Width - 1, p.Height - 1);
                }
            };
            return p;
        }

        private static Label CreateFieldLabel(string text, int x, int y)
        {
            return new Label
            {
                Text = text,
                ForeColor = ColMuted,
                Font = new Font("Segoe UI", 8.5f),
                Location = new Point(x, y),
                AutoSize = true
            };
        }

        private static Button CreateFlatButton(string text, int x, int y, int w, int h, Color backColor)
        {
            var b = new Button
            {
                Text = text,
                Location = new Point(x, y),
                Size = new Size(w, h),
                FlatStyle = FlatStyle.Flat,
                BackColor = backColor,
                ForeColor = Color.White,
                Cursor = Cursors.Hand
            };
            b.FlatAppearance.BorderSize = 0;
            return b;
        }

        private static ComboBox CreateDarkCombo(int x, int y, int w)
        {
            return new ComboBox
            {
                Location = new Point(x, y),
                Size = new Size(w, 25),
                DropDownStyle = ComboBoxStyle.DropDownList,
                FlatStyle = FlatStyle.Flat,
                BackColor = ColInput,
                ForeColor = ColText
            };
        }

        private static TextBox CreateDarkTextBox(int x, int y, int w)
        {
            return new TextBox
            {
                Location = new Point(x, y),
                Size = new Size(w, 25),
                BackColor = ColInput,
                ForeColor = ColText,
                BorderStyle = BorderStyle.FixedSingle
            };
        }

        private static NumericUpDown CreateDarkNumeric(int x, int y, int w, int min, int max, int val)
        {
            return new NumericUpDown
            {
                Location = new Point(x, y),
                Size = new Size(w, 25),
                Minimum = min,
                Maximum = max,
                Value = val,
                BackColor = ColInput,
                ForeColor = ColText,
                BorderStyle = BorderStyle.FixedSingle
            };
        }
    }
}
