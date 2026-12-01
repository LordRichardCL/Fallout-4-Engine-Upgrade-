using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace FERS.Core.Ghidra;

public enum AnalysisMode
{
    /// <summary>Ghidra's default analyzers.</summary>
    Full,
    /// <summary>Ghidra's defaults minus the analyzers in <see cref="GhidraCommands.LeanAnalysisOptions"/>.</summary>
    Lean
}

public sealed class ExportOptions
{
    /// <summary>Which Ghidra analyzers run in step 1.</summary>
    public AnalysisMode AnalysisMode { get; set; } = AnalysisMode.Full;

    /// <summary>Run the decompiler for every function during export.</summary>
    public bool Decompile { get; set; } = true;

    /// <summary>Per-function decompiler timeout in seconds.</summary>
    public int DecompileTimeoutSeconds { get; set; } = 60;

    /// <summary>Also write Decompiled/*.c and Assembly/*.asm.txt (slow and large for Fallout4.exe).</summary>
    public bool WritePerFunctionFiles { get; set; }

    /// <summary>Stop after this many functions (0 = all). Useful for smoke tests.</summary>
    public int MaxFunctions { get; set; }

    /// <summary>Java heap for Ghidra in GB (0 = auto, see <see cref="GhidraMemory"/>).</summary>
    public int MaxMemoryGigabytes { get; set; }

    /// <summary>Skip import + auto-analysis when the Ghidra project already holds a saved analysis of this executable.</summary>
    public bool ReuseSavedAnalysis { get; set; } = true;

    /// <summary>Interval of "still running" lines while Ghidra works (null = none).</summary>
    public TimeSpan? Heartbeat { get; set; } = TimeSpan.FromMinutes(5);
}

public static class GhidraCommands
{
    // Java scripts: they run on every Ghidra version with no Python setup. From Ghidra 12, .py scripts need PyGhidra
    // or the optional Jython extension ("Ghidra was not started with PyGhidra. Python is not available").
    public const string ExportScript = "FERS_Export.java";
    public const string DecompileOneScript = "FERS_DecompileOne.java";

    /// <summary>Arguments for analyzeHeadless: import + auto-analysis + FERS export.</summary>
    public static IReadOnlyList<string> Analyze(
        string projectDir, string projectName, string executablePath,
        string scriptDir, string reportDir, ExportOptions options, string? logPath = null)
    {
        var args = new List<string>
        {
            projectDir, projectName,
            "-import", executablePath,
            "-overwrite",
            "-scriptPath", scriptDir,
            "-postScript", ExportScript, reportDir,
            $"decompile={(options.Decompile ? 1 : 0)}",
            $"decompile_timeout={Math.Max(1, options.DecompileTimeoutSeconds)}",
            $"files={(options.WritePerFunctionFiles ? 1 : 0)}",
            $"max_functions={Math.Max(0, options.MaxFunctions)}"
        };
        if (logPath is not null) args.AddRange(new[] { "-log", logPath });
        return args;
    }

    public const string AnalysisOptionsScript = "FERS_AnalysisOptions.java";

    /// <summary>
    /// Analyzers switched off by the lighter analysis (names as listed by Ghidra 12.2 for an x86-64 PE; the pre-script
    /// stops the run if a name does not exist, so a rename can never be ignored silently):
    ///   Decompiler Parameter ID: decompiles every function during analysis to infer parameters. It is the source of
    ///     the DecompileCallback warnings in Fallout4.exe analysis logs and the slowest, most memory-hungry analyzer.
    ///     Cost: parameter lists and signatures stay closer to Ghidra's basic guesses.
    ///   Create Address Tables: scans data for tables of code pointers; it is in the first out-of-memory stack trace
    ///     seen on Fallout4.exe. Cost: some function-pointer tables are not marked (RTTI vtables are found separately).
    /// </summary>
    public static readonly IReadOnlyList<string> LeanAnalysisOptions = new[]
    {
        "Decompiler Parameter ID=false",
        "Create Address Tables=false",
    };

