using System;
using System.Text;

namespace RTXQuickSwitch
{
    internal static class Cli
    {
        private const string Usage = "vsr.exe status | check | toggle | off | on [auto|1|2|3|4]";

        private static int Main(string[] args)
        {
            Console.OutputEncoding = new UTF8Encoding(false);
            string command = args.Length == 0 ? "status" : args[0].ToLowerInvariant();
            if (command == "--help" || command == "/?") { Console.WriteLine(Usage); return 0; }
            int? quality = null;
            if (args.Length == 2 && command == "on")
            {
                int level;
                if (String.Equals(args[1], "auto", StringComparison.OrdinalIgnoreCase)) quality = 5;
                else if (int.TryParse(args[1], out level) && level >= 1 && level <= 4) quality = level;
            }
            if ((args.Length > 1 && !quality.HasValue) ||
                Array.IndexOf(new[] { "status", "check", "toggle", "on", "off" }, command) < 0)
            {
                Console.Error.WriteLine(Usage);
                return 2;
            }
            try
            {
                Language.Load();
                var control = new Switch();
                int level = command == "check" ? control.Driver.Check() :
                    command == "status" ? control.Driver.Level() : control.Apply(command, quality);
                Console.WriteLine("{0} | VSR {1}", control.Driver.Adapter, Switch.Label(level));
                if (command == "check") Console.WriteLine(Language.Text("Проверка совместимости пройдена.", "Compatibility check passed."));
                return 0;
            }
            catch (Exception ex) { Console.Error.WriteLine(ex.Message); return 1; }
        }
    }
}
