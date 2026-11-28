using System.Text;
using System.Text.RegularExpressions;
using FERS.Core.Assembly;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

public enum HookVerdict
{
    /// <summary>Clean site: patched bytes are position-independent and nothing branches into them.</summary>
    Recommended,
    /// <summary>Workable with care: relocated instructions need re-encoding, or the patch target is read-only data.</summary>
    Possible,
    /// <summary>Do not patch here (branch into the patched bytes, function too short, short branch, ...).</summary>
    Unsafe
}

public sealed record StolenInstruction(long Address, string Text, int Length, IReadOnlyList<string> Flags)
{
    public string AddressHex => Hex.Va(Address);
}

public sealed record EntryDetour(string Technique, int PatchBytes, int StolenBytes, IReadOnlyList<StolenInstruction> Stolen,
    HookVerdict Verdict, IReadOnlyList<string> Reasons);

public sealed record CallSiteHook(long CallerId, string CallerName, long Site, string Instruction, string Technique, HookVerdict Verdict, string Reason)
{
    public string SiteHex => Hex.Va(Site);
}

public sealed record PointerHook(string Description, long SlotAddress, string Block, HookVerdict Verdict, string Reason)
{
    public string SlotHex => Hex.Va(SlotAddress);
}

public sealed record RegisterUsage(IReadOnlyList<string> ArgumentsRead, IReadOnlyList<string> CalleeSavedPushed, long StackAllocation,
    bool FramePointer, int InstructionsExamined);

public sealed record SideEffects(IReadOnlyList<string> GlobalsWritten, int DirectCalls, int IndirectCalls,
    IReadOnlyList<string> ImportsCalled, IReadOnlyList<string> SynchronizationImports, bool NoReturn, bool IsThunk);

public sealed record HookSiteReport(FunctionSummary Function, string? CallingConvention, IReadOnlyList<EntryDetour> EntryDetours,
    IReadOnlyList<CallSiteHook> CallSites, IReadOnlyList<PointerHook> PointerSites, RegisterUsage Registers, SideEffects Effects,
    string Recommendation);

/// <summary>
/// Static hook-site research for Atlas Phase A3 (traced diagnostics). It answers, for one function:
/// can its entry be detoured (5-byte JMP rel32 to a nearby trampoline, or 14-byte absolute JMP), which bytes would be
/// relocated and what they need, whether anything branches into the patched bytes, which call sites and data pointers
/// could be patched instead, what the entry block reads (argument registers) and what the function touches.
///
/// This is research input for a human. It never authorises a hook: Atlas only hooks addresses whose status is
/// 'verified' and whose bytes match a recorded signature (atlas::core::EvaluateHook).
/// </summary>
public static class HookSiteAnalyzer
{
    private static readonly Regex HexLiteral = new(@"0x[0-9a-fA-F]+", RegexOptions.Compiled);
    private static readonly Regex SyncImport = new(
        @"::(Enter|Leave|TryEnter)CriticalSection|::(Acquire|Release|TryAcquire)SRWLock|::WaitFor(Single|Multiple)Object|::Sleep(Ex)?$|::SwitchToThread|::Interlocked",
        RegexOptions.Compiled | RegexOptions.IgnoreCase);

    private static readonly string[] ArgumentRegisters = { "RCX", "RDX", "R8", "R9", "XMM0", "XMM1", "XMM2", "XMM3" };
    private static readonly HashSet<string> CalleeSaved = new(StringComparer.OrdinalIgnoreCase)
        { "RBX", "RBP", "RSI", "RDI", "R12", "R13", "R14", "R15" };

