using System;
using System.Diagnostics;
using System.IO;

namespace RTXQuickSwitch
{
    internal sealed class FrameGeneration : IDisposable
    {
        private Process worker;
        private string requested;
        private readonly Stopwatch clock = Stopwatch.StartNew();
        private long nextAttempt, lastAttempt;
        private int retryDelay = 5;
        private readonly object gate = new object();
        private enum State { Off, Starting, Stopped, CaptureError, Waiting, Capturing, Unavailable, Still, Active, Original, Error }
        private State state;
        private string detail;
        private string sourceCount, generatedCount;
        private string outputFps;
        private string lastSample;
        private bool failed;
        private bool borderRequested;
        private bool borderUnavailable;
        internal string Status
        {
            get
            {
                lock (gate)
                {
                    string text;
                    switch (state)
                    {
                        case State.Starting: text = Language.Text("Запускается", "Starting"); break;
                        case State.Stopped: text = Language.Text("Модуль остановился", "Worker stopped"); break;
                        case State.CaptureError: text = Language.Text("Ошибка захвата: ", "Capture error: ") + detail; break;
                        case State.Waiting: text = Language.Text("Ожидает активное окно приложения", "Waiting for an active window"); break;
                        case State.Capturing: text = Language.Text("Захват активного окна", "Capturing the active window"); break;
                        case State.Unavailable: text = Language.Text("Захват этого окна недоступен", "Window capture unavailable"); break;
                        case State.Still: text = Language.Text("Ожидает движение в окне", "Waiting for motion"); break;
                        case State.Original: text = Language.Text("Вывод исходных кадров", "Displaying source frames"); break;
                        case State.Active: text = Language.Text("DLSS-G работает", "DLSS-G active"); break;
                        case State.Error: text = Language.Text("Ошибка: ", "Error: ") + detail; break;
                        default: text = Language.Text("Выключена", "Off"); break;
                    }
                    if (lastSample != null)
                        text += "  ·  " + lastSample + "  ·  " + String.Format(Language.Text(
                            "за 2 с: {0} исходных, {1} промежуточных", "in 2 s: {0} source, {1} generated"), sourceCount, generatedCount);
                    if (outputFps != null) text += "  ·  " + outputFps + " FPS";
                    return text + (borderUnavailable ? Language.Text("  ·  Windows оставила рамку", "  ·  Windows kept the border") : "");
                }
            }
        }
        internal bool Failed { get { lock (gate) return failed; } }

        internal void Set(string mode, bool hideBorder)
        {
            if (mode == null)
            {
                if (requested != null) Stop();
                retryDelay = 5;
                nextAttempt = 0;
                return;
            }
            long now = clock.ElapsedMilliseconds;
            bool sameSettings = mode == requested && hideBorder == borderRequested;
            try
            {
                if (worker != null && !worker.HasExited)
                {
                    if (now - lastAttempt >= 60000) { retryDelay = 5; nextAttempt = 0; }
                    if (sameSettings) return;
                    worker.StandardInput.WriteLine(mode);
                    lock (gate) { outputFps = null; }
                    if (hideBorder != borderRequested) worker.StandardInput.WriteLine(hideBorder ? "border 1" : "border 0");
                    borderRequested = hideBorder;
                    worker.StandardInput.Flush();
                    requested = mode;
                    return;
                }
                if (sameSettings && now < nextAttempt) return;
                if (!sameSettings) retryDelay = 5;
                lastAttempt = now;
                nextAttempt = now + retryDelay * 1000;
                retryDelay = Math.Min(60, retryDelay * 2);
                Stop();
                requested = mode;
                borderRequested = hideBorder;
                string path = RuntimePayload.WorkerPath();
                var process = new Process();
                process.StartInfo = new ProcessStartInfo(path, mode) {
                    UseShellExecute = false, CreateNoWindow = true,
                    RedirectStandardInput = true, RedirectStandardOutput = true
                };
                using (var tray = Process.GetCurrentProcess()) process.StartInfo.EnvironmentVariables["RTXQS_TRAY_PID"] = tray.Id.ToString();
                process.StartInfo.EnvironmentVariables["RTXQS_HIDE_BORDER"] = hideBorder ? "1" : "0";
                lock (gate) { worker = process; state = State.Starting; failed = false; }
                process.OutputDataReceived += delegate(object sender, DataReceivedEventArgs e)
                {
                    lock (gate)
                    {
                        if (worker != process) return;
                        string line = e.Data;
                        if (line == null || line.StartsWith("error"))
                        {
                            if (!failed) { state = line == null ? State.Stopped : State.CaptureError; detail = line == null ? null : line.Substring(5).Trim(); }
                            failed = true;
                        }
                        else if (line == "waiting") state = State.Waiting;
                        else if (line.StartsWith("capture ")) state = State.Capturing;
                        else if (line == "unavailable") state = State.Unavailable;
                        else if (line.StartsWith("output ")) outputFps = line.Substring(7);
                        else if (line.StartsWith("border ")) borderUnavailable = line == "border unavailable";
                        else if (line.StartsWith("frames "))
                        {
                            string[] counts = line.Split(' ');
                            if (counts.Length == 3)
                            {
                                state = counts[2] != "0" ? State.Active :
                                    (counts[1] != "0" && requested != null && requested.StartsWith("fps ") ? State.Original : State.Still);
                                lastSample = DateTime.Now.ToString("HH:mm:ss");
                                sourceCount = counts[1]; generatedCount = counts[2];
                            }
                        }
                    }
                };
                process.Start();
                process.BeginOutputReadLine();
            }
            catch (Exception ex)
            {
                Stop();
                requested = mode;
                borderRequested = hideBorder;
                nextAttempt = Math.Max(nextAttempt, now + 5000);
                lock (gate) { failed = true; state = State.Error; detail = ex.Message; }
            }
        }

        private void Stop()
        {
            Process process;
            lock (gate)
            {
                process = worker; worker = null; requested = null; failed = false; state = State.Off; lastSample = null; outputFps = null;
                borderUnavailable = false;
            }
            if (process == null) return;
            try
            {
                if (!process.HasExited)
                {
                    process.StandardInput.Close();
                    if (!process.WaitForExit(1500)) process.Kill();
                }
            }
            catch (InvalidOperationException) { }
            finally { process.Dispose(); }
        }
        public void Dispose() { Stop(); }
    }
}
