using System;
using System.Threading;
using Microsoft.Win32;

namespace RTXQuickSwitch
{
    internal sealed class Switch
    {
        internal readonly NvidiaVsr Driver = new NvidiaVsr();
        private const string Prefs = @"HKEY_CURRENT_USER\Software\RTXQuickSwitch";

        internal static string Label(int level)
        {
            return level == 0 ? Language.Text("выключено", "off") : Language.Text("включено · ", "on · ") + (level == 5 ? Language.Text("авто", "auto") : Language.Text("качество ", "quality ") + level);
        }

        // Commands from the menu and the CLI share the same read/modify/write sequence.
        internal int Apply(string command, int? quality)
        {
            using (var gate = new Mutex(false, @"Local\RTXQuickSwitch.Settings"))
            {
                try
                {
                    if (!gate.WaitOne(5000)) throw new InvalidOperationException(Language.Text("Настройка занята. Повторите попытку.", "Settings are busy. Try again."));
                }
                catch (AbandonedMutexException) { /* This thread now owns the mutex. */ }
                try
                {
                    int current = Driver.Check();
                    int target;
                    if (command == "off" || (command == "toggle" && current != 0)) target = 0;
                    else if (quality.HasValue) target = quality.Value;
                    else if (current != 0) target = current;
                    else
                    {
                        object saved = Registry.GetValue(Prefs, "LastQuality", 5);
                        target = saved is int && (int)saved >= 1 && (int)saved <= 5 ? (int)saved : 5;
                    }
                    if (current != target)
                    {
                        Driver.Write(target);
                        Registry.SetValue(Prefs, "LastQuality", target == 0 ? current : target);
                    }
                    return target;
                }
                finally { gate.ReleaseMutex(); }
            }
        }
    }
}
