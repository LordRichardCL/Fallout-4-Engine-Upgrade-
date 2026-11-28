# FERS_Export.py
# Exports a Ghidra program to the FERS export format (format version 4).
#
# Run by analyzeHeadless as a -postScript after auto-analysis:
#   -postScript FERS_Export.py <output_dir> [decompile=1] [decompile_timeout=60]
#                              [files=0] [max_functions=0]
#
# Output (in <output_dir>):
#   functions.jsonl       one JSON object per function (metadata, calls, assembly, pseudocode)
#   vtables.jsonl         one JSON object per vtable labelled by Ghidra's RTTI analysis (class, slots)
#   metadata.json         program metadata; written LAST, so its presence means the export finished
#   FunctionDatabase.csv  compact function table (kept for Phase 1 compatibility)
#   FunctionCalls.csv     call-site table (kept for Phase 1 compatibility)
#   Decompiled/, Assembly/  optional per-function text files (files=1)
#
# Compatible with Ghidra's Jython (Python 2.7) runtime and PyGhidra (Python 3).
# The script is read-only with respect to the program: it never changes the database.
# @category FERS

import os
import re
import json
import time

from ghidra.app.decompiler import DecompInterface, DecompileOptions
from ghidra.program.model.block import BasicBlockModel

FORMAT_VERSION = 4
MAX_STRING = 300
MAX_VTABLE_SLOTS = 2048
MAX_POINTER_SOURCES = 500
UNWIND_BLOCKS = (".pdata", ".xdata")


def parse_options(raw):
    options = {
        "decompile": 1,
        "decompile_timeout": 60,
        "files": 0,
        "max_functions": 0,
    }
    for item in raw:
        if "=" not in item:
            continue
        key, value = item.split("=", 1)
        key = key.strip().lower()
        if key in options:
            try:
                options[key] = int(value)
            except ValueError:
                printerr("FERS: ignoring invalid option %s" % item)
    return options


def to_text(value):
    if value is None:
        return None
    return u"%s" % (value,)


def source_name(source):
    return None if source is None else str(source)


def csv_field(value):
    text = u"" if value is None else u"%s" % (value,)
    if any(ch in text for ch in u",\"\r\n"):
        text = u"\"" + text.replace(u"\"", u"\"\"") + u"\""
    return text


def write_ascii(path, text):
    # JSON is written with ensure_ascii=True, so every payload here is pure ASCII.
    handle = open(path, "w")
    try:
        handle.write(text)
    finally:
        handle.close()


def write_csv_row(handle, values):
    line = u",".join(csv_field(v) for v in values) + u"\n"
    handle.write(line.encode("ascii", "backslashreplace").decode("ascii"))


def safe_file_name(value):
    return re.sub(r"[^A-Za-z0-9_.-]", "_", value)[:90]


def edge_kind(flow):
    if flow.isComputed() and flow.isJump():
        return "switch"
    if flow.isConditional():
        return "taken"
    if flow.isFallthrough():
        return "fallthrough"
    if flow.isJump():
        return "jump"
    return "other"


def basic_blocks(body):
    """Basic blocks of a function body with intra-function successor edges."""
    blocks = []
    iterator = block_model.getCodeBlocksContaining(body, monitor)
    while iterator.hasNext():
        block = iterator.next()
        successors = []
        destinations = block.getDestinations(monitor)
        while destinations.hasNext():
            ref = destinations.next()
            flow = ref.getFlowType()
            if flow.isCall():
                continue
            dest = ref.getDestinationAddress()
            if dest is None or not body.contains(dest):
                continue
            successors.append([dest.getOffset(), edge_kind(flow)])
        successors.sort()
        blocks.append({"start": block.getFirstStartAddress().getOffset(),
                       "end": block.getMaxAddress().getOffset(),
                       "succ": successors})
    blocks.sort(key=lambda b: b["start"])
    return blocks


def data_reference(ref):
    """Classifies a non-flow reference; returns None for stack/register/external refs."""
    to = ref.getToAddress()
    if to is None or not to.isMemoryAddress() or to.isExternalAddress():
        return None
    # Import-table slots (read by "CALL qword ptr [->KERNEL32.DLL::X]") are covered by the external call.
    for slot_ref in ref_manager.getReferencesFrom(to):
        if slot_ref.isExternalReference():
            return None
    entry = {"target": to.getOffset()}
    target_fn = fm.getFunctionAt(to)
    data = listing.getDefinedDataAt(to)
    if target_fn is not None:
        entry["kind"] = "funcptr"
    elif data is not None and data.hasStringValue():
        entry["kind"] = "string"
        value = data.getValue()
        text = u"%s" % (value,) if value is not None else u""
        entry["value"] = text[:MAX_STRING]
    else:
        rtype = ref.getReferenceType()
        entry["kind"] = "write" if rtype.isWrite() else "read" if rtype.isRead() else "data"
    return entry