    public static HookSiteReport Analyze(FersDatabase db, long functionId, int maxCallSites = 200)
    {
        var detail = db.GetDetail(functionId) ?? throw new ArgumentException($"function {functionId} not found");
        var f = detail.Summary;
        var instructions = AssemblyListing.Parse(detail.Assembly);
        var blocks = db.GetBlocks(functionId);
        var imageBase = FunctionResolver.ImageBase(db);
        var memoryBlocks = db.GetMemoryBlocks();
        var imageEnd = memoryBlocks.Count > 0 ? memoryBlocks.Max(b => b.End) + 1 : imageBase + 0x10000000;
        var incoming = db.GetIncomingCalls(functionId);
        var outgoing = db.GetOutgoingCalls(functionId);

        // Every address control can JUMP to inside this function, other than the entry: taken/jump/switch edges of
        // its basic blocks, branch targets of its own instructions, and calls / jumps from other functions into its
        // body. Fall-through alone is harmless: the instruction falling through is itself relocated with the patch.
        var internalTargets = new Dictionary<long, string>();
        foreach (var b in blocks)
            foreach (var e in b.Successors.Where(e => e.Kind != "fallthrough" && e.To != f.Entry))
                internalTargets.TryAdd(e.To, $"{e.Kind} edge from block {Hex.Va(b.Start)}");
        foreach (var ins in instructions)
            if (ins.DirectTarget is { } t && t != f.Entry && t >= detail.MinAddress && t <= detail.MaxAddress)
                internalTargets.TryAdd(t, $"branch at {Hex.Va(ins.Address)}");
        foreach (var (target, kind, from) in db.GetBranchesIntoBody(functionId, f.Entry, detail.MaxAddress))
            internalTargets.TryAdd(target, $"{XrefEntry.Describe(kind)} from {from}");

        var detours = new List<EntryDetour>
        {
            AnalyzeDetour("5-byte JMP rel32 to a trampoline within ±2 GB (F4SE BranchTrampoline style)", 5, f, instructions, internalTargets, imageBase, imageEnd),
            AnalyzeDetour("14-byte absolute JMP (FF 25 + 64-bit address; no trampoline placement limit)", 14, f, instructions, internalTargets, imageBase, imageEnd)
        };

        var callSites = AnalyzeCallSites(db, incoming, maxCallSites);
        var pointerSites = AnalyzePointers(db, functionId, f.Entry, memoryBlocks);
        var registers = AnalyzeRegisters(instructions, blocks, f.Entry);
        var effects = AnalyzeSideEffects(db, functionId, detail, outgoing);

        return new HookSiteReport(f, f.CallingConvention, detours, callSites, pointerSites, registers, effects,
            Recommend(f, detours, callSites, pointerSites, effects));
    }

    private static EntryDetour AnalyzeDetour(string technique, int patchBytes, FunctionSummary f, IReadOnlyList<Instruction> instructions,
        IReadOnlyDictionary<long, string> internalTargets, long imageBase, long imageEnd)
    {
        var reasons = new List<string>();
        var stolen = new List<StolenInstruction>();
        var verdict = HookVerdict.Recommended;
        var covered = 0;
        var expected = f.Entry;

        foreach (var ins in instructions)
        {
            if (covered >= patchBytes) break;
            if (ins.Address != expected) break;   // code is not contiguous from the entry
            var flags = new List<string>();
            var masked = SignatureGenerator.Mask(ins, imageBase, imageEnd);
            var relative = masked.Any(b => b is null);
            if ((ins.IsCall || ins.IsJump) && ins.DirectTarget is not null)
                flags.Add("relative branch/call: must be re-encoded in the trampoline");
            else if (relative)
                flags.Add("RIP-relative operand: displacement must be adjusted when relocated");
            if ((ins.IsJump || ins.IsCall) && ins.DirectTarget is null)
                flags.Add("indirect branch/call: relocatable as-is");
            if (ins.IsReturn || (ins.IsJump && ins.Mnemonic.Equals("JMP", StringComparison.OrdinalIgnoreCase)))
                flags.Add("control leaves the function inside the patched bytes");
            stolen.Add(new StolenInstruction(ins.Address, ins.Text, ins.Bytes.Length, flags));
            covered += ins.Bytes.Length;
            expected = ins.End;
        }

        if (covered < patchBytes)
        {
            reasons.Add($"only {covered} contiguous byte(s) from the entry; a {patchBytes}-byte patch would overwrite code or padding after the function");
            verdict = HookVerdict.Unsafe;
        }

        var end = f.Entry + covered;
        foreach (var (target, why) in internalTargets.Where(t => t.Key > f.Entry && t.Key < end).OrderBy(t => t.Key))
        {
            reasons.Add($"{Hex.Va(target)} ({why}) lies inside the patched bytes: execution arriving there would hit half of the patch");
            verdict = HookVerdict.Unsafe;
        }

        if (verdict != HookVerdict.Unsafe)
        {
            foreach (var s in stolen.Where(s => s.Flags.Any(x => x.StartsWith("relative") || x.StartsWith("RIP-relative"))))
                reasons.Add($"{s.AddressHex} {s.Text}: {s.Flags.First(x => x.StartsWith("relative") || x.StartsWith("RIP-relative"))}");
            if (reasons.Count > 0) verdict = HookVerdict.Possible;
            if (stolen.Any(s => s.Flags.Any(x => x.StartsWith("control leaves"))))
            {
                reasons.Add("a return or jump is among the relocated instructions: the trampoline must not fall through after it");
                verdict = HookVerdict.Possible;
            }
        }
        if (verdict == HookVerdict.Recommended)
            reasons.Add($"{covered} byte(s) of position-independent instructions relocate unchanged; nothing branches into them");

        return new EntryDetour(technique, patchBytes, covered, stolen, verdict, reasons);
    }

