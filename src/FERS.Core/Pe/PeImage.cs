using System.Text;

namespace FERS.Core.Pe;

/// <summary>A section header from a PE file.</summary>
public sealed record PeSection(
    string Name,
    uint VirtualAddress,
    uint VirtualSize,
    uint RawDataPointer,
    uint RawDataSize,
    uint Characteristics)
{
    public bool IsReadable => (Characteristics & 0x40000000) != 0;
    public bool IsWritable => (Characteristics & 0x80000000) != 0;
    public bool IsExecutable => (Characteristics & 0x20000000) != 0;
    public string Flags => $"{(IsReadable ? 'R' : '-')}{(IsWritable ? 'W' : '-')}{(IsExecutable ? 'X' : '-')}";
}

/// <summary>
/// Minimal, read-only PE header reader. Used to identify an executable before Ghidra runs;
/// it never writes to the file and only reads headers plus the version resource.
/// </summary>
public sealed class PeImage
{
    public ushort Machine { get; private init; }
    public bool Is64Bit { get; private init; }
    public uint TimeDateStamp { get; private init; }
    public ulong ImageBase { get; private init; }
    public uint EntryPointRva { get; private init; }
    public uint SizeOfImage { get; private init; }
    public IReadOnlyList<PeSection> Sections { get; private init; } = Array.Empty<PeSection>();
    public Version? FileVersion { get; private init; }
    public Version? ProductVersion { get; private init; }

    public string MachineName => Machine switch
    {
        0x8664 => "x64",
        0x014C => "x86",
        0xAA64 => "ARM64",
        _ => $"0x{Machine:X4}"
    };

    public DateTime TimestampUtc => DateTimeOffset.FromUnixTimeSeconds(TimeDateStamp).UtcDateTime;

    /// <summary>
    /// True when the file has a ".bind" section, which Steam's SteamStub DRM wrapper adds.
    /// Code in such a file may be encrypted on disk, which makes static analysis unreliable.
    /// </summary>
    public bool HasSteamStubSection => Sections.Any(s => s.Name.Equals(".bind", StringComparison.OrdinalIgnoreCase));

    public static PeImage Read(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        return Read(stream);
    }

    public static PeImage Read(Stream stream)
    {
        using var reader = new BinaryReader(stream, Encoding.ASCII, leaveOpen: true);

        if (stream.Length < 0x40) throw new InvalidDataException("File is too small to be a PE executable.");
        stream.Position = 0;
        if (reader.ReadUInt16() != 0x5A4D) throw new InvalidDataException("Missing MZ header; not a Windows executable.");

        stream.Position = 0x3C;
        var peOffset = reader.ReadInt32();
        if (peOffset <= 0 || peOffset > stream.Length - 24) throw new InvalidDataException("Invalid PE header offset.");

        stream.Position = peOffset;
        if (reader.ReadUInt32() != 0x00004550) throw new InvalidDataException("Missing PE signature.");

        var machine = reader.ReadUInt16();
        var sectionCount = reader.ReadUInt16();
        var timestamp = reader.ReadUInt32();
        stream.Position += 8; // symbol table pointer + symbol count
        var optionalHeaderSize = reader.ReadUInt16();
        stream.Position += 2; // characteristics

        var optionalStart = stream.Position;
        var magic = reader.ReadUInt16();
        bool is64 = magic switch
        {
            0x20B => true,
            0x10B => false,
            _ => throw new InvalidDataException($"Unknown optional header magic 0x{magic:X}.")
        };

        stream.Position = optionalStart + 16;
        var entryRva = reader.ReadUInt32();

        ulong imageBase;
        if (is64)
        {
            stream.Position = optionalStart + 24;
            imageBase = reader.ReadUInt64();
        }
        else
        {
            stream.Position = optionalStart + 28;
            imageBase = reader.ReadUInt32();
        }

        stream.Position = optionalStart + 56;
        var sizeOfImage = reader.ReadUInt32();

        stream.Position = optionalStart + optionalHeaderSize;
        var sections = new List<PeSection>(sectionCount);
        for (var i = 0; i < sectionCount; i++)
        {
            var nameBytes = reader.ReadBytes(8);
            var name = Encoding.ASCII.GetString(nameBytes).TrimEnd('\0');
            var virtualSize = reader.ReadUInt32();
            var virtualAddress = reader.ReadUInt32();
            var rawSize = reader.ReadUInt32();
            var rawPointer = reader.ReadUInt32();
            stream.Position += 12; // relocations, line numbers, counts
            var characteristics = reader.ReadUInt32();
            sections.Add(new PeSection(name, virtualAddress, virtualSize, rawPointer, rawSize, characteristics));
        }

        var (fileVersion, productVersion) = ReadVersionResource(stream, reader, sections);

        return new PeImage
        {
            Machine = machine,
            Is64Bit = is64,
            TimeDateStamp = timestamp,
            ImageBase = imageBase,
            EntryPointRva = entryRva,
            SizeOfImage = sizeOfImage,
            Sections = sections,
            FileVersion = fileVersion,
            ProductVersion = productVersion
        };
    }

    /// <summary>Finds VS_FIXEDFILEINFO (signature 0xFEEF04BD) inside the .rsrc section.</summary>
    private static (Version?, Version?) ReadVersionResource(Stream stream, BinaryReader reader, List<PeSection> sections)
    {
        var rsrc = sections.FirstOrDefault(s => s.Name == ".rsrc");
        if (rsrc is null || rsrc.RawDataSize == 0 || rsrc.RawDataPointer >= stream.Length) return (null, null);

        var length = (int)Math.Min(rsrc.RawDataSize, stream.Length - rsrc.RawDataPointer);
        stream.Position = rsrc.RawDataPointer;
        var data = reader.ReadBytes(length);

        for (var i = 0; i + 24 <= data.Length; i += 4)
        {
            if (BitConverter.ToUInt32(data, i) != 0xFEEF04BD) continue;
            var fileMs = BitConverter.ToUInt32(data, i + 8);
            var fileLs = BitConverter.ToUInt32(data, i + 12);
            var prodMs = BitConverter.ToUInt32(data, i + 16);
            var prodLs = BitConverter.ToUInt32(data, i + 20);
            return (ToVersion(fileMs, fileLs), ToVersion(prodMs, prodLs));
        }
        return (null, null);
    }

    private static Version ToVersion(uint ms, uint ls) =>
        new((int)(ms >> 16), (int)(ms & 0xFFFF), (int)(ls >> 16), (int)(ls & 0xFFFF));
}
