namespace FERS.Core.Ghidra;

/// <summary>
/// Java heap for headless Ghidra. analyzeHeadless defaults to 2 GB, which is too small for Fallout4.exe: auto-analysis
/// aborts with "java.lang.OutOfMemoryError: Java heap space" after hours.
///
/// Ghidra 12.x launchers read GHIDRA_HEADLESS_MAXMEM (support\analyzeHeadless.bat and support/analyzeHeadless at tag
/// Ghidra_12.2_build: <c>if not defined GHIDRA_HEADLESS_MAXMEM set "GHIDRA_HEADLESS_MAXMEM=%GHIDRA_MAXMEM%"</c>).
/// Older launchers hard-code <c>set MAXMEM=2G</c>, so FERS checks the launcher text and warns instead of guessing.
/// </summary>
public static class GhidraMemory
{
    public const string EnvironmentVariable = "GHIDRA_HEADLESS_MAXMEM";
    public const int MinimumGigabytes = 2;

    /// <summary>Auto: 60 % of physical memory, between 4 and 32 GB (whole GB).</summary>
    public static int AutoGigabytes(long physicalBytes)
    {
        var gb = physicalBytes / (1024L * 1024 * 1024);
        if (gb <= 0) return 4;
        return (int)Math.Clamp(gb * 6 / 10, 4, 32);
    }

    public static long PhysicalMemoryBytes() => GC.GetGCMemoryInfo().TotalAvailableMemoryBytes;

    /// <summary>The heap to use: an explicit value, or auto when <paramref name="requestedGigabytes"/> is 0.</summary>
    public static int Resolve(int requestedGigabytes) =>
        requestedGigabytes > 0 ? Math.Max(MinimumGigabytes, requestedGigabytes) : AutoGigabytes(PhysicalMemoryBytes());

    /// <summary>True if this launcher honours GHIDRA_HEADLESS_MAXMEM (Ghidra 12.x and later).</summary>
    public static bool LauncherSupportsMaxMemory(string launcher)
    {
        try { return File.ReadAllText(launcher).Contains(EnvironmentVariable, StringComparison.Ordinal); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
    }
}
