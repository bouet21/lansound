using System;

namespace LANsound
{
    /// <summary>
    /// Fast, zero-allocation PCM format converter and linear resampler.
    /// Converts WASAPI mix formats (Float32 / Int16 / Int24 / Int32, 1..8 channels, any rate)
    /// into 16-bit PCM (Mono or Stereo) at target sample rate, and computes peak levels.
    /// </summary>
    internal sealed class AudioResampler
    {
        private readonly int _srcRate;
        private readonly int _srcChannels;
        private readonly int _srcBits;
        private readonly bool _srcIsFloat;

        private readonly int _dstRate;
        private readonly int _dstChannels;

        private double _phase;
        private float _prevL;
        private float _prevR;
        private bool _hasPrev;

        // Scratch float stereo buffer to avoid per-packet allocations
        private float[] _stereoScratch = new float[8192 * 2];

        public AudioResampler(int srcRate, int srcChannels, int srcBits, bool srcIsFloat, int dstRate, int dstChannels)
        {
            _srcRate = srcRate > 0 ? srcRate : 48000;
            _srcChannels = srcChannels > 0 ? srcChannels : 2;
            _srcBits = srcBits > 0 ? srcBits : 32;
            _srcIsFloat = srcIsFloat;

            _dstRate = dstRate > 0 ? dstRate : 48000;
            _dstChannels = (dstChannels == 1) ? 1 : 2;
            _phase = 0.0;
            _hasPrev = false;
        }

        public void Reset()
        {
            _phase = 0.0;
            _prevL = 0f;
            _prevR = 0f;
            _hasPrev = false;
        }

        /// <summary>
        /// Converts raw WASAPI capture buffer into 16-bit PCM samples written into dstPcm16.
        /// Returns number of output frames written.
        /// </summary>
        public unsafe int Convert(
            IntPtr srcPtr,
            int srcFrames,
            bool isSilent,
            short[] dstPcm16,
            int dstFrameOffset,
            out float peakL,
            out float peakR)
        {
            peakL = 0f;
            peakR = 0f;

            if (srcFrames <= 0)
            {
                return 0;
            }

            if (_stereoScratch.Length < srcFrames * 2)
            {
                _stereoScratch = new float[srcFrames * 2];
            }

            if (isSilent || srcPtr == IntPtr.Zero)
            {
                Array.Clear(_stereoScratch, 0, srcFrames * 2);
            }
            else
            {
                ExtractStereoFloat((byte*)srcPtr.ToPointer(), srcFrames, _stereoScratch, out peakL, out peakR);
            }

            int maxOutFrames = (dstPcm16.Length / _dstChannels) - dstFrameOffset;
            if (maxOutFrames <= 0)
            {
                return 0;
            }

            int outIdx = dstFrameOffset * _dstChannels;
            int outFrames = 0;

            if (_srcRate == _dstRate)
            {
                int count = Math.Min(srcFrames, maxOutFrames);
                if (_dstChannels == 2)
                {
                    for (int i = 0; i < count; i++)
                    {
                        dstPcm16[outIdx++] = FloatToInt16(_stereoScratch[i * 2]);
                        dstPcm16[outIdx++] = FloatToInt16(_stereoScratch[i * 2 + 1]);
                    }
                }
                else
                {
                    for (int i = 0; i < count; i++)
                    {
                        float mono = 0.5f * (_stereoScratch[i * 2] + _stereoScratch[i * 2 + 1]);
                        dstPcm16[outIdx++] = FloatToInt16(mono);
                    }
                }
                outFrames = count;
                _prevL = _stereoScratch[(count - 1) * 2];
                _prevR = _stereoScratch[(count - 1) * 2 + 1];
                _hasPrev = true;
                return outFrames;
            }

            // Linear interpolation resampling from _srcRate to _dstRate
            double step = (double)_srcRate / (double)_dstRate;
            if (!_hasPrev)
            {
                _prevL = _stereoScratch[0];
                _prevR = _stereoScratch[1];
                _hasPrev = true;
            }

            while (_phase < srcFrames && outFrames < maxOutFrames)
            {
                int idx = (int)Math.Floor(_phase);
                float frac = (float)(_phase - idx);

                float l0, r0, l1, r1;
                if (idx < 0)
                {
                    l0 = _prevL;
                    r0 = _prevR;
                    l1 = _stereoScratch[0];
                    r1 = _stereoScratch[1];
                }
                else if (idx + 1 < srcFrames)
                {
                    l0 = _stereoScratch[idx * 2];
                    r0 = _stereoScratch[idx * 2 + 1];
                    l1 = _stereoScratch[(idx + 1) * 2];
                    r1 = _stereoScratch[(idx + 1) * 2 + 1];
                }
                else
                {
                    l0 = _stereoScratch[(srcFrames - 1) * 2];
                    r0 = _stereoScratch[(srcFrames - 1) * 2 + 1];
                    l1 = l0;
                    r1 = r0;
                }

                float l = l0 + (l1 - l0) * frac;
                float r = r0 + (r1 - r0) * frac;

                if (_dstChannels == 2)
                {
                    dstPcm16[outIdx++] = FloatToInt16(l);
                    dstPcm16[outIdx++] = FloatToInt16(r);
                }
                else
                {
                    dstPcm16[outIdx++] = FloatToInt16(0.5f * (l + r));
                }

                outFrames++;
                _phase += step;
            }

            _phase -= srcFrames;
            _prevL = _stereoScratch[(srcFrames - 1) * 2];
            _prevR = _stereoScratch[(srcFrames - 1) * 2 + 1];

            return outFrames;
        }

