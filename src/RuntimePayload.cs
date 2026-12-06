using System;
using System.IO;
using System.Reflection;
using System.Security.Cryptography;

namespace RTXQuickSwitch
{
    internal static class RuntimePayload
    {
        internal static string WorkerPath()
        {
            string cache = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "RTXQuickSwitch", "Runtime", PayloadHashes.Worker.Substring(0, 16) + "-" + PayloadHashes.Dlss.Substring(0, 16));
            Directory.CreateDirectory(cache);
            Extract(cache, "nvngx_dlssg.dll", PayloadHashes.Dlss);
            return Extract(cache, "FrameGen.exe", PayloadHashes.Worker);
        }

        private static bool Matches(string path, string expected)
        {
            if (!File.Exists(path)) return false;
            using (var file = File.OpenRead(path))
            using (var hash = SHA256.Create())
                return BitConverter.ToString(hash.ComputeHash(file)).Replace("-", "") == expected;
        }

        private static string Extract(string cache, string name, string expected)
        {
            string dest = Path.Combine(cache, name);
            if (Matches(dest, expected)) return dest;
            string temp = dest + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                using (var input = typeof(RuntimePayload).Assembly.GetManifestResourceStream(name))
                using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    input.CopyTo(output);
                if (!Matches(temp, expected)) throw new InvalidDataException(Language.Text(
                    "Файл программы повреждён: ", "Damaged application file: ") + name);
                try
                {
                    if (File.Exists(dest)) File.Replace(temp, dest, null);
                    else File.Move(temp, dest);
                }
                catch (IOException) { if (!Matches(dest, expected)) throw; }
                return dest;
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
        }

        internal static string ReadNotice(string name)
        {
            using (var file = typeof(RuntimePayload).Assembly.GetManifestResourceStream(name))
            using (var reader = new StreamReader(file)) return reader.ReadToEnd();
        }
    }
}