def export_vtables(path):
    """Writes vtables found by RTTI analysis: symbols named vftable (MSVC) or vtable (Itanium)."""
    count = 0
    pointer_size = program.getDefaultPointerSize()
    handle = open(path, "w")
    try:
        for name in ("vftable", "vtable"):
            symbols = symbol_table.getSymbols(name)
            while symbols.hasNext():
                symbol = symbols.next()
                address = symbol.getAddress()
                if not address.isMemoryAddress():
                    continue
                slots = []
                for i in range(MAX_VTABLE_SLOTS):
                    slot_address = address.add(i * pointer_size)
                    if i > 0 and symbol_table.getPrimarySymbol(slot_address) is not None:
                        break  # the next labelled object starts here
                    try:
                        value = memory.getLong(slot_address) if pointer_size == 8 else (memory.getInt(slot_address) & 0xFFFFFFFF)
                    except Exception:
                        break
                    target = fm.getFunctionAt(address.getNewAddress(value))
                    if target is None:
                        break
                    slots.append(target.getEntryPoint().getOffset())
                if not slots:
                    continue
                record = {"address": address.getOffset(),
                          "class": to_text(symbol.getParentNamespace().getName(True)),
                          "slots": slots}
                handle.write(json.dumps(record, ensure_ascii=True, sort_keys=True))
                handle.write("\n")
                count += 1
    finally:
        handle.close()
    return count


def hex_bytes(raw):
    return "".join("%02x" % (b & 0xFF) for b in raw)


args = list(getScriptArgs())
if len(args) < 1:
    raise RuntimeError("FERS: output directory argument is required")

out_dir = os.path.abspath(args[0])
options = parse_options(args[1:])

if not os.path.isdir(out_dir):
    os.makedirs(out_dir)

decomp_dir = os.path.join(out_dir, "Decompiled")
asm_dir = os.path.join(out_dir, "Assembly")
if options["files"]:
    for folder in (decomp_dir, asm_dir):
        if not os.path.isdir(folder):
            os.makedirs(folder)

# Remove a stale completion marker so an interrupted run can never look complete.
metadata_path = os.path.join(out_dir, "metadata.json")
if os.path.exists(metadata_path):
    os.remove(metadata_path)

program = currentProgram
listing = program.getListing()
memory = program.getMemory()
fm = program.getFunctionManager()
ref_manager = program.getReferenceManager()
symbol_table = program.getSymbolTable()
image_base = program.getImageBase().getOffset()
block_model = BasicBlockModel(program)

decompiler = None
if options["decompile"]:
    decompiler = DecompInterface()
    decomp_options = DecompileOptions()
    decomp_options.grabFromProgram(program)
    decompiler.setOptions(decomp_options)
    decompiler.toggleCCode(True)
    decompiler.setSimplificationStyle("decompile")
    if not decompiler.openProgram(program):
        printerr("FERS: decompiler failed to open program: %s" % decompiler.getLastMessage())
        decompiler = None

total = fm.getFunctionCount()
for _external in fm.getExternalFunctions():
    total -= 1
limit = options["max_functions"]
print("FERS: exporting %d functions (decompile=%d, timeout=%ds)" % (
    total, 1 if decompiler else 0, options["decompile_timeout"]))

stats = {"functions": 0, "calls": 0, "indirect_calls": 0, "blocks": 0, "data_refs": 0, "vtables": 0,
         "decompile_complete": 0, "decompile_failed": 0, "decompile_timeout": 0,
         "decompile_skipped": 0}

jsonl_tmp = os.path.join(out_dir, "functions.jsonl.partial")
jsonl_final = os.path.join(out_dir, "functions.jsonl")
jsonl = open(jsonl_tmp, "w")
func_csv = open(os.path.join(out_dir, "FunctionDatabase.csv"), "w")
call_csv = open(os.path.join(out_dir, "FunctionCalls.csv"), "w")
write_csv_row(func_csv, ["Function", "Entry Address", "RVA", "Size", "Signature",
                         "Calling Convention", "Section", "Decompilation"])
write_csv_row(call_csv, ["Calling Function", "Caller Entry", "Call Site",
                         "Called Function", "Call Destination", "Kind"])

started = time.time()
cancelled = False