    private static List<CallSiteHook> AnalyzeCallSites(FersDatabase db, IReadOnlyList<CallEdge> incoming, int max)
    {
        var result = new List<CallSiteHook>();
        var cache = new Dictionary<long, IReadOnlyList<Instruction>>();
        foreach (var edge in incoming.Take(max))
        {
            if (edge.OtherId is not { } callerId) continue;
            if (!cache.TryGetValue(callerId, out var callerIns))
                cache[callerId] = callerIns = AssemblyListing.Parse(db.GetDetail(callerId)?.Assembly);
            var ins = callerIns.FirstOrDefault(i => i.Address == edge.CallSite);
            if (ins is null)
            {
                result.Add(new CallSiteHook(callerId, edge.DisplayName, edge.CallSite, "?", "?", HookVerdict.Unsafe, "call-site instruction not found in the listing"));
                continue;
            }
            var b = ins.Bytes;
            if (b.Length == 5 && b[0] == 0xE8)
                result.Add(new CallSiteHook(callerId, edge.DisplayName, edge.CallSite, ins.Text, "Write5Call (replace rel32 target)",
                    HookVerdict.Recommended, "5-byte CALL rel32: redirect only this call; other callers are unaffected; target must be within ±2 GB (trampoline)"));
            else if (b.Length == 5 && b[0] == 0xE9)
                result.Add(new CallSiteHook(callerId, edge.DisplayName, edge.CallSite, ins.Text, "Write5Branch (tail call)",
                    HookVerdict.Possible, "5-byte JMP rel32 tail call: the replacement must return to this function's caller, not to the call site"));
            else if (b.Length <= 2 && (b[0] == 0xEB || (b[0] & 0xF0) == 0x70))
                result.Add(new CallSiteHook(callerId, edge.DisplayName, edge.CallSite, ins.Text, "none",
                    HookVerdict.Unsafe, "short (rel8) branch: cannot reach a trampoline"));
            else
                result.Add(new CallSiteHook(callerId, edge.DisplayName, edge.CallSite, ins.Text, "pointer swap",
                    HookVerdict.Possible, "indirect/other encoding: patch the pointer it reads instead of the instruction"));
        }
        return result;
    }

    private static List<PointerHook> AnalyzePointers(FersDatabase db, long functionId, long entry, IReadOnlyList<ExportMemoryBlock> blocks)
    {
        var result = new List<PointerHook>();
        string BlockOf(long a)
        {
            var b = blocks.FirstOrDefault(x => a >= x.Start && a <= x.End);
            return b is null ? "?" : $"{b.Name} ({(b.Read ? "r" : "-")}{(b.Write ? "w" : "-")}{(b.Execute ? "x" : "-")})";
        }
        bool Writable(long a) => blocks.FirstOrDefault(x => a >= x.Start && a <= x.End)?.Write == true;

        foreach (var v in db.GetVtableMemberships(functionId))
        {
            var slot = v.Vtable + v.Slot * 8;
            result.Add(new PointerHook($"{v.Class}::vftable slot {v.Slot}", slot, BlockOf(slot), HookVerdict.Possible,
                "vtable slot swap (8-byte pointer write): affects every object using this vtable" +
                (Writable(slot) ? "" : "; the page is read-only, so protection must be changed around the write")));
        }
        foreach (var r in db.ReferencesTo(entry).Where(r => r.Kind == "pointer"))
            result.Add(new PointerHook("function pointer stored in data (callback or registration table)", r.FromAddress, BlockOf(r.FromAddress),
                HookVerdict.Possible, "pointer swap: affects whatever reads this table" + (Writable(r.FromAddress) ? "" : "; read-only page")));
        return result;
    }

