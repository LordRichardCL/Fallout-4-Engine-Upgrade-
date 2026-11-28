# FERS_DecompileOne.py
# Decompiles a single function from an already-analysed Ghidra project.
#
# Used by the FERS Function Explorer "Re-decompile" action, normally with:
#   analyzeHeadless <project_dir> <project_name> -process <program> -noanalysis -readOnly
#       -scriptPath <dir> -postScript FERS_DecompileOne.py <entry_hex> <output_json> [timeout_seconds]
#
# Writes a JSON object: {"entry", "status", "pseudocode", "error", "signature"}.
# Compatible with Jython (Python 2.7) and PyGhidra (Python 3). Never modifies the program.
# @category FERS

import json

from ghidra.app.decompiler import DecompInterface, DecompileOptions

args = list(getScriptArgs())
if len(args) < 2:
    raise RuntimeError("FERS: usage FERS_DecompileOne.py <entry_hex> <output_json> [timeout]")

entry_text = args[0].lower().replace("0x", "")
out_path = args[1]
timeout = int(args[2]) if len(args) > 2 else 300

result = {"entry": int(entry_text, 16), "status": "failed", "pseudocode": None,
          "error": None, "signature": None}

function = None
try:
    address = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(int(entry_text, 16))
    function = currentProgram.getFunctionManager().getFunctionAt(address)
except Exception as exc:
    result["error"] = "invalid address: %s" % exc

if function is None and result["error"] is None:
    result["error"] = "no function starts at %s" % entry_text

if function is not None:
    decompiler = DecompInterface()
    options = DecompileOptions()
    options.grabFromProgram(currentProgram)
    decompiler.setOptions(options)
    decompiler.toggleCCode(True)
    decompiler.setSimplificationStyle("decompile")
    try:
        if not decompiler.openProgram(currentProgram):
            result["error"] = u"%s" % decompiler.getLastMessage()
        else:
            res = decompiler.decompileFunction(function, timeout, monitor)
            if res is not None and res.decompileCompleted() and res.getDecompiledFunction() is not None:
                result["status"] = "complete"
                result["pseudocode"] = u"%s" % res.getDecompiledFunction().getC()
                result["signature"] = u"%s" % res.getDecompiledFunction().getSignature()
            else:
                result["status"] = "timeout" if (res is not None and res.isTimedOut()) else "failed"
                result["error"] = u"%s" % (res.getErrorMessage() if res is not None else "no result")
    finally:
        decompiler.dispose()

handle = open(out_path, "w")
try:
    handle.write(json.dumps(result, ensure_ascii=True))
finally:
    handle.close()

print("FERS: decompile %s -> %s" % (entry_text, result["status"]))
