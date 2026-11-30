using System.Diagnostics;
using System.Globalization;

namespace FERS.Core.Ghidra;

/// <summary>
/// "Still running" lines while Ghidra works. Ghidra's analyzers are silent for an hour or more on Fallout4.exe,
/// so the log alone cannot tell a busy analysis from a stuck one. Each line reports elapsed time, the time since
/// Ghidra's last output, and the Java process's memory and CPU use. A Java process that uses almost no CPU for
/// three intervals in a row is reported as possibly stuck.
/// </summary>
public static class GhidraHeartbeat
{
    public const double IdleCores = 0.02;
    public const int IdleIntervalsBeforeWarning = 3;

    public static async Task RunAsync(TimeSpan interval, DateTime processStarted, Func<DateTime> lastOutputUtc,
        Action<string> log, CancellationToken cancellationToken)
    {
        using var timer = new PeriodicTimer(interval);
        TimeSpan? previousCpu = null;
        var idleIntervals = 0;
        while (await timer.WaitForNextTickAsync(cancellationToken).ConfigureAwait(false))
        {
            var java = FindJava(processStarted);
            long? memory = null;
            double? cores = null;
            if (java is not null)
            {
                try
                {
                    java.Refresh();
                    memory = java.WorkingSet64;
                    var cpu = java.TotalProcessorTime;
                    if (previousCpu is { } before) cores = (cpu - before).TotalSeconds / interval.TotalSeconds;
                    previousCpu = cpu;
                }
                catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception or NotSupportedException) { }
                finally { java.Dispose(); }
            }

            log(Format(DateTime.Now - processStarted, DateTime.UtcNow - lastOutputUtc(), memory, cores));
            idleIntervals = cores is { } c && c < IdleCores ? idleIntervals + 1 : 0;
            if (idleIntervals == IdleIntervalsBeforeWarning)
                log(IdleWarning(TimeSpan.FromTicks(interval.Ticks * IdleIntervalsBeforeWarning)));
        }
    }

    public static string Format(TimeSpan elapsed, TimeSpan sinceOutput, long? javaMemoryBytes, double? javaCores)
    {
        var text = $"Ghidra still running: {Duration(elapsed)} elapsed, last Ghidra output {Duration(sinceOutput)} ago";
        if (javaMemoryBytes is { } bytes)
        {
            text += string.Format(CultureInfo.InvariantCulture, "; Java using {0:0.0} GB memory", bytes / (1024.0 * 1024 * 1024));
            if (javaCores is { } cores) text += string.Format(CultureInfo.InvariantCulture, ", {0:0.0} CPU cores busy", cores);
        }
        return text + ".";
    }

    public static string IdleWarning(TimeSpan idleFor) =>
        $"WARNING: Ghidra's Java process has used almost no CPU for {Duration(idleFor)}. It may be stuck. " +
        "Check java.exe in Task Manager; if it stays at 0% CPU, press Cancel and run the analysis again.";

    public static string Duration(TimeSpan t)
    {
        if (t < TimeSpan.Zero) t = TimeSpan.Zero;
        if (t.TotalHours >= 1) return $"{(int)t.TotalHours}h {t.Minutes:00}m";
        if (t.TotalMinutes >= 1) return $"{(int)t.TotalMinutes}m {t.Seconds:00}s";
        return $"{t.Seconds}s";
    }

    /// <summary>The Java process Ghidra's launcher started: the largest java/javaw started after our process.</summary>
    private static Process? FindJava(DateTime processStarted)
    {
        Process? best = null;
        foreach (var name in new[] { "java", "javaw" })
        {
            foreach (var p in Process.GetProcessesByName(name))
            {
                try
                {
                    if (p.StartTime >= processStarted.AddSeconds(-5) && (best is null || p.WorkingSet64 > best.WorkingSet64))
                    {
                        best?.Dispose();
                        best = p;
                        continue;
                    }
                }
                catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception or NotSupportedException) { }
                p.Dispose();
            }
        }
        return best;
    }
}
