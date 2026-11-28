using System.Text;

namespace FERS.Core.Tests;

internal sealed class TempDir : IDisposable
{
    public TempDir()
    {
        Path = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "fers-tests-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path);
    }

    public string Path { get; }

    public string Combine(params string[] parts) => System.IO.Path.Combine(new[] { Path }.Concat(parts).ToArray());

    public void Dispose()
    {
        try
        {
            foreach (var f in Directory.EnumerateFiles(Path, "*", SearchOption.AllDirectories))
                File.SetAttributes(f, FileAttributes.Normal);
            Directory.Delete(Path, recursive: true);
        }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }
}

internal static class Fixtures
{
    public static string ExportDir =>
        Path.Combine(AppContext.BaseDirectory, "Fixtures", "test_target_export");

    // Entry addresses of known functions in the fixture (from the real Ghidra export).
    public const long ArchiveChecksum = 0x140001000;
    public const long RegisterArchive = 0x140001050;
    public const long Dispatch = 0x1400010A0;
    public const long Main = 0x1400010B0;
    public const long ImageBase = 0x140000000;

    /// <summary>Builds a minimal, valid PE32+ image with a version resource, entirely in memory.</summary>
    public static byte[] BuildPe(Version? fileVersion, bool withBindSection = false, ushort machine = 0x8664)
    {
        var sections = new List<(string Name, byte[] Data, uint Characteristics)>
        {
            (".text", new byte[] { 0xC3 }, 0x60000020)
        };
        if (fileVersion is not null)
        {
            var rsrc = new byte[64];
            BitConverter.GetBytes(0xFEEF04BDu).CopyTo(rsrc, 8);
            BitConverter.GetBytes(0x00010000u).CopyTo(rsrc, 12);
            uint ms = (uint)(fileVersion.Major << 16 | fileVersion.Minor);
            uint ls = (uint)(Math.Max(0, fileVersion.Build) << 16 | Math.Max(0, fileVersion.Revision));
            BitConverter.GetBytes(ms).CopyTo(rsrc, 16);
            BitConverter.GetBytes(ls).CopyTo(rsrc, 20);
            BitConverter.GetBytes(ms).CopyTo(rsrc, 24);
            BitConverter.GetBytes(ls).CopyTo(rsrc, 28);
            sections.Add((".rsrc", rsrc, 0x40000040));
        }
        if (withBindSection) sections.Add((".bind", new byte[] { 0 }, 0x60000020));

        const int peOffset = 0x80;
        const int optionalSize = 240;
        var headersEnd = peOffset + 4 + 20 + optionalSize + 40 * sections.Count;
        var fileAlign = 0x200;
        var rawPointer = (headersEnd + fileAlign - 1) / fileAlign * fileAlign;

        using var ms2 = new MemoryStream();
        using var w = new BinaryWriter(ms2, Encoding.ASCII);
        w.Write((ushort)0x5A4D);
        ms2.Position = 0x3C; w.Write(peOffset);
        ms2.Position = peOffset;
        w.Write(0x00004550u);
        w.Write(machine);
        w.Write((ushort)sections.Count);
        w.Write(0x5F000000u); // timestamp
        w.Write(0u); w.Write(0u);
        w.Write((ushort)optionalSize);
        w.Write((ushort)0x0022);
        var opt = ms2.Position;
        w.Write((ushort)0x20B);
        ms2.Position = opt + 16; w.Write(0x1000u);           // entry RVA
        ms2.Position = opt + 24; w.Write(0x140000000UL);     // image base
        ms2.Position = opt + 56; w.Write(0x10000u);          // size of image
        ms2.Position = opt + optionalSize;

        var va = 0x1000u;
        var raws = new List<(int Pointer, byte[] Data)>();
        foreach (var (name, data, ch) in sections)
        {
            var nameBytes = new byte[8];
            Encoding.ASCII.GetBytes(name).CopyTo(nameBytes, 0);
            w.Write(nameBytes);
            w.Write((uint)data.Length);
            w.Write(va);
            var rawSize = (uint)((data.Length + fileAlign - 1) / fileAlign * fileAlign);
            w.Write(rawSize);
            w.Write((uint)rawPointer);
            w.Write(new byte[12]);
            w.Write(ch);
            raws.Add((rawPointer, data));
            rawPointer += (int)rawSize;
            va += 0x1000;
        }
        foreach (var (pointer, data) in raws)
        {
            ms2.Position = pointer;
            w.Write(data);
        }
        ms2.SetLength(rawPointer);
        return ms2.ToArray();
    }
}