    /// <summary>Heuristic: registers read before being written in the entry block, up to the first call.</summary>
    internal static RegisterUsage AnalyzeRegisters(IReadOnlyList<Instruction> instructions, IReadOnlyList<BasicBlock> blocks, long entry)
    {
        var entryBlock = blocks.FirstOrDefault(b => b.Start == entry);
        var written = new HashSet<string>();
        var argsRead = new List<string>();
        var pushed = new List<string>();
        long stack = 0;
        var framePointer = false;
        var examined = 0;

        foreach (var ins in instructions)
        {
            if (ins.Address < entry || (entryBlock is not null && ins.Address > entryBlock.End)) break;
            examined++;
            var mnemonic = ins.Mnemonic.ToUpperInvariant();
            var operands = SplitOperands(ins.Operands);
            var dest = operands.Count > 0 ? operands[0] : "";
            var destIsRegister = dest.Length > 0 && !dest.Contains('[');

            var reads = new List<string>();
            foreach (var (op, i) in operands.Select((o, i) => (o, i)))
            {
                if (i == 0 && destIsRegister)
                {
                    if (ReadsDestination(mnemonic) && !(mnemonic is "XOR" or "SUB" && operands.Count == 2 && Canon(operands[1]) == Canon(dest)))
                        reads.Add(dest);
                    continue;
                }
                reads.AddRange(Registers(op));   // sources, and address registers inside memory operands
            }
            if (mnemonic is "PUSH") reads.AddRange(Registers(dest));

            foreach (var r in reads.Select(Canon).Where(r => r is not null).Select(r => r!))
                if (!written.Contains(r) && ArgumentRegisters.Contains(r) && !argsRead.Contains(r)) argsRead.Add(r);

            if (mnemonic == "PUSH" && Canon(dest) is { } p && CalleeSaved.Contains(p)) pushed.Add(p);
            if (mnemonic == "SUB" && Canon(dest) == "RSP" && operands.Count == 2 && Hex.TryParse(operands[1], out var size)) stack += size;
            if ((mnemonic == "MOV" && Canon(dest) == "RBP" && operands.Count == 2 && Canon(operands[1]) == "RSP") ||
                (mnemonic == "LEA" && Canon(dest) == "RBP" && operands.Count == 2 && operands[1].Contains("RSP", StringComparison.OrdinalIgnoreCase)))
                framePointer = true;

            if (destIsRegister && WritesDestination(mnemonic) && Canon(dest) is { } w) written.Add(w);
            if (ins.IsCall) break;   // the callee may clobber volatile registers: stop here
        }
        return new RegisterUsage(argsRead, pushed, stack, framePointer, examined);
    }

    private static SideEffects AnalyzeSideEffects(FersDatabase db, long functionId, FunctionDetail detail, IReadOnlyList<CallEdge> outgoing)
    {
        var globals = db.GetDataReferencesFrom(functionId).Where(r => r.Kind == "write").Select(r => r.TargetHex).Distinct().ToList();
        var imports = outgoing.Where(c => c.Kind == "external").Select(c => c.DisplayName).Distinct().OrderBy(n => n).ToList();
        return new SideEffects(globals,
            outgoing.Count(c => c.Kind is "direct" or "computed" or "tailcall"),
            outgoing.Count(c => c.Kind.StartsWith("indirect", StringComparison.Ordinal)),
            imports, imports.Where(n => SyncImport.IsMatch(n)).ToList(), detail.NoReturn, detail.Summary.IsThunk);
    }

