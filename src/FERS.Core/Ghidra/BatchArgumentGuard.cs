using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace FERS.Core.Ghidra;

/// <summary>
/// Ghidra's Windows launcher (support\launch.bat, 11.x) copies each argument into a parenthesised IF block
/// WITHOUT quotes (<c>set CLASSNAME=%~1</c>), and cmd.exe expands every branch of that block for every argument.
/// So a ')' in any argument closes the block early. A path like <c>…\FERS-win-x64 (1)\GhidraScripts</c> then fails
/// with "\GhidraScripts was unexpected at this time" and Ghidra exits with 255. '!' (delayed expansion), '%', '^',
/// '&amp;', '|', '&lt;' and '&gt;' are mangled or executed the same way.
///
/// Before a batch launch, every argument is made safe, or the launch is refused with an explanation:
///   1. -scriptPath folders are copied to a safe staging folder (they are read-only inputs);
///   2. other paths use their Windows 8.3 short name when the volume has one (e.g. FERS-W~1);
///   3. otherwise a <see cref="GhidraLaunchException"/> names the path and the character.
/// </summary>
public static class BatchArgumentGuard
{
    private static readonly char[] Unsafe = { '(', ')', '!', '%', '^', '&', '|', '<', '>' };

    public static char? FirstUnsafeCharacter(string argument)
    {
        var i = argument.IndexOfAny(Unsafe);
        return i < 0 ? null : argument[i];
    }

    public static bool IsSafe(string argument) => FirstUnsafeCharacter(argument) is null;

    /// <param name="shortPath">8.3 name lookup (Windows: GetShortPathNameW); null result = unavailable.</param>
    /// <param name="stagingRoots">candidate parent folders for staged script copies, tried in order.</param>
    public static IReadOnlyList<string> Prepare(IReadOnlyList<string> args, Action<string> log,
        Func<string, string?>? shortPath = null, IEnumerable<string>? stagingRoots = null)
    {
        shortPath ??= WindowsShortPath;
        var result = new List<string>(args.Count);
        for (var i = 0; i < args.Count; i++)
        {
            var arg = args[i];
            if (IsSafe(arg)) { result.Add(arg); continue; }

            string? replacement = null;
            if (i > 0 && args[i - 1] == "-scriptPath" && Directory.Exists(arg))
            {
                replacement = StageScripts(arg, stagingRoots ?? DefaultStagingRoots());
                if (replacement is not null)
                    log($"Ghidra scripts copied to {replacement}: the original folder contains '{FirstUnsafeCharacter(arg)}', " +
                        "which Ghidra's launch.bat cannot pass.");
            }
            replacement ??= ShortPathOf(arg, shortPath);
            if (replacement is not null && IsSafe(replacement))
            {
                if (!(i > 0 && args[i - 1] == "-scriptPath"))
                    log($"Using the short path {replacement} for {arg} (Ghidra's launch.bat cannot pass '{FirstUnsafeCharacter(arg)}').");
                result.Add(replacement);
                continue;
            }
            throw new GhidraLaunchException(
                $"This path contains '{FirstUnsafeCharacter(arg)}', which Ghidra's launch.bat cannot handle: {arg}\n" +
                "Rename or move the folder so its path has none of these characters: ( ) ! % ^ & | < >  " +
                "(for example, rename \"FERS-win-x64 (1)\" to \"FERS\"), then try again.");
        }
        return result;
    }

    /// <summary>Short path of an existing file/folder, or of a not-yet-existing file in an existing folder.</summary>
    private static string? ShortPathOf(string path, Func<string, string?> shortPath)
    {
        if (File.Exists(path) || Directory.Exists(path)) return shortPath(path);
        var parent = Path.GetDirectoryName(path);
        if (string.IsNullOrEmpty(parent) || !Directory.Exists(parent)) return null;
        var shortParent = shortPath(parent);
        return shortParent is null ? null : Path.Combine(shortParent, Path.GetFileName(path));
    }

    private static IEnumerable<string> DefaultStagingRoots()
    {
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (!string.IsNullOrEmpty(local)) yield return Path.Combine(local, "FERS");
        yield return Path.Combine(Path.GetTempPath(), "FERS");
        if (OperatingSystem.IsWindows())
            yield return Path.Combine(Path.GetPathRoot(Environment.SystemDirectory) ?? @"C:\", "FERS-staging");
    }

    /// <summary>Copies the scripts to &lt;root&gt;\GhidraScripts-&lt;hash of source path&gt;; refreshed on every launch.</summary>
    private static string? StageScripts(string source, IEnumerable<string> roots)
    {
        var hash = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(Path.GetFullPath(source).ToUpperInvariant())))[..12];
        foreach (var root in roots)
        {
            var target = Path.Combine(root, "GhidraScripts-" + hash);
            if (!IsSafe(target)) continue;
            try
            {
                CopyDirectory(source, target);
                return target;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        }
        return null;
    }

    private static void CopyDirectory(string source, string target)
    {
        Directory.CreateDirectory(target);
        foreach (var file in Directory.GetFiles(source))
            File.Copy(file, Path.Combine(target, Path.GetFileName(file)), overwrite: true);
        foreach (var dir in Directory.GetDirectories(source))
        {
            var name = Path.GetFileName(dir);
            if (name.Equals("__pycache__", StringComparison.OrdinalIgnoreCase)) continue;
            CopyDirectory(dir, Path.Combine(target, name));
        }
    }

    private static string? WindowsShortPath(string path)
    {
        if (!OperatingSystem.IsWindows()) return null;
        var buffer = new StringBuilder(1024);
        var n = GetShortPathNameW(path, buffer, buffer.Capacity);
        return n == 0 || n >= buffer.Capacity ? null : buffer.ToString();
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint GetShortPathNameW(string longPath, StringBuilder shortPath, int bufferLength);
}

public sealed class GhidraLaunchException : InvalidOperationException
{
    public GhidraLaunchException(string message) : base(message) { }
}
