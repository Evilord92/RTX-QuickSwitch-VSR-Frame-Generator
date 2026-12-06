using Microsoft.Win32;

namespace RTXQuickSwitch
{
    internal static class Language
    {
        private const string Prefs = @"HKEY_CURRENT_USER\Software\RTXQuickSwitch";
        internal static bool English { get; private set; }

        internal static void Load()
        {
            English = object.Equals(Registry.GetValue(Prefs, "Language", "ru"), "en");
        }

        internal static void Select(bool english)
        {
            Registry.SetValue(Prefs, "Language", english ? "en" : "ru");
            English = english;
        }

        internal static string Text(string russian, string english)
        {
            return English ? english : russian;
        }
    }
}
