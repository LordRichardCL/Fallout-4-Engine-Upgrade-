using FERS.Core.Ghidra;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>
/// Regression for "\GhidraScripts was unexpected at this time" (Ghidra exit code 255) when FERS lives in a folder
/// such as "FERS-win-x64 (1)". Ghidra's launch.bat expands each argument unquoted inside an IF block.
/// </summary>
public class BatchLaunchTests
{
    [Theory]
    [InlineData(@"E:\Tools\FERS-win-x64 (1)\GhidraScripts", ')')]
    [InlineData(@"C:\Users\A!B\x", '!')]
    [InlineData(@"C:\R&D\x", '&')]
    [InlineData(@"C:\100%\x", '%')]
    public void Detects_characters_launch_bat_cannot_pass(string path, char expected)
    {
        Assert.Equal(expected == ')' ? '(' : expected, BatchArgumentGuard.FirstUnsafeCharacter(path));
        Assert.False(BatchArgumentGuard.IsSafe(path));
    }

    [Fact]
    public void Spaces_and_equals_are_fine()
    {
        Assert.True(BatchArgumentGuard.IsSafe(@"E:\Fallout4 Modding support\Fallout Engine Research Suite\Targets\Fallout4.exe"));
        Assert.True(BatchArgumentGuard.IsSafe("decompile_timeout=60"));
    }

    [Fact]
    public void Script_folder_with_parentheses_is_staged_to_a_safe_copy()
    {
        using var tmp = new TempDir();
        var scripts = tmp.Combine("FERS-win-x64 (1)", "GhidraScripts");
        Directory.CreateDirectory(Path.Combine(scripts, "fers_lib"));
        File.WriteAllText(Path.Combine(scripts, GhidraCommands.ExportScript), "# export");
        File.WriteAllText(Path.Combine(scripts, "fers_lib", "util.py"), "# helper");
        var log = new List<string>();

        var args = BatchArgumentGuard.Prepare(new[] { "proj", "-scriptPath", scripts, "-postScript", GhidraCommands.ExportScript },
            log.Add, _ => null, new[] { tmp.Combine("staging") });

        var staged = args[2];
        Assert.True(BatchArgumentGuard.IsSafe(staged));
        Assert.StartsWith(tmp.Combine("staging"), staged);
        Assert.True(File.Exists(Path.Combine(staged, GhidraCommands.ExportScript)));
        Assert.True(File.Exists(Path.Combine(staged, "fers_lib", "util.py")));
        Assert.Equal(new[] { "proj", "-scriptPath" }, args.Take(2));
        Assert.Contains(log, l => l.Contains("Ghidra scripts copied"));
    }

    [Fact]
    public void Other_paths_use_the_short_name_or_are_refused_with_an_explanation()
    {
        using var tmp = new TempDir();
        var dir = tmp.Combine("Work (old)");
        Directory.CreateDirectory(dir);
        var shortDir = tmp.Combine("WORKOL~1");

        var args = BatchArgumentGuard.Prepare(new[] { dir, Path.Combine(dir, "ghidra.log") }, _ => { },
            p => p == dir ? shortDir : null);
        Assert.Equal(new[] { shortDir, Path.Combine(shortDir, "ghidra.log") }, args);

        var ex = Assert.Throws<GhidraLaunchException>(() => BatchArgumentGuard.Prepare(new[] { dir }, _ => { }, _ => null));
        Assert.Contains("Rename or move the folder", ex.Message);
        Assert.Contains(dir, ex.Message);
    }

    /// <summary>
    /// Real cmd.exe: the argument loops of Ghidra 11.4.2's analyzeHeadless.bat and launch.bat (Apache-2.0), unchanged,
    /// with launch.bat stopped right after parsing. Proves the failure exists and that the guard avoids it.
    /// </summary>
    [SkippableFact]
    public async Task Real_cmd_exe_with_ghidra_argument_parsing()
    {
        Skip.IfNot(OperatingSystem.IsWindows(), "needs cmd.exe");
        using var tmp = new TempDir();
        var support = tmp.Combine("ghidra", "support");
        Directory.CreateDirectory(support);
        var launcher = Path.Combine(support, "analyzeHeadless.bat");
        File.WriteAllText(launcher, AnalyzeHeadlessBat);
        File.WriteAllText(Path.Combine(support, "launch.bat"), LaunchBatParseOnly);

        var scripts = tmp.Combine("FERS-win-x64 (1)", "GhidraScripts");
        Directory.CreateDirectory(scripts);
        File.WriteAllText(Path.Combine(scripts, GhidraCommands.ExportScript), "# export");
        var args = new[] { tmp.Combine("proj"), "P", "-scriptPath", scripts, "-postScript", GhidraCommands.ExportScript };

        // Without the guard: exactly the user's failure.
        var raw = new List<string>();
        using (var p = new System.Diagnostics.Process { StartInfo = GhidraCommands.CreateStartInfo(launcher, args) })
        {
            p.OutputDataReceived += (_, e) => { if (e.Data is not null) raw.Add(e.Data); };
            p.ErrorDataReceived += (_, e) => { if (e.Data is not null) raw.Add(e.Data); };
            p.Start(); p.BeginOutputReadLine(); p.BeginErrorReadLine(); await p.WaitForExitAsync(); p.WaitForExit();
        }
        Assert.Contains(raw, l => l.Contains("was unexpected at this time"));

        // Through GhidraRunner (guard applied): every argument arrives intact.
        var output = new List<string>();
        var exit = await GhidraRunner.RunAsync(launcher, args, output.Add);
        Assert.Equal(0, exit);
        var parsed = Assert.Single(output, l => l.StartsWith("FERS_ARGS="));
        Assert.Contains("\"-scriptPath\"", parsed);
        Assert.Contains("GhidraScripts-", parsed);
        Assert.Contains("\"" + GhidraCommands.ExportScript + "\"", parsed);
        Assert.DoesNotContain(output, l => l.Contains("was unexpected"));
    }