    private static string Recommend(FunctionSummary f, IReadOnlyList<EntryDetour> detours, IReadOnlyList<CallSiteHook> calls,
        IReadOnlyList<PointerHook> pointers, SideEffects effects)
    {
        if (f.IsThunk) return "Thunk: research its target instead, or patch this single JMP.";
        var best = detours.OrderBy(d => d.Verdict).ThenBy(d => d.PatchBytes).First();
        var goodCalls = calls.Count(c => c.Verdict == HookVerdict.Recommended);
        var sb = new StringBuilder();
        if (best.Verdict != HookVerdict.Unsafe)
            sb.Append($"Entry detour: {best.PatchBytes}-byte variant is {best.Verdict.ToString().ToLowerInvariant()}. ");
        else
            sb.Append("Entry detour is unsafe in both variants. ");
        if (goodCalls > 0)
            sb.Append($"{goodCalls} call site(s) can be redirected individually (Write5Call), which observes or changes selected callers only. ");
        else if (pointers.Count > 0)
            sb.Append($"{pointers.Count} data pointer(s) to it can be swapped. ");
        if (effects.SynchronizationImports.Count > 0)
            sb.Append("It uses synchronisation primitives: a hook must not block or re-enter. ");
        sb.Append("Any hook still requires status 'verified' and a matching signature (Atlas hook gate).");
        return sb.ToString();
    }

    // ------------------------------------------------------------------ operand helpers

    internal static List<string> SplitOperands(string operands)
    {
        var list = new List<string>();
        var depth = 0;
        var start = 0;
        for (var i = 0; i < operands.Length; i++)
        {
            if (operands[i] == '[') depth++;
            else if (operands[i] == ']') depth--;
            else if (operands[i] == ',' && depth == 0)
            {
                list.Add(operands[start..i].Trim());
                start = i + 1;
            }
        }
        if (operands.Trim().Length > 0) list.Add(operands[start..].Trim());
        return list;
    }

    private static readonly Regex RegisterToken = new(@"\b([RE]?[A-D]X|[A-D][LH]|[RE]?(SI|DI|BP|SP)|(SI|DI|BP|SP)L|R(8|9|1[0-5])[DWB]?|XMM([0-9]|1[0-5]))\b",
        RegexOptions.Compiled | RegexOptions.IgnoreCase);

    private static IEnumerable<string> Registers(string operand) => RegisterToken.Matches(operand).Select(m => m.Value.ToUpperInvariant());

    private static readonly Dictionary<string, string> LegacyRegisters = BuildLegacyRegisters();