    /// <summary>Step 1 of an analysis: import + auto-analysis, saved to the Ghidra project.</summary>
    public static IReadOnlyList<string> ImportAndAnalyze(string projectDir, string projectName, string executablePath,
        string? logPath = null, AnalysisMode mode = AnalysisMode.Full, string? scriptDir = null)
    {
        var args = new List<string> { projectDir, projectName, "-import", executablePath, "-overwrite" };
        if (mode == AnalysisMode.Lean)
        {
            if (scriptDir is null) throw new ArgumentException("The lighter analysis needs the GhidraScripts folder.", nameof(scriptDir));
            args.AddRange(new[] { "-scriptPath", scriptDir, "-preScript", AnalysisOptionsScript });
            args.AddRange(LeanAnalysisOptions);
        }
        if (logPath is not null) args.AddRange(new[] { "-log", logPath });
        return args;
    }

    /// <summary>Step 2: FERS export from the saved, already-analysed program (read-only, no analysis).</summary>
    public static IReadOnlyList<string> ExportSaved(string projectDir, string projectName, string programName,
        string scriptDir, string reportDir, ExportOptions options, string? logPath = null, string? resumeKey = null)
    {
        var args = new List<string>
        {
            projectDir, projectName,
            "-process", programName,
            "-noanalysis", "-readOnly",
            "-scriptPath", scriptDir,
            "-postScript", ExportScript, reportDir,
            $"decompile={(options.Decompile ? 1 : 0)}",
            $"decompile_timeout={Math.Max(1, options.DecompileTimeoutSeconds)}",
            $"files={(options.WritePerFunctionFiles ? 1 : 0)}",
            $"max_functions={Math.Max(0, options.MaxFunctions)}"
        };
        if (!string.IsNullOrEmpty(resumeKey)) args.Add("resume_key=" + resumeKey);
        if (logPath is not null) args.AddRange(new[] { "-log", logPath });
        return args;
    }

    /// <summary>Arguments for decompiling one function from the existing project, read-only.</summary>
    public static IReadOnlyList<string> DecompileOne(
        string projectDir, string projectName, string programName,
        string scriptDir, long entry, string outputJson, int timeoutSeconds)
    {
        return new List<string>
        {
            projectDir, projectName,
            "-process", programName,
            "-noanalysis", "-readOnly",
            "-scriptPath", scriptDir,
            "-postScript", DecompileOneScript, entry.ToString("x"), outputJson,
            Math.Max(1, timeoutSeconds).ToString()
        };
    }

    /// <summary>
    /// Builds a ProcessStartInfo. Windows batch launchers (analyzeHeadless.bat) go through cmd.exe;
    /// the Unix shell launcher is executed directly.
    /// </summary>
    public static ProcessStartInfo CreateStartInfo(string launcher, IReadOnlyList<string> args)
    {
        var psi = new ProcessStartInfo
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
            WorkingDirectory = Path.GetDirectoryName(Path.GetFullPath(launcher))!
        };

        if (IsBatchLauncher(launcher))
        {
            psi.FileName = "cmd.exe";
            psi.Arguments = BuildCmdArguments(launcher, args);
        }
        else
        {
            psi.FileName = launcher;
            foreach (var a in args) psi.ArgumentList.Add(a);
        }
        return psi;
    }

    public static bool IsBatchLauncher(string launcher) =>
        launcher.EndsWith(".bat", StringComparison.OrdinalIgnoreCase) || launcher.EndsWith(".cmd", StringComparison.OrdinalIgnoreCase);

    /// <summary>cmd.exe /s /c "…": the outer quotes are stripped and the rest is run verbatim.</summary>
    public static string BuildCmdArguments(string launcher, IReadOnlyList<string> args)
    {
        foreach (var a in args.Prepend(launcher))
        {
            if (a.Contains('"'))
                throw new ArgumentException($"Argument contains a double quote, which cmd.exe cannot pass safely: {a}");
        }
        var command = string.Join(" ", args.Prepend(launcher).Select(a => "\"" + a + "\""));
        return "/d /s /c \"" + command + "\"";
    }
}