    private const string AnalyzeHeadlessBat = """
        @echo off
        setlocal
        set MAXMEM=2G
        set LAUNCH_MODE=fg
        set VMARG_LIST=-XX:ParallelGCThreads=2 -XX:CICompilerCount=2
        set "SCRIPT_DIR=%~dp0"
        setlocal EnableDelayedExpansion
        set params=
        :Loop
        if "%~1" == "" goto cont
        if "%~1" == "-import" (
        	set params=!params! -import
        	for %%f in ("%~2") DO (
        		call set params=!params! "%%~ff"
        	)
        	SHIFT
        ) else (
        	set params=!params! "%~1"
        )
        shift
        goto Loop
        :cont
        setlocal DisableDelayedExpansion
        call "%SCRIPT_DIR%launch.bat" %LAUNCH_MODE% jdk Ghidra-Headless "%MAXMEM%" "%VMARG_LIST%" ghidra.app.util.headless.AnalyzeHeadless %params%
        """;

    private const string LaunchBatParseOnly = """
        @echo off
        setlocal enabledelayedexpansion
        set VMARG_LIST=
        set ARGS=
        set /A INDEX=0
        :shift_loop
        SET ARG=%1
        IF DEFINED ARG (
            set /A INDEX+=1
            if "!INDEX!"=="1" ( set MODE=%~1
            ) else if "!INDEX!"=="2" ( if "%~1" == "jre" (set JAVA_TYPE_ARG=-java_home) else (set JAVA_TYPE_ARG=-jdk_home)
            ) else if "!INDEX!"=="3" ( set APPNAME=%~1
            ) else if "!INDEX!"=="4" ( set MAXMEM=%~1
            ) else if "!INDEX!"=="5" ( if not "%~1"=="" set VMARG_LIST=%~1
            ) else if "!INDEX!"=="6" ( set CLASSNAME=%~1
            ) else set ARGS=!ARGS! "%~1"

            SHIFT
            GOTO shift_loop
        )
        echo FERS_ARGS=!ARGS!
        exit /b 0
        """;
}

public class GhidraMemoryTests
{
    private const long GB = 1024L * 1024 * 1024;

    [Theory]
    [InlineData(8, 4)]      // never below 4
    [InlineData(16, 9)]
    [InlineData(32, 19)]
    [InlineData(128, 32)]   // capped
    public void Auto_heap_is_60_percent_of_ram_clamped(long ramGb, int expected) =>
        Assert.Equal(expected, GhidraMemory.AutoGigabytes(ramGb * GB));

    [Fact]
    public void Explicit_value_wins_with_a_floor() =>
        Assert.Equal(new[] { 12, 2 }, new[] { GhidraMemory.Resolve(12), GhidraMemory.Resolve(1) });

    [Fact]
    public void Detects_launchers_that_honour_the_variable()
    {
        using var tmp = new TempDir();
        // Ghidra 12.2 support\analyzeHeadless.bat line vs. the 11.x hard-coded heap.
        var v12 = tmp.Combine("v12.bat");
        File.WriteAllText(v12, "if not defined GHIDRA_HEADLESS_MAXMEM set \"GHIDRA_HEADLESS_MAXMEM=%GHIDRA_MAXMEM%\"");
        var v11 = tmp.Combine("v11.bat");
        File.WriteAllText(v11, "set MAXMEM=2G");
        Assert.True(GhidraMemory.LauncherSupportsMaxMemory(v12));
        Assert.False(GhidraMemory.LauncherSupportsMaxMemory(v11));
        Assert.False(GhidraMemory.LauncherSupportsMaxMemory(tmp.Combine("missing.bat")));
    }

