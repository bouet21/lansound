using System;
using System.Drawing;
using System.Drawing.Drawing2D;

namespace LANsound
{
    internal enum TrayState
    {
        Idle,
        Sending,
        Receiving
    }

    internal static class TrayIconGenerator
    {
        public static Icon CreateIcon(TrayState state, int size)
        {
            using (var bmp = new Bitmap(size, size))
            using (var g = Graphics.FromImage(bmp))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.Clear(Color.Transparent);

                Color bgStart, bgEnd, waveColor;
                if (state == TrayState.Sending)
                {
                    bgStart = Color.FromArgb(22, 163, 74);
                    bgEnd = Color.FromArgb(21, 128, 61);
                    waveColor = Color.White;
                }
                else if (state == TrayState.Receiving)
                {
                    bgStart = Color.FromArgb(37, 99, 235);
                    bgEnd = Color.FromArgb(29, 78, 216);
                    waveColor = Color.White;
                }
                else
                {
                    bgStart = Color.FromArgb(63, 63, 70);
                    bgEnd = Color.FromArgb(39, 39, 42);
                    waveColor = Color.FromArgb(147, 197, 253);
                }

                float pad = size * 0.06f;
                var rect = new RectangleF(pad, pad, size - pad * 2, size - pad * 2);

                using (var bgBrush = new LinearGradientBrush(rect, bgStart, bgEnd, 45f))
                {
                    g.FillEllipse(bgBrush, rect);
                }

                // Draw speaker + sound waves
                float cx = size * 0.34f;
                float cy = size * 0.50f;
                float s = size / 32f;

                using (var spBrush = new SolidBrush(waveColor))
                {
                    PointF[] speaker = new PointF[]
                    {
                        new PointF(cx - 5f * s, cy - 3.5f * s),
                        new PointF(cx - 1.5f * s, cy - 3.5f * s),
                        new PointF(cx + 3f * s, cy - 7.5f * s),
                        new PointF(cx + 3f * s, cy + 7.5f * s),
                        new PointF(cx - 1.5f * s, cy + 3.5f * s),
                        new PointF(cx - 5f * s, cy + 3.5f * s)
                    };
                    g.FillPolygon(spBrush, speaker);
                }

                using (var pen = new Pen(waveColor, Math.Max(1.6f, 2.1f * s)))
                {
                    pen.StartCap = LineCap.Round;
                    pen.EndCap = LineCap.Round;

                    float r1 = 5.5f * s;
                    g.DrawArc(pen, cx + 1f * s - r1, cy - r1, r1 * 2, r1 * 2, -48, 96);

                    float r2 = 9.5f * s;
                    g.DrawArc(pen, cx + 1f * s - r2, cy - r2, r2 * 2, r2 * 2, -52, 104);
                }

                IntPtr hIcon = bmp.GetHicon();
                try
                {
                    using (Icon tmp = Icon.FromHandle(hIcon))
                    {
                        return (Icon)tmp.Clone();
                    }
                }
                finally
                {
                    WasapiInterop.DestroyIcon(hIcon);
                }
            }
        }
    }
}