public static class GhidraRunner
{
    /// <summary>
    /// Runs a Ghidra headless command, streaming each output line. Cancelling kills the whole process tree.
    /// Returns the process exit code.
    /// </summary>
    public static async Task<int> RunAsync(string launcher, IReadOnlyList<string> args,
        Action<string> onOutput, CancellationToken cancellationToken = default, int maxMemoryGigabytes = 0,
        TimeSpan? heartbeat = null)
    {
        if (!File.Exists(launcher)) throw new FileNotFoundException("Ghidra launcher not found.", launcher);
        if (GhidraCommands.IsBatchLauncher(launcher)) args = BatchArgumentGuard.Prepare(args, onOutput);

        var startInfo = GhidraCommands.CreateStartInfo(launcher, args);
        var heap = GhidraMemory.Resolve(maxMemoryGigabytes);
        if (GhidraMemory.LauncherSupportsMaxMemory(launcher))
        {
            startInfo.Environment[GhidraMemory.EnvironmentVariable] = heap + "G";
            onOutput($"Ghidra Java heap: {heap} GB" + (maxMemoryGigabytes > 0 ? "." :
                $" (auto: 60% of {GhidraMemory.PhysicalMemoryBytes() / (1024L * 1024 * 1024)} GB RAM)."));
        }
        else
        {
            onOutput("WARNING: this Ghidra launcher has a fixed 2 GB Java heap (no GHIDRA_HEADLESS_MAXMEM support, " +
                     "Ghidra older than 12). Fallout4.exe needs more: use Ghidra 12 or later, or edit MAXMEM in analyzeHeadless.");
        }

        using var process = new Process { StartInfo = startInfo };
        var lastOutput = DateTime.UtcNow;
        process.OutputDataReceived += (_, e) => { if (e.Data is not null) { lastOutput = DateTime.UtcNow; onOutput(e.Data); } };
        process.ErrorDataReceived += (_, e) => { if (e.Data is not null) { lastOutput = DateTime.UtcNow; onOutput("[stderr] " + e.Data); } };

        var started = DateTime.Now;
        process.Start();
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();

        // Cancelling (Cancel button, or closing FERS) kills Ghidra immediately, on the cancelling thread.
        using var killOnCancel = cancellationToken.Register(() =>
        {
            try { process.Kill(entireProcessTree: true); } catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception) { }
        });

        using var heartbeatStop = new CancellationTokenSource();
        var heartbeatTask = heartbeat is { } interval && interval > TimeSpan.Zero
            ? GhidraHeartbeat.RunAsync(interval, started, () => lastOutput, onOutput, heartbeatStop.Token)
            : Task.CompletedTask;

        try
        {
            await process.WaitForExitAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
            throw;
        }
        finally
        {
            heartbeatStop.Cancel();
            try { await heartbeatTask.ConfigureAwait(false); } catch (OperationCanceledException) { }
        }
        // Ensure redirected output has been fully drained.
        process.WaitForExit();
        return process.ExitCode;
    }
}

public sealed record DecompileResult(long Entry, string Status, string? Pseudocode, string? Error, string? Signature);

public static class SingleFunctionDecompiler
{
    public static async Task<DecompileResult> RunAsync(string launcher, string projectDir, string projectName,
        string programName, string scriptDir, long entry, int timeoutSeconds, string tempDir,
        Action<string> onOutput, CancellationToken cancellationToken = default, int maxMemoryGigabytes = 0)
    {
        Directory.CreateDirectory(tempDir);
        var outJson = Path.Combine(tempDir, $"decompile_{entry:x}_{Guid.NewGuid():N}.json");
        try
        {
            var args = GhidraCommands.DecompileOne(projectDir, projectName, programName, scriptDir, entry, outJson, timeoutSeconds);
            var exit = await GhidraRunner.RunAsync(launcher, args, onOutput, cancellationToken, maxMemoryGigabytes).ConfigureAwait(false);
            if (!File.Exists(outJson))
                return new DecompileResult(entry, "failed", null,
                    $"Ghidra exited with code {exit} without producing a result. Is the project open in the Ghidra GUI (project lock)?", null);

            using var doc = JsonDocument.Parse(await File.ReadAllTextAsync(outJson, cancellationToken).ConfigureAwait(false));
            var root = doc.RootElement;
            static string? Str(JsonElement e, string name) =>
                e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
            return new DecompileResult(entry, Str(root, "status") ?? "failed", Str(root, "pseudocode"),
                Str(root, "error"), Str(root, "signature"));
        }
        finally
        {
            if (File.Exists(outJson)) File.Delete(outJson);
        }
    }
}

public static class ScriptLocator
{
    /// <summary>Finds the GhidraScripts folder beside the app, or walks up from it (development builds).</summary>
    public static string? Find(string startDirectory)
    {
        var dir = new DirectoryInfo(startDirectory);
        while (dir is not null)
        {
            var candidate = Path.Combine(dir.FullName, "GhidraScripts");
            if (File.Exists(Path.Combine(candidate, GhidraCommands.ExportScript))) return candidate;
            dir = dir.Parent;
        }
        return null;
    }
}