try:
    for function in fm.getFunctions(True):
        if monitor.isCancelled():
            cancelled = True
            print("FERS: cancelled")
            break
        if limit and stats["functions"] >= limit:
            break

        entry = function.getEntryPoint()
        entry_off = entry.getOffset()
        body = function.getBody()
        block = memory.getBlock(entry)
        symbol = function.getSymbol()
        thunk_target = None
        if function.isThunk():
            thunked = function.getThunkedFunction(False)
            if thunked is not None and not thunked.isExternal():
                thunk_target = thunked.getEntryPoint().getOffset()

        parameters = []
        for p in function.getParameters():
            parameters.append({
                "ordinal": p.getOrdinal(),
                "name": to_text(p.getName()),
                "type": to_text(p.getDataType().getDisplayName()),
                "storage": to_text(p.getVariableStorage()),
            })

        record = {
            "entry": entry_off,
            "name": to_text(function.getName()),
            "full_name": to_text(function.getName(True)),
            "name_source": source_name(symbol.getSource() if symbol else None),
            "signature": to_text(function.getPrototypeString(False, False)),
            "signature_source": source_name(function.getSignatureSource()),
            "calling_convention": to_text(function.getCallingConventionName()),
            "return_type": to_text(function.getReturnType().getDisplayName()),
            "parameters": parameters,
            "size": body.getNumAddresses(),
            "min": body.getMinAddress().getOffset(),
            "max": body.getMaxAddress().getOffset(),
            "section": to_text(block.getName()) if block else None,
            "is_thunk": bool(function.isThunk()),
            "thunk_target": thunk_target,
            "no_return": bool(function.hasNoReturn()),
            "varargs": bool(function.hasVarArgs()),
            "stack_frame_size": function.getStackFrame().getFrameSize(),
            "refs_to": ref_manager.getReferenceCountTo(entry),
        }

        # Assembly and call sites.
        calls = []
        data_refs = []
        asm_lines = []
        instructions = listing.getInstructions(body, True)
        while instructions.hasNext():
            ins = instructions.next()
            site = ins.getAddress()
            asm_lines.append("%x\t%s\t%s" % (site.getOffset(), hex_bytes(ins.getBytes()), ins))
            seen = set()
            for ref in ins.getReferencesFrom():
                if ref.getReferenceType().isFlow():
                    continue
                entry_ref = data_reference(ref)
                if entry_ref is None:
                    continue
                key = (entry_ref["target"], entry_ref["kind"])
                if key in seen:
                    continue
                seen.add(key)
                entry_ref["site"] = site.getOffset()
                data_refs.append(entry_ref)
            flow = ins.getFlowType()
            is_call = flow.isCall()
            is_tail = flow.isJump() and flow.isUnConditional() and not is_call
            if not (is_call or is_tail):
                continue

            targets = []
            for ref in ins.getReferencesFrom():
                rtype = ref.getReferenceType()
                if (is_call and rtype.isCall()) or (is_tail and rtype.isJump()):
                    targets.append(ref.getToAddress())

            if is_tail:
                if not targets and flow.isComputed():
                    # e.g. "JMP RAX": an indirect tail call through a register or memory operand.
                    calls.append({"site": site.getOffset(), "target": None, "kind": "indirect_tailcall"})
                    stats["indirect_calls"] += 1
                    continue
                # Only treat a jump as a tail call when it lands on another function's entry.
                for dest in targets:
                    callee = fm.getFunctionAt(dest)
                    if callee is not None and callee.getEntryPoint() != entry:
                        calls.append({"site": site.getOffset(),
                                      "target": callee.getEntryPoint().getOffset(),
                                      "kind": "tailcall"})
                continue

            if not targets:
                calls.append({"site": site.getOffset(), "target": None, "kind": "indirect"})
                stats["indirect_calls"] += 1
                continue

            for dest in targets:
                callee = fm.getFunctionAt(dest)
                if callee is None:
                    callee = fm.getFunctionContaining(dest)
                kind = "computed" if flow.isComputed() else "direct"
                if callee is not None and callee.isExternal():
                    kind = "external"
                calls.append({
                    "site": site.getOffset(),
                    "target": callee.getEntryPoint().getOffset() if callee is not None and not callee.isExternal() else dest.getOffset(),
                    "target_name": to_text(callee.getName(True)) if callee is not None else None,
                    "kind": kind,
                })

        record["calls"] = calls
        record["data_refs"] = data_refs

        # Pointers to this function stored in data (vtables, callback and registration tables).
        pointer_sources = []
        refs_to = ref_manager.getReferencesTo(entry)
        while refs_to.hasNext() and len(pointer_sources) < MAX_POINTER_SOURCES:
            ref = refs_to.next()
            source = ref.getFromAddress()
            if not source.isMemoryAddress() or listing.getInstructionAt(source) is not None:
                continue
            if fm.getFunctionContaining(source) is not None:
                continue
            block = memory.getBlock(source)
            if block is not None and block.getName() in UNWIND_BLOCKS:
                continue  # exception/unwind tables point at every function
            pointer_sources.append(source.getOffset())
        pointer_sources.sort()
        record["pointer_sources"] = pointer_sources
        stats["data_refs"] += len(data_refs)
        record["asm"] = "\n".join(asm_lines)
        record["blocks"] = basic_blocks(body)
        stats["blocks"] += len(record["blocks"])
        stats["calls"] += len(calls)

        # Decompilation.
        status = "skipped"
        error = None
        pseudocode = None
        if decompiler is not None:
            result = decompiler.decompileFunction(function, options["decompile_timeout"], monitor)
            if result is not None and result.decompileCompleted() and result.getDecompiledFunction() is not None:
                pseudocode = result.getDecompiledFunction().getC()
                status = "complete"
            else:
                error = result.getErrorMessage() if result is not None else "no result"
                status = "timeout" if (result is not None and result.isTimedOut()) else "failed"
        stats["decompile_" + status] += 1
        record["decompile_status"] = status
        record["decompile_error"] = to_text(error) if error else None
        record["pseudocode"] = to_text(pseudocode)

        jsonl.write(json.dumps(record, ensure_ascii=True, sort_keys=True))
        jsonl.write("\n")

        write_csv_row(func_csv, [record["name"], "%x" % entry_off, "%x" % (entry_off - image_base),
                                 record["size"], record["signature"], record["calling_convention"],
                                 record["section"], status])
        for call in calls:
            write_csv_row(call_csv, [record["name"], "%x" % entry_off, "%x" % call["site"],
                                     call.get("target_name") or "",
                                     "" if call["target"] is None else "%x" % call["target"],
                                     call["kind"]])

        if options["files"]:
            file_name = safe_file_name(record["name"]) + "_" + ("%x" % entry_off)
            if pseudocode:
                write_ascii(os.path.join(decomp_dir, file_name + ".c"),
                            ("// FERS reconstructed pseudocode (Ghidra)\n// Function: %s\n// Entry: %x\n\n%s"
                             % (record["name"], entry_off, pseudocode)).encode("ascii", "backslashreplace").decode("ascii"))
            write_ascii(os.path.join(asm_dir, file_name + ".asm.txt"),
                        ("; Function: %s\n; Entry: %x\n\n%s" % (record["name"], entry_off, record["asm"]))
                        .encode("ascii", "backslashreplace").decode("ascii"))

        stats["functions"] += 1
        if stats["functions"] % 1000 == 0:
            elapsed = time.time() - started
            print("FERS: progress %d/%d functions (%.0fs elapsed)" % (stats["functions"], total, elapsed))
