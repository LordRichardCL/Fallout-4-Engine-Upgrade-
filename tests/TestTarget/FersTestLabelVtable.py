# Test-only Ghidra pre-script: labels the test target's g_handlers table as a "vftable" in a class
# namespace, standing in for what Ghidra's MSVC RTTI analyzer produces on Fallout4.exe.
# @category FERS.Test
from ghidra.program.model.symbol import SourceType
addr = toAddr(getScriptArgs()[0])
ns = currentProgram.getSymbolTable().getOrCreateNameSpace(currentProgram.getGlobalNamespace(), "BSResource", SourceType.USER_DEFINED)
cls = currentProgram.getSymbolTable().getOrCreateNameSpace(ns, "ArchiveHandler", SourceType.USER_DEFINED)
createLabel(addr, "vftable", cls, True, SourceType.ANALYSIS)
print("FERS-TEST: labelled vftable at %s" % addr)
#
# Regenerating tests/FERS.Core.Tests/Fixtures/test_target_export (with the PDB beside the exe):
#   analyzeHeadless <proj> T -import fers_test_target.exe -scriptPath "GhidraScripts;tests/TestTarget"
#       -postScript FersTestLabelVtable.py 14002a040 -postScript FERS_Export.py <out>
# then keep the eight functions used by the tests (see the fixture's metadata.json note).
