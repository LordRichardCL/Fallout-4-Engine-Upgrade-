using FERS.Core.Analysis;
using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Pe;
using FERS.Core.Workspace;
using Xunit;

namespace FERS.Core.Tests;

public class PeImageTests
{
    [Fact]
    public void Reads_headers_sections_and_version()
    {
        var pe = PeImage.Read(new MemoryStream(Fixtures.BuildPe(new Version(1, 10, 163, 0))));
        Assert.True(pe.Is64Bit);
        Assert.Equal("x64", pe.MachineName);
        Assert.Equal(0x140000000UL, pe.ImageBase);
        Assert.Equal(0x1000u, pe.EntryPointRva);
        Assert.Equal(new[] { ".text", ".rsrc" }, pe.Sections.Select(s => s.Name));
        Assert.Equal("R-X", pe.Sections[0].Flags);
        Assert.Equal(new Version(1, 10, 163, 0), pe.FileVersion);
        Assert.False(pe.HasSteamStubSection);
    }

    [Fact]
    public void Detects_steamstub_bind_section()
    {
        var pe = PeImage.Read(new MemoryStream(Fixtures.BuildPe(null, withBindSection: true)));
        Assert.True(pe.HasSteamStubSection);
        Assert.Null(pe.FileVersion);
    }

    [Fact]
    public void Rejects_non_pe()
    {
        Assert.Throws<InvalidDataException>(() => PeImage.Read(new MemoryStream(new byte[256])));
    }
}

public class TargetIdentifierTests
{
    private static PeImage Pe(Version? v) => PeImage.Read(new MemoryStream(Fixtures.BuildPe(v)));

    [Fact]
    public void Old_gen_by_version_resource_is_marked_unverified()
    {
        var id = TargetIdentifier.Identify("Fallout4.exe", "AA", Pe(new Version(1, 10, 163, 0)), new BuildCatalog());
        Assert.Equal(TargetGeneration.OldGen, id.Generation);
        Assert.False(id.HashVerified);
        Assert.Contains("version resource only", id.Label);
    }

    [Theory]
    [InlineData(1, 10, 980)]
    [InlineData(1, 10, 984)]
    [InlineData(1, 11, 137)]
    public void Next_gen_by_version_resource(int a, int b, int c)
    {
        var id = TargetIdentifier.Identify("Fallout4.exe", "AA", Pe(new Version(a, b, c, 0)), new BuildCatalog());
        Assert.Equal(TargetGeneration.NextGen, id.Generation);
        Assert.False(id.HashVerified);
    }

    [Fact]
    public void Intermediate_old_builds_are_not_claimed_as_supported()
    {
        var id = TargetIdentifier.Identify("Fallout4.exe", "AA", Pe(new Version(1, 10, 138, 0)), new BuildCatalog());
        Assert.Equal(TargetGeneration.Unknown, id.Generation);
    }

    [Fact]
    public void Registered_hash_wins_and_is_verified()
    {
        var catalog = new BuildCatalog();
        catalog.Register(new KnownBuild { Sha256 = "abc123", Label = "My OG build", Generation = TargetGeneration.OldGen });
        var id = TargetIdentifier.Identify("Fallout4.exe", "ABC123", Pe(null), catalog);
        Assert.True(id.HashVerified);
        Assert.Equal("My OG build", id.Label);
    }

    [Fact]
    public void Catalog_round_trips()
    {
        using var tmp = new TempDir();
        var path = tmp.Combine("known-builds.json");
        var catalog = new BuildCatalog();
        catalog.Register(new KnownBuild { Sha256 = "ff", Label = "NG", Generation = TargetGeneration.NextGen });
        catalog.Save(path);
        var loaded = BuildCatalog.Load(path);
        Assert.Equal(TargetGeneration.NextGen, loaded.Find("FF")!.Generation);
    }
}

public class ReadOnlyCopyTests
{
    [Fact]
    public void Copy_is_read_only_identical_and_original_untouched()
    {
        using var tmp = new TempDir();
        var src = tmp.Combine("Fallout4.exe");
        File.WriteAllBytes(src, Fixtures.BuildPe(new Version(1, 10, 163, 0)));
        var srcWrite = File.GetLastWriteTimeUtc(src);
        var sha = TargetIdentifier.ComputeSha256(src);

        var dst = tmp.Combine("ws", "Targets", "p", "Fallout4.exe");
        Assert.True(ReadOnlyCopy.Ensure(src, dst, sha));
        Assert.True(File.GetAttributes(dst).HasFlag(FileAttributes.ReadOnly));
        Assert.Equal(sha, TargetIdentifier.ComputeSha256(dst));
        Assert.Equal(srcWrite, File.GetLastWriteTimeUtc(src));
        Assert.False(File.GetAttributes(src).HasFlag(FileAttributes.ReadOnly));

        // Second call verifies instead of copying again.
        Assert.False(ReadOnlyCopy.Ensure(src, dst, sha));
    }