        private unsafe void ExtractStereoFloat(byte* src, int frames, float[] dstStereo, out float peakL, out float peakR)
        {
            peakL = 0f;
            peakR = 0f;

            int ch = _srcChannels;
            int bytesPerSample = _srcBits / 8;
            int frameStride = ch * bytesPerSample;

            for (int f = 0; f < frames; f++)
            {
                byte* fp = src + f * frameStride;
                float l, r;

                if (ch == 1)
                {
                    l = ReadSample(fp, _srcBits, _srcIsFloat);
                    r = l;
                }
                else if (ch == 2)
                {
                    l = ReadSample(fp, _srcBits, _srcIsFloat);
                    r = ReadSample(fp + bytesPerSample, _srcBits, _srcIsFloat);
                }
                else
                {
                    // Surround downmix (FL, FR, C, LFE, RL, RR, ...)
                    float fl = ReadSample(fp, _srcBits, _srcIsFloat);
                    float fr = ReadSample(fp + bytesPerSample, _srcBits, _srcIsFloat);
                    float c = (ch >= 3) ? ReadSample(fp + 2 * bytesPerSample, _srcBits, _srcIsFloat) : 0f;
                    float rl = (ch >= 5) ? ReadSample(fp + 4 * bytesPerSample, _srcBits, _srcIsFloat) : 0f;
                    float rr = (ch >= 6) ? ReadSample(fp + 5 * bytesPerSample, _srcBits, _srcIsFloat) : 0f;
                    l = fl + 0.707f * c + 0.5f * rl;
                    r = fr + 0.707f * c + 0.5f * rr;
                }

                dstStereo[f * 2] = l;
                dstStereo[f * 2 + 1] = r;

                float al = l < 0f ? -l : l;
                float ar = r < 0f ? -r : r;
                if (al > peakL) peakL = al;
                if (ar > peakR) peakR = ar;
            }

            if (peakL > 1f) peakL = 1f;
            if (peakR > 1f) peakR = 1f;
        }

        private static unsafe float ReadSample(byte* p, int bits, bool isFloat)
        {
            if (isFloat && bits == 32)
            {
                return *(float*)p;
            }
            if (bits == 16)
            {
                return (*(short*)p) / 32768f;
            }
            if (bits == 24)
            {
                int val = p[0] | (p[1] << 8) | ((sbyte)p[2] << 16);
                return val / 8388608f;
            }
            if (bits == 32)
            {
                return (*(int*)p) / 2147483648f;
            }
            return 0f;
        }

        public static short FloatToInt16(float sample)
        {
            if (sample >= 1.0f) return short.MaxValue;
            if (sample <= -1.0f) return short.MinValue;
            return (short)(sample * 32767.0f);
        }
    }
}
