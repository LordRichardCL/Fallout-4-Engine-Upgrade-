using FERS.Core.Atlas;
using FERS.Core.Data;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>Phase 7: hook-site research, against a real Ghidra export of tests/TestTarget.</summary>
public class HookSiteTests : IDisposable
{
    private const long DoubleIt = 0x140001080;
    private const long LoopIntoPrologue = 0x1400011D0;   // naked asm: JNZ back to entry+2
    private const long CrtMain = 0x140001810;            // __main: RIP-relative CMP within the first 14 bytes

    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public HookSiteTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    private HookSiteReport Analyze(long entry) => HookSiteAnalyzer.Analyze(_db, _db.FindByEntry(entry)!.Id);
    private static EntryDetour Detour(HookSiteReport r, int bytes) => r.EntryDetours.Single(d => d.PatchBytes == bytes);

    [Fact]
    public void Clean_prologue_is_recommended_for_both_detours()
    {
        var r = Analyze(Fixtures.RegisterArchive);
        var five = Detour(r, 5);
        Assert.Equal(HookVerdict.Recommended, five.Verdict);
        Assert.Equal(6, five.StolenBytes);   // PUSH RBP; PUSH RSI; SUB RSP,0x28
        Assert.Equal(new[] { "PUSH RBP", "PUSH RSI", "SUB RSP,0x28" }, five.Stolen.Select(s => s.Text));
        var fourteen = Detour(r, 14);
        Assert.Equal(HookVerdict.Recommended, fourteen.Verdict);
        Assert.Equal(14, fourteen.StolenBytes);
    }

    [Fact]
    public void Branch_back_into_the_patched_bytes_is_unsafe()
    {
        var r = Analyze(LoopIntoPrologue);
        var five = Detour(r, 5);
        Assert.Equal(HookVerdict.Unsafe, five.Verdict);
        Assert.Contains(five.Reasons, x => x.StartsWith("0x1400011D2") && x.Contains("inside the patched bytes"));
        Assert.Equal(HookVerdict.Unsafe, Detour(r, 14).Verdict);   // the whole function is only 9 bytes
        Assert.Contains("unsafe in both variants", r.Recommendation);
        Assert.Contains("1 call site(s) can be redirected", r.Recommendation);
    }

    [Fact]
    public void Function_shorter_than_the_patch_is_unsafe()
    {
        var d = Detour(Analyze(DoubleIt), 14);
        Assert.Equal(HookVerdict.Unsafe, d.Verdict);
        Assert.Contains(d.Reasons, x => x.StartsWith("only 9 contiguous byte(s)"));
        Assert.Equal(HookVerdict.Recommended, Detour(Analyze(DoubleIt), 5).Verdict);
    }

    [Fact]
    public void Relative_branch_among_relocated_instructions_needs_re_encoding()
    {
        var r = Analyze(Fixtures.ArchiveChecksum);
        var d = Detour(r, 14);
        Assert.Equal(HookVerdict.Possible, d.Verdict);
        var jz = d.Stolen.Single(s => s.Text.StartsWith("JZ"));
        Assert.Contains(jz.Flags, x => x.StartsWith("relative branch"));
        // The JZ fall-through block starts inside the 14 bytes, but nothing jumps there: not a hazard.
        Assert.DoesNotContain(d.Reasons, x => x.Contains("inside the patched bytes"));
        Assert.Equal(HookVerdict.Recommended, Detour(r, 5).Verdict);
    }

    [Fact]
    public void Rip_relative_operand_among_relocated_instructions_needs_fixup()
    {
        var d = Detour(Analyze(CrtMain), 14);
        Assert.Equal(HookVerdict.Possible, d.Verdict);
        var cmp = d.Stolen.Single(s => s.Text.StartsWith("CMP byte ptr [0x"));
        Assert.Contains(cmp.Flags, x => x.StartsWith("RIP-relative"));
    }

    [Fact]
    public void Direct_call_sites_are_write5call_candidates()
    {
        var site = Assert.Single(Analyze(Fixtures.RegisterArchive).CallSites);
        Assert.Equal(HookVerdict.Recommended, site.Verdict);
        Assert.Equal("main", site.CallerName);
        Assert.StartsWith("Write5Call", site.Technique);
        Assert.StartsWith("CALL 0x140001050", site.Instruction);
    }

    [Fact]
    public void Vtable_slot_is_a_read_only_pointer_swap()
    {
        var r = Analyze(DoubleIt);
        Assert.Empty(r.CallSites);
        var slot = Assert.Single(r.PointerSites);
        Assert.Equal("BSResource::ArchiveHandler::vftable slot 0", slot.Description);
        Assert.Equal(0x14002A040, slot.SlotAddress);
        Assert.Equal(HookVerdict.Possible, slot.Verdict);
        Assert.StartsWith(".rdata (r--)", slot.Block);
        Assert.Contains("read-only", slot.Reason);
    }

    [Fact]
    public void Register_usage_of_the_entry_block()
    {
        var regs = Analyze(Fixtures.RegisterArchive).Registers;
        Assert.Equal(new[] { "RCX" }, regs.ArgumentsRead);           // MOV RSI,RCX before RCX is overwritten
        Assert.Equal(new[] { "RBP", "RSI" }, regs.CalleeSavedPushed);
        Assert.Equal(0x28, regs.StackAllocation);
        Assert.True(regs.FramePointer);

        var checksum = Analyze(Fixtures.ArchiveChecksum).Registers;
        Assert.Equal(new[] { "RCX" }, checksum.ArgumentsRead);       // read through MOVZX EDX,byte ptr [RCX]; EDX is then written
    }

    [Fact]
    public void Side_effects_list_imports_and_global_writes()
    {
        var e = Analyze(Fixtures.Main).Effects;
        Assert.Contains("KERNEL32.DLL::HeapAlloc", e.ImportsCalled);
        Assert.Contains("0x140037058", e.GlobalsWritten);
        Assert.Empty(e.SynchronizationImports);
        Assert.True(e.DirectCalls >= 4);
    }

    [Theory]
    [InlineData("ECX", "RCX")]
    [InlineData("cl", "RCX")]
    [InlineData("DX", "RDX")]
    [InlineData("R8D", "R8")]
    [InlineData("r9b", "R9")]
    [InlineData("SIL", "RSI")]
    [InlineData("RBP", "RBP")]
    [InlineData("XMM1", "XMM1")]
    public void Registers_canonicalise(string input, string expected) => Assert.Equal(expected, HookSiteAnalyzer.Canon(input));

    [Fact]
    public void Text_and_markdown_reports()
    {
        var r = Analyze(LoopIntoPrologue);
        var text = HookSiteAnalyzer.ToText(r);
        Assert.Contains("ENTRY DETOUR · 5-byte JMP rel32", text);
        Assert.Contains("UNSAFE", text);
        Assert.Contains("CALL SITES (1)", text);
        Assert.Contains("## Hook sites: loop_into_prologue (0x1400011D0)", HookSiteAnalyzer.ToMarkdown(new[] { r }));
    }
}