    [Fact]
    public void Refuses_to_use_original_as_working_copy()
    {
        using var tmp = new TempDir();
        var src = tmp.Combine("Fallout4.exe");
        File.WriteAllBytes(src, new byte[] { 1 });
        Assert.Throws<InvalidOperationException>(() => ReadOnlyCopy.Ensure(src, src, "x"));
    }

    [Fact]
    public void Wrong_expected_hash_is_detected()
    {
        using var tmp = new TempDir();
        var src = tmp.Combine("a.exe");
        File.WriteAllBytes(src, new byte[] { 1, 2, 3 });
        Assert.Throws<IOException>(() => ReadOnlyCopy.Ensure(src, tmp.Combine("b", "a.exe"), "00"));
    }
}

public class GhidraCommandTests
{
    [Fact]
    public void Analyze_arguments_import_working_copy_and_pass_options()
    {
        var args = GhidraCommands.Analyze(@"C:\ws\GhidraProjects", "Fallout4_ABC", @"C:\ws\Targets\Fallout4.exe",
            @"C:\FERS\GhidraScripts", @"C:\ws\Reports\Fallout4_ABC",
            new ExportOptions { Decompile = false, DecompileTimeoutSeconds = 90, WritePerFunctionFiles = true });
        Assert.Equal(@"C:\ws\GhidraProjects", args[0]);
        Assert.Equal("Fallout4_ABC", args[1]);
        Assert.Equal(@"C:\ws\Targets\Fallout4.exe", args[args.ToList().IndexOf("-import") + 1]);
        var post = args.ToList().IndexOf("-postScript");
        Assert.Equal("FERS_Export.java", args[post + 1]);
        Assert.Equal(@"C:\ws\Reports\Fallout4_ABC", args[post + 2]);
        Assert.Contains("decompile=0", args);
        Assert.Contains("decompile_timeout=90", args);
        Assert.Contains("files=1", args);
    }

    [Fact]
    public void Decompile_one_is_read_only_and_skips_analysis()
    {
        var args = GhidraCommands.DecompileOne("p", "n", "Fallout4.exe", "s", 0x1400010A0, "out.json", 300);
        Assert.Contains("-readOnly", args);
        Assert.Contains("-noanalysis", args);
        Assert.Contains("1400010a0", args);
        Assert.DoesNotContain("-import", args);
    }

    [Fact]
    public void Cmd_arguments_quote_every_token()
    {
        var text = GhidraCommands.BuildCmdArguments(@"C:\Program Files\ghidra\support\analyzeHeadless.bat",
            new[] { @"D:\My Workspace", "x=1" });
        Assert.Equal("/d /s /c \"\"C:\\Program Files\\ghidra\\support\\analyzeHeadless.bat\" \"D:\\My Workspace\" \"x=1\"\"", text);
    }

    [Fact]
    public void Cmd_arguments_reject_embedded_quotes()
    {
        Assert.Throws<ArgumentException>(() => GhidraCommands.BuildCmdArguments("a.bat", new[] { "bad\"arg" }));
    }
}

public class ConfidenceTests
{
    [Fact]
    public void Stripped_default_function_is_low()
    {
        var (level, reasons) = ConfidenceRules.Evaluate("DEFAULT", "DEFAULT", "complete", false);
        Assert.Equal(ConfidenceRules.Low, level);
        Assert.Contains(reasons, r => r.Contains("Default generated name"));
    }

    [Fact]
    public void Imported_symbols_with_decompilation_is_high()
    {
        Assert.Equal(ConfidenceRules.High, ConfidenceRules.Evaluate("IMPORTED", "IMPORTED", "complete", false).Level);
    }

    [Fact]
    public void Failed_decompile_lowers_confidence()
    {
        Assert.Equal(ConfidenceRules.Medium, ConfidenceRules.Evaluate("IMPORTED", "IMPORTED", "failed", false).Level);
    }
}

public class HexTests
{
    [Theory]
    [InlineData("0x1400010A0", 0x1400010A0)]
    [InlineData("1400010a0", 0x1400010A0)]
    [InlineData("14000`10a0", 0x1400010A0)]
    public void Parses(string text, long expected)
    {
        Assert.True(Hex.TryParse(text, out var v));
        Assert.Equal(expected, v);
    }

    [Theory]
    [InlineData("register")]
    [InlineData("")]
    [InlineData("0x")]
    public void Rejects(string text) => Assert.False(Hex.TryParse(text, out _));
}

public class ConfidenceThresholdTests
{
    [Fact]
    public void Inferred_signature_alone_does_not_raise_a_stripped_function()
    {
        Assert.Equal(ConfidenceRules.Low, ConfidenceRules.Evaluate("DEFAULT", "ANALYSIS", "complete", false).Level);
    }

    [Fact]
    public void Analyzer_name_and_signature_is_medium()
    {
        Assert.Equal(ConfidenceRules.Medium, ConfidenceRules.Evaluate("ANALYSIS", "ANALYSIS", "complete", false).Level);
    }
}
