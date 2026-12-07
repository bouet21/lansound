using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

namespace LANsound
{
    public sealed class AudioDeviceInfo
    {
        public string Id { get; private set; }
        public string Name { get; private set; }
        public bool IsDefault { get; private set; }

        public AudioDeviceInfo(string id, string name, bool isDefault)
        {
            Id = id;
            Name = name;
            IsDefault = isDefault;
        }

        public override string ToString()
        {
            return Name;
        }
    }

    internal static class AudioDevices
    {
        public const string DefaultDeviceId = "__DEFAULT__";

        public static List<AudioDeviceInfo> GetRenderDevices()
        {
            var result = new List<AudioDeviceInfo>();
            result.Add(new AudioDeviceInfo(DefaultDeviceId, "Predeterminado de Windows (autom\u00e1tico)", true));

            WasapiInterop.IMMDeviceEnumerator enumerator = null;
            WasapiInterop.IMMDeviceCollection collection = null;
            string defaultId = null;

            try
            {
                enumerator = WasapiInterop.CreateEnumerator();

                WasapiInterop.IMMDevice defaultDevice;
                if (enumerator.GetDefaultAudioEndpoint(
                    WasapiInterop.EDataFlow.eRender,
                    WasapiInterop.ERole.eMultimedia,
                    out defaultDevice) == WasapiInterop.S_OK && defaultDevice != null)
                {
                    try
                    {
                        defaultDevice.GetId(out defaultId);
                    }
                    finally
                    {
                        Marshal.ReleaseComObject(defaultDevice);
                    }
                }

                int hr = enumerator.EnumAudioEndpoints(
                    WasapiInterop.EDataFlow.eRender,
                    WasapiInterop.DEVICE_STATE_ACTIVE,
                    out collection);

                if (hr == WasapiInterop.S_OK && collection != null)
                {
                    uint count;
                    collection.GetCount(out count);
                    for (uint i = 0; i < count; i++)
                    {
                        WasapiInterop.IMMDevice dev;
                        if (collection.Item(i, out dev) == WasapiInterop.S_OK && dev != null)
                        {
                            try
                            {
                                string id;
                                dev.GetId(out id);
                                string name = GetFriendlyName(dev);
                                bool isDef = (!string.IsNullOrEmpty(defaultId) &&
                                              string.Equals(id, defaultId, StringComparison.OrdinalIgnoreCase));
                                string display = isDef ? (name + " [Predeterminado]") : name;
                                result.Add(new AudioDeviceInfo(id, display, isDef));
                            }
                            finally
                            {
                                Marshal.ReleaseComObject(dev);
                            }
                        }
                    }
                }
            }
            catch
            {
            }
            finally
            {
                if (collection != null) Marshal.ReleaseComObject(collection);
                if (enumerator != null) Marshal.ReleaseComObject(enumerator);
            }

            return result;
        }

        public static WasapiInterop.IMMDevice ResolveRenderDevice(WasapiInterop.IMMDeviceEnumerator enumerator, string deviceId)
        {
            WasapiInterop.IMMDevice device = null;
            int hr;

            if (string.IsNullOrEmpty(deviceId) || deviceId == DefaultDeviceId)
            {
                hr = enumerator.GetDefaultAudioEndpoint(
                    WasapiInterop.EDataFlow.eRender,
                    WasapiInterop.ERole.eMultimedia,
                    out device);
                if (hr != WasapiInterop.S_OK || device == null)
                {
                    throw new InvalidOperationException(
                        string.Format("No se encontr\u00f3 dispositivo de audio predeterminado (HR=0x{0:X8}).", hr));
                }
                return device;
            }

            hr = enumerator.GetDevice(deviceId, out device);
            if (hr != WasapiInterop.S_OK || device == null)
            {
                // Fallback to default endpoint if saved device is disconnected
                hr = enumerator.GetDefaultAudioEndpoint(
                    WasapiInterop.EDataFlow.eRender,
                    WasapiInterop.ERole.eMultimedia,
                    out device);
                if (hr != WasapiInterop.S_OK || device == null)
                {
                    throw new InvalidOperationException(
                        string.Format("No se pudo abrir el dispositivo de audio (HR=0x{0:X8}).", hr));
                }
            }
            return device;
        }

        public static string GetDefaultRenderDeviceId(WasapiInterop.IMMDeviceEnumerator enumerator)
        {
            WasapiInterop.IMMDevice dev = null;
            try
            {
                if (enumerator.GetDefaultAudioEndpoint(
                    WasapiInterop.EDataFlow.eRender,
                    WasapiInterop.ERole.eMultimedia,
                    out dev) == WasapiInterop.S_OK && dev != null)
                {
                    string id;
                    if (dev.GetId(out id) == WasapiInterop.S_OK) return id;
                }
            }
            catch
            {
            }
            finally
            {
                if (dev != null) Marshal.ReleaseComObject(dev);
            }
            return null;
        }

        public static string GetFriendlyName(WasapiInterop.IMMDevice device)
        {
            WasapiInterop.IPropertyStore store = null;
            try
            {
                if (device.OpenPropertyStore(WasapiInterop.STGM_READ, out store) == WasapiInterop.S_OK && store != null)
                {
                    var key = WasapiInterop.PKEY_Device_FriendlyName;
                    WasapiInterop.PROPVARIANT pv;
                    if (store.GetValue(ref key, out pv) == WasapiInterop.S_OK)
                    {
                        try
                        {
                            if (pv.vt == 31 && pv.pwszVal != IntPtr.Zero) // VT_LPWSTR
                            {
                                return Marshal.PtrToStringUni(pv.pwszVal) ?? "Dispositivo de audio";
                            }
                        }
                        finally
                        {
                            WasapiInterop.PropVariantClear(ref pv);
                        }
                    }
                }
            }
            catch
            {
            }
            finally
            {
                if (store != null) Marshal.ReleaseComObject(store);
            }
            return "Dispositivo de audio";
        }
    }
}