finally:
    jsonl.close()
    func_csv.close()
    call_csv.close()
    if decompiler is not None:
        decompiler.dispose()

if cancelled:
    raise RuntimeError("FERS: export cancelled; metadata.json not written")

if os.path.exists(jsonl_final):
    os.remove(jsonl_final)
os.rename(jsonl_tmp, jsonl_final)
stats["vtables"] = export_vtables(os.path.join(out_dir, "vtables.jsonl"))

blocks = []
for b in memory.getBlocks():
    blocks.append({
        "name": to_text(b.getName()),
        "start": b.getStart().getOffset(),
        "end": b.getEnd().getOffset(),
        "size": b.getSize(),
        "read": bool(b.isRead()),
        "write": bool(b.isWrite()),
        "execute": bool(b.isExecute()),
        "initialized": bool(b.isInitialized()),
    })

try:
    from ghidra.framework import Application
    ghidra_version = to_text(Application.getApplicationVersion())
except Exception:
    ghidra_version = None

metadata = {
    "format": "fers-export",
    "format_version": FORMAT_VERSION,
    "program_name": to_text(program.getName()),
    "executable_path": to_text(program.getExecutablePath()),
    "executable_sha256": to_text(program.getExecutableSHA256()),
    "executable_format": to_text(program.getExecutableFormat()),
    "image_base": image_base,
    "language": to_text(program.getLanguageID()),
    "compiler_spec": to_text(program.getCompilerSpec().getCompilerSpecID()),
    "pointer_size": program.getDefaultPointerSize(),
    "ghidra_version": ghidra_version,
    "exported_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    "export_seconds": int(time.time() - started),
    "options": options,
    "stats": stats,
    "memory_blocks": blocks,
}
write_ascii(metadata_path, json.dumps(metadata, ensure_ascii=True, indent=2, sort_keys=True))

print("FERS: export complete")
print("FERS: functions = %d, call sites = %d (indirect %d)" % (
    stats["functions"], stats["calls"], stats["indirect_calls"]))
print("FERS: decompiled = %d, failed = %d, timeout = %d, skipped = %d" % (
    stats["decompile_complete"], stats["decompile_failed"], stats["decompile_timeout"],
    stats["decompile_skipped"]))
print("FERS: output = %s" % out_dir)
