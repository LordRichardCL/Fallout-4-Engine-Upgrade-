using System.Text.Json;
using System.Text.RegularExpressions;

namespace FERS.Core.Systems;

/// <summary>
/// Indicators for one engine subsystem. Every pattern is a case-insensitive .NET regular expression.
/// These are research heuristics: a match is evidence to look at, not proof of what a function does.
/// </summary>
public sealed class SubsystemRule
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string Description { get; set; } = "";

    /// <summary>Matched against string literals the function references.</summary>
    public List<string> Strings { get; set; } = new();

    /// <summary>Matched against imported functions the function calls, e.g. "KERNEL32.DLL::HeapAlloc".</summary>
    public List<string> Imports { get; set; } = new();

    /// <summary>Matched against RTTI class names whose vtables contain the function.</summary>
    public List<string> Classes { get; set; } = new();

    /// <summary>Matched against your annotation tags and research names.</summary>
    public List<string> Tags { get; set; } = new();
}

public sealed class SubsystemRuleSet
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true
    };

    public int Version { get; set; } = 1;
    public List<SubsystemRule> Subsystems { get; set; } = new();

    public static SubsystemRuleSet Default() =>
        JsonSerializer.Deserialize<SubsystemRuleSet>(DefaultJson(), JsonOptions)!;

    /// <summary>The built-in rules file verbatim, including its explanatory comments.</summary>
    public static string DefaultJson()
    {
        using var stream = typeof(SubsystemRuleSet).Assembly.GetManifestResourceStream("FERS.Core.Systems.default-subsystems.json")
                           ?? throw new InvalidOperationException("Embedded default subsystem rules are missing.");
        using var reader = new StreamReader(stream);
        return reader.ReadToEnd();
    }

    /// <summary>Loads workspace rules if present (and valid), otherwise the built-in defaults.</summary>
    public static SubsystemRuleSet LoadOrDefault(string path)
    {
        if (!File.Exists(path)) return Default();
        var rules = JsonSerializer.Deserialize<SubsystemRuleSet>(File.ReadAllText(path), JsonOptions)
                    ?? throw new InvalidDataException("The rules file is empty.");
        rules.Validate();
        return rules;
    }

    public void Save(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        File.WriteAllText(path, JsonSerializer.Serialize(this, JsonOptions));
    }

    /// <summary>Throws with a precise message when an id is missing/duplicated or a pattern is not a valid regex.</summary>
    public void Validate()
    {
        var ids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var rule in Subsystems)
        {
            if (string.IsNullOrWhiteSpace(rule.Id)) throw new InvalidDataException("A subsystem rule has no id.");
            if (!ids.Add(rule.Id)) throw new InvalidDataException($"Duplicate subsystem id '{rule.Id}'.");
            foreach (var (list, field) in new[] { (rule.Strings, "strings"), (rule.Imports, "imports"), (rule.Classes, "classes"), (rule.Tags, "tags") })
                foreach (var pattern in list)
                {
                    try { _ = new Regex(pattern); }
                    catch (ArgumentException ex)
                    {
                        throw new InvalidDataException($"Subsystem '{rule.Id}', {field}: invalid pattern '{pattern}': {ex.Message}");
                    }
                }
        }
    }
}