    private static Dictionary<string, string> BuildLegacyRegisters()
    {
        var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var x in new[] { "A", "B", "C", "D" })
        {
            var full = "R" + x + "X";
            foreach (var alias in new[] { full, "E" + x + "X", x + "X", x + "L", x + "H" }) map[alias] = full;
        }
        foreach (var x in new[] { "SI", "DI", "BP", "SP" })
        {
            var full = "R" + x;
            foreach (var alias in new[] { full, "E" + x, x, x + "L" }) map[alias] = full;
        }
        return map;
    }

    /// <summary>Maps sub-registers to their 64-bit register (ECX/CX/CL → RCX, R8D → R8). XMM registers stay as they are.</summary>
    internal static string? Canon(string? register)
    {
        if (string.IsNullOrWhiteSpace(register)) return null;
        var r = register.Trim().ToUpperInvariant();
        if (LegacyRegisters.TryGetValue(r, out var full)) return full;
        var numbered = Regex.Match(r, @"^R(8|9|1[0-5])[DWB]?$");
        if (numbered.Success) return "R" + numbered.Groups[1].Value;
        if (Regex.IsMatch(r, @"^XMM([0-9]|1[0-5])$")) return r;
        return null;
    }

    private static bool WritesDestination(string m) => m is not ("CMP" or "TEST" or "PUSH" or "BT" or "UCOMISS" or "UCOMISD" or "COMISS" or "COMISD") && !m.StartsWith('J') && m != "CALL" && m != "RET";

    private static bool ReadsDestination(string m) => m is "ADD" or "SUB" or "AND" or "OR" or "XOR" or "ADC" or "SBB" or "INC" or "DEC" or "NEG" or "NOT"
        or "SHL" or "SHR" or "SAR" or "ROL" or "ROR" or "IMUL" or "CMP" or "TEST" or "XCHG" or "BT" || m.StartsWith("CMOV", StringComparison.Ordinal);

    // ------------------------------------------------------------------ text

    public static string ToText(HookSiteReport r)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"Hook-site research: {r.Function.DisplayName} at {r.Function.EntryHex} (RVA {r.Function.RvaHex}), {r.Function.Size} bytes, {r.CallingConvention ?? "?"}");
        sb.AppendLine($"Recommendation: {r.Recommendation}");
        sb.AppendLine();
        foreach (var d in r.EntryDetours)
        {
            sb.AppendLine($"ENTRY DETOUR · {d.Technique}: {d.Verdict.ToString().ToUpperInvariant()} ({d.StolenBytes} byte(s) relocated)");
            foreach (var s in d.Stolen)
                sb.AppendLine($"    {s.AddressHex}  {s.Text}" + (s.Flags.Count > 0 ? "    ; " + string.Join("; ", s.Flags) : ""));
            foreach (var reason in d.Reasons) sb.AppendLine($"  - {reason}");
            sb.AppendLine();
        }
        sb.AppendLine($"CALL SITES ({r.CallSites.Count})");
        foreach (var c in r.CallSites) sb.AppendLine($"  {c.SiteHex}  in {c.CallerName}: {c.Instruction} → {c.Technique}: {c.Verdict} ({c.Reason})");
        if (r.CallSites.Count == 0) sb.AppendLine("  none (no direct callers recorded)");
        sb.AppendLine();
        sb.AppendLine($"DATA POINTERS ({r.PointerSites.Count})");
        foreach (var p in r.PointerSites) sb.AppendLine($"  {p.SlotHex}  {p.Description} [{p.Block}]: {p.Verdict} ({p.Reason})");
        if (r.PointerSites.Count == 0) sb.AppendLine("  none");
        sb.AppendLine();
        sb.AppendLine($"REGISTERS (heuristic: entry block, up to the first call; {r.Registers.InstructionsExamined} instruction(s))");
        sb.AppendLine($"  argument registers read before written: {(r.Registers.ArgumentsRead.Count == 0 ? "none" : string.Join(", ", r.Registers.ArgumentsRead))}");
        sb.AppendLine($"  callee-saved pushed: {(r.Registers.CalleeSavedPushed.Count == 0 ? "none" : string.Join(", ", r.Registers.CalleeSavedPushed))}");
        sb.AppendLine($"  stack allocation: 0x{r.Registers.StackAllocation:X} · frame pointer: {(r.Registers.FramePointer ? "yes (RBP)" : "no")}");
        sb.AppendLine();
        sb.AppendLine("SIDE EFFECTS");
        sb.AppendLine($"  globals written: {(r.Effects.GlobalsWritten.Count == 0 ? "none recorded" : string.Join(", ", r.Effects.GlobalsWritten))}");
        sb.AppendLine($"  calls: {r.Effects.DirectCalls} direct, {r.Effects.IndirectCalls} indirect (unresolved)");
        sb.AppendLine($"  imports: {(r.Effects.ImportsCalled.Count == 0 ? "none" : string.Join(", ", r.Effects.ImportsCalled))}");
        if (r.Effects.SynchronizationImports.Count > 0) sb.AppendLine($"  synchronisation: {string.Join(", ", r.Effects.SynchronizationImports)}");
        if (r.Effects.NoReturn) sb.AppendLine("  does not return");
        return sb.ToString();
    }

    public static string ToMarkdown(IEnumerable<HookSiteReport> reports)
    {
        var sb = new StringBuilder();
        sb.AppendLine("<!-- Hook-site research generated by FERS. Research input only: Atlas hooks require status 'verified' and a matching signature. -->");
        sb.AppendLine();
        foreach (var r in reports)
        {
            sb.AppendLine($"## Hook sites: {r.Function.DisplayName} ({r.Function.EntryHex})");
            sb.AppendLine();
            sb.AppendLine("```text");
            sb.Append(ToText(r));
            sb.AppendLine("```");
            sb.AppendLine();
        }
        return sb.ToString();
    }
}
