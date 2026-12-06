using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace RTXQuickSwitch
{
    // NvCpl calling convention and setting IDs from Alex-D-Green/VsrSwitcher (MIT).
    // Use the installed NVIDIA App module. The System32 module has a different API.
    internal sealed class NvidiaVsr
    {
        private const uint SuperResolution = 0x317;
        private const string DisplayClass = @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";
        private const string ValuePrefix = "_User_Global_VAL_";
        private readonly string adapterKey;
        internal readonly string Adapter;

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        private delegate int Init(IntPtr a, IntPtr b, IntPtr c, IntPtr d);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        private unsafe delegate int Setting(int count, byte* target, uint id, byte* value);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr LoadLibraryExW(string path, IntPtr reserved, uint flags);
        [DllImport("kernel32.dll", CharSet = CharSet.Ansi, ExactSpelling = true)]
        private static extern IntPtr GetProcAddress(IntPtr module, string name);

        private readonly Setting get;
        private readonly Setting set;

        private static Delegate Export(IntPtr module, string name, Type type)
        {
            IntPtr address = GetProcAddress(module, name);
            if (address == IntPtr.Zero)
                throw new InvalidOperationException(Language.Text("В установленной NVIDIA App отсутствует ", "Missing component in the installed NVIDIA App: ") + name);
            return Marshal.GetDelegateForFunctionPointer(address, type);
        }

        internal NvidiaVsr()
        {
            using (var display = Registry.LocalMachine.OpenSubKey(DisplayClass))
            {
                if (display == null) throw new InvalidOperationException(Language.Text("Нет раздела видеоадаптеров Windows.", "Windows display adapter settings are unavailable."));
                foreach (string name in display.GetSubKeyNames())
                {
                    int number;
                    if (name.Length != 4 || !int.TryParse(name, out number)) continue;
                    using (var key = display.OpenSubKey(name))
                    {
                        if (key == null || !Convert.ToString(key.GetValue("MatchingDeviceId"))
                            .StartsWith(@"pci\ven_10de", StringComparison.OrdinalIgnoreCase)) continue;
                        bool configured = key.GetValue(ValuePrefix + "SuperResolution") != null;
                        if (adapterKey != null && !configured) continue;
                        adapterKey = DisplayClass + @"\" + name;
                        Adapter = Convert.ToString(key.GetValue("DriverDesc", "NVIDIA"));
                        if (configured) break;
                    }
                }
            }
            if (adapterKey == null) throw new InvalidOperationException(Language.Text("Видеокарта NVIDIA не найдена.", "No NVIDIA graphics card found."));
            string root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
                @"NVIDIA Corporation\NVIDIA App");
            using (var key = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\NVIDIA Corporation\Global\NvApp"))
            {
                string exe = key == null ? null : key.GetValue("FullPath") as string;
                if (!String.IsNullOrWhiteSpace(exe) && File.Exists(exe))
                    root = Path.GetDirectoryName(Path.GetDirectoryName(exe));
            }
            string path = Path.Combine(root, @"NvCpl\NvCpl.dll");
            if (!File.Exists(path)) throw new FileNotFoundException(Language.Text("Компонент NVIDIA App не найден.", "NVIDIA App component not found."), path);
            // Restrict dependencies to the NVIDIA module's folder and Windows System32.
            IntPtr module = LoadLibraryExW(path, IntPtr.Zero, 0x100 | 0x800);
            if (module == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
            get = (Setting)Export(module, "NvCplApiGetSetting", typeof(Setting));
            set = (Setting)Export(module, "NvCplApiSetSetting", typeof(Setting));
            var init = (Init)Export(module, "NvCplApiInit", typeof(Init));
            if (init(IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero) != 0)
                throw new InvalidOperationException(Language.Text("NVIDIA App не открыла доступ к настройкам видео.", "NVIDIA App could not access video settings."));
            // NvCpl keeps a worker thread alive. Keep one session until the process exits.
        }

        private static unsafe int Call(Setting function, uint id, ref int value)
        {
            byte* target = stackalloc byte[128];
            byte* buffer = stackalloc byte[128];
            for (int i = 0; i < 128; i++) { target[i] = 0; buffer[i] = 0; }
            *((int*)buffer) = value;
            int result = function(1, target, id, buffer);
            value = *((int*)buffer);
            return result;
        }

        private int Read(uint id)
        {
            int value = 0;
            int result = Call(get, id, ref value);
            if (result != 0) throw new InvalidOperationException(Language.Text("Ошибка чтения NVIDIA (", "NVIDIA read error (") + result + ").");
            return value;
        }

        internal int Level()
        {
            int level = Read(SuperResolution);
            if (level < 0 || level > 5) throw new InvalidOperationException(Language.Text("Неизвестный режим VSR: ", "Unknown VSR mode: ") + level);
            return level;
        }

        internal int Check()
        {
            int level = Level();
            int unused = 0;
            if (Call(get, 0xffff, ref unused) == 0)
                throw new InvalidOperationException(Language.Text("Версия интерфейса NVIDIA несовместима.", "Incompatible NVIDIA interface version."));
            using (var key = Registry.LocalMachine.OpenSubKey(adapterKey))
            {
                if (key == null) throw new InvalidOperationException(Language.Text("Адаптер отключён.", "The adapter is disconnected."));
                int? priority = key.GetValue(ValuePrefix + "SuperResolution_Auto") as int?;
                int livePriority = Read(0x32f);
                if (level != (int)key.GetValue(ValuePrefix + "SuperResolution", 0)
                    || (priority.HasValue && priority.Value != livePriority)
                    || livePriority < 0 || livePriority > 2
                    || Read(0x330) != (int)key.GetValue(ValuePrefix + "RTXVideoFlags", 0))
                    throw new InvalidOperationException(Language.Text("Показания драйвера и настроек NVIDIA расходятся. Повторите проверку.", "The driver and NVIDIA settings disagree. Check again."));
            }
            return level;
        }

        internal void Write(int level)
        {
            if (level < 0 || level > 5) throw new ArgumentOutOfRangeException("level");
            int value = level;
            if (Call(set, SuperResolution, ref value) != 0 || Level() != level)
                throw new InvalidOperationException(Language.Text("Драйвер не подтвердил переключение VSR.", "The driver did not confirm the VSR change."));
        }
    }
}