    [Fact]
    public void Out_of_memory_in_the_last_run_is_explained()
    {
        using var tmp = new TempDir();
        var log = tmp.Combine("ghidra.log");
        File.WriteAllText(log, "REPORT: Processing input files\nERROR Abort due to Headless analyzer error: Java heap space java.lang.OutOfMemoryError: Java heap space\n");
        Assert.Contains("ran out of memory", FERS.Core.Analysis.AnalysisPipeline.ExplainIncompleteExport(log));

        File.AppendAllText(log, "REPORT: Processing input files\nINFO something else failed\n");   // a later run without OOM
        Assert.Contains("metadata.json missing", FERS.Core.Analysis.AnalysisPipeline.ExplainIncompleteExport(log));
        Assert.Contains("metadata.json missing", FERS.Core.Analysis.AnalysisPipeline.ExplainIncompleteExport(tmp.Combine("none.log")));
    }
}

public class HeartbeatAndResumeTests
{
    [Fact]
    public void Heartbeat_line_reports_elapsed_silence_memory_and_cpu()
    {
        var line = GhidraHeartbeat.Format(TimeSpan.FromMinutes(83), TimeSpan.FromMinutes(52), 9L * 1024 * 1024 * 1024 + 900L * 1024 * 1024, 1.04);
        Assert.Equal("Ghidra still running: 1h 23m elapsed, last Ghidra output 52m 00s ago; Java using 9.9 GB memory, 1.0 CPU cores busy.", line);
        Assert.Equal("Ghidra still running: 45s elapsed, last Ghidra output 3s ago.", GhidraHeartbeat.Format(TimeSpan.FromSeconds(45), TimeSpan.FromSeconds(3), null, null));
        Assert.Contains("15m 00s", GhidraHeartbeat.IdleWarning(TimeSpan.FromMinutes(15)));
    }

    [Fact]
    public void Saved_analysis_is_reused_only_for_the_same_executable_launcher_and_existing_project()
    {
        using var tmp = new TempDir();
        var launcher = tmp.Combine("ghidra_12.2", "support", "analyzeHeadless.bat");
        var profile = new FERS.Core.Workspace.AnalysisProfile
        {
            Sha256 = "AA", GhidraProjectDir = tmp.Path, GhidraProjectName = "P",
            AnalysisSavedUtc = DateTime.UtcNow, AnalysisSha256 = "aa", AnalysisLauncher = launcher
        };
        Assert.False(profile.HasReusableAnalysis(launcher));            // project file missing
        File.WriteAllText(tmp.Combine("P.gpr"), "");
        Assert.True(profile.HasReusableAnalysis(launcher));
        Assert.False(profile.HasReusableAnalysis(tmp.Combine("ghidra_11.4.2", "support", "analyzeHeadless.bat")));   // other Ghidra
        profile.Sha256 = "BB";
        Assert.False(profile.HasReusableAnalysis(launcher));            // other executable
        profile.Sha256 = "AA";
        Assert.False(profile.HasReusableAnalysis(launcher, "Lean"));    // saved analysis was full (mode null = full)
        profile.AnalysisMode = "Lean";
        Assert.True(profile.HasReusableAnalysis(launcher, "Lean"));
        Assert.EndsWith("-lean", profile.AnalysisResumeKey);
        profile.Sha256 = "AA"; profile.AnalysisSavedUtc = null;
        Assert.False(profile.HasReusableAnalysis(launcher, "Lean"));    // analysis never finished
        Assert.Null(profile.AnalysisResumeKey);
    }

    [Fact]
    public void Two_step_arguments()
    {
        var a = GhidraCommands.ImportAndAnalyze("pd", "P", "x.exe", "g.log");
        Assert.Equal(new[] { "pd", "P", "-import", "x.exe", "-overwrite", "-log", "g.log" }, a);
        var lean = GhidraCommands.ImportAndAnalyze("pd", "P", "x.exe", null, AnalysisMode.Lean, "s");
        Assert.Equal(new[] { "pd", "P", "-import", "x.exe", "-overwrite", "-scriptPath", "s", "-preScript",
            GhidraCommands.AnalysisOptionsScript, "Decompiler Parameter ID=false", "Create Address Tables=false" }, lean);
        Assert.Throws<ArgumentException>(() => GhidraCommands.ImportAndAnalyze("pd", "P", "x.exe", null, AnalysisMode.Lean));
        Assert.Contains("resume_key=k", GhidraCommands.ExportSaved("pd", "P", "x.exe", "s", "r", new ExportOptions(), null, "k"));
        var e = GhidraCommands.ExportSaved("pd", "P", "x.exe", "s", "r", new ExportOptions());
        Assert.Contains("-noanalysis", e);
        Assert.Contains("-readOnly", e);
        Assert.DoesNotContain("-import", e);
        Assert.Equal(GhidraCommands.ExportScript, e[e.ToList().IndexOf("-postScript") + 1]);
    }
}
