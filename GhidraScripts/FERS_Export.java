// FERS_Export.java
// Exports a Ghidra program to the FERS export format (format version 4).
//
// Java port of FERS_Export.py with byte-identical output (checked in CI). Java scripts run on every Ghidra
// version with no extra setup; Python needs PyGhidra or the Jython extension from Ghidra 12 on.
//
// Run by analyzeHeadless as a -postScript after auto-analysis:
//   -postScript FERS_Export.java <output_dir> [decompile=1] [decompile_timeout=60] [files=0] [max_functions=0]
//
// Output (in <output_dir>):
//   functions.jsonl       one JSON object per function (metadata, calls, assembly, pseudocode)
//   vtables.jsonl         one JSON object per vtable labelled by Ghidra's RTTI analysis (class, slots)
//   metadata.json         program metadata; written LAST, so its presence means the export finished
//   FunctionDatabase.csv  compact function table (kept for Phase 1 compatibility)
//   FunctionCalls.csv     call-site table (kept for Phase 1 compatibility)
//   Decompiled/, Assembly/  optional per-function text files (files=1)
//
// Resumable (FERS passes resume_key=<id of the saved analysis>): every 100 functions or 30 s the output files are
// flushed and export_checkpoint.txt records their sizes, the last exported entry and the statistics. A run with the
// same resume_key, program SHA-256 and options truncates the files to the checkpoint and continues after that entry,
// so stopping the export, closing FERS or restarting the PC loses at most the last checkpoint interval. Without
// resume_key the script behaves exactly like FERS_Export.py.
//
// The script is read-only with respect to the program: it never changes the database.
// @category FERS

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.text.SimpleDateFormat;
import java.util.*;

import ghidra.app.decompiler.*;
import ghidra.app.script.GhidraScript;
import ghidra.framework.Application;
import ghidra.program.model.address.*;
import ghidra.program.model.block.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;

public class FERS_Export extends GhidraScript {

    static final int FORMAT_VERSION = 4;
    static final int MAX_STRING = 300;
    static final int MAX_VTABLE_SLOTS = 2048;
    static final int MAX_POINTER_SOURCES = 500;
    static final Set<String> UNWIND_BLOCKS = new HashSet<>(Arrays.asList(".pdata", ".xdata"));

    Listing listing;
    Memory memory;
    FunctionManager fm;
    ReferenceManager refManager;
    SymbolTable symbolTable;
    BasicBlockModel blockModel;

    // ------------------------------------------------------------------ JSON identical to Python's
    // json.dumps(obj, ensure_ascii=True, sort_keys=True[, indent=2]); maps are TreeMaps (or LinkedHashMaps).

    static String json(Object value) { StringBuilder sb = new StringBuilder(); writeJson(sb, value, -1, 0); return sb.toString(); }
    static String jsonIndented(Object value) { StringBuilder sb = new StringBuilder(); writeJson(sb, value, 2, 0); return sb.toString(); }

    static void newline(StringBuilder sb, int indent, int level) {
        sb.append('\n');
        for (int i = 0; i < indent * level; i++) sb.append(' ');
    }

    @SuppressWarnings("unchecked")
    static void writeJson(StringBuilder sb, Object v, int indent, int level) {
        if (v == null) sb.append("null");
        else if (v instanceof Boolean) sb.append(((Boolean) v) ? "true" : "false");
        else if (v instanceof Number) sb.append(v.toString());
        else if (v instanceof String) writeString(sb, (String) v);
        else if (v instanceof Map) {
            Map<String, Object> m = (Map<String, Object>) v;
            if (m.isEmpty()) { sb.append("{}"); return; }
            sb.append('{');
            boolean first = true;
            for (Map.Entry<String, Object> e : m.entrySet()) {
                if (!first) sb.append(indent < 0 ? ", " : ",");
                if (indent >= 0) newline(sb, indent, level + 1);
                first = false;
                writeString(sb, e.getKey());
                sb.append(": ");
                writeJson(sb, e.getValue(), indent, level + 1);
            }
            if (indent >= 0) newline(sb, indent, level);
            sb.append('}');
        }
        else if (v instanceof List) {
            List<Object> l = (List<Object>) v;
            if (l.isEmpty()) { sb.append("[]"); return; }
            sb.append('[');
            for (int i = 0; i < l.size(); i++) {
                if (i > 0) sb.append(indent < 0 ? ", " : ",");
                if (indent >= 0) newline(sb, indent, level + 1);
                writeJson(sb, l.get(i), indent, level + 1);
            }
            if (indent >= 0) newline(sb, indent, level);
            sb.append(']');
        }
        else writeString(sb, v.toString());
    }

    static void writeString(StringBuilder sb, String s) {
        sb.append('"');
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            switch (c) {
                case '"': sb.append("\\\""); break;
                case '\\': sb.append("\\\\"); break;
                case '\n': sb.append("\\n"); break;
                case '\r': sb.append("\\r"); break;
                case '\t': sb.append("\\t"); break;
                case '\b': sb.append("\\b"); break;
                case '\f': sb.append("\\f"); break;
                default:
                    if (c < 0x20 || c > 0x7e) sb.append(String.format("\\u%04x", (int) c));
                    else sb.append(c);
            }
        }
        sb.append('"');
    }

    // ------------------------------------------------------------------ text helpers (Python equivalents)

    static String toText(Object value) { return value == null ? null : value.toString(); }

    /** Python text.encode("ascii", "backslashreplace").decode("ascii"). */
    static String backslashReplace(String s) {
        StringBuilder sb = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); ) {
            int cp = s.codePointAt(i);
            i += Character.charCount(cp);
            if (cp < 0x80) sb.append((char) cp);
            else if (cp < 0x100) sb.append(String.format("\\x%02x", cp));
            else if (cp < 0x10000) sb.append(String.format("\\u%04x", cp));
            else sb.append(String.format("\\U%08x", cp));
        }
        return sb.toString();
    }

    /** Python text[:n] (code points). */
    static String prefix(String s, int n) {
        if (s.codePointCount(0, s.length()) <= n) return s;
        return s.substring(0, s.offsetByCodePoints(0, n));
    }

    static String csvField(Object value) {
        String text = value == null ? "" : value.toString();
        if (text.indexOf(',') >= 0 || text.indexOf('"') >= 0 || text.indexOf('\r') >= 0 || text.indexOf('\n') >= 0)
            text = "\"" + text.replace("\"", "\"\"") + "\"";
        return text;
    }

    static void writeCsvRow(Writer w, Object... values) throws IOException {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < values.length; i++) {
            if (i > 0) sb.append(',');
            sb.append(csvField(values[i]));
        }
        sb.append('\n');
        w.write(backslashReplace(sb.toString()));
    }

    static String safeFileName(String value) {
        String s = value.replaceAll("[^A-Za-z0-9_.-]", "_");
        return prefix(s, 90);
    }

    static String hex(long v) { return Long.toHexString(v); }

    static String hexBytes(byte[] raw) {
        StringBuilder sb = new StringBuilder(raw.length * 2);
        for (byte b : raw) sb.append(String.format("%02x", b & 0xFF));
        return sb.toString();
    }

    static Writer open(String path) throws IOException {
        return new BufferedWriter(new OutputStreamWriter(new FileOutputStream(path), StandardCharsets.US_ASCII));
    }

    /** An output file that can be flushed and measured for checkpoints, and reopened at a checkpointed size. */
    static final class Output implements Closeable {
        final FileOutputStream stream;
        final Writer writer;
        Output(String path, long resumeAt) throws IOException {
            if (resumeAt >= 0) {
                try (RandomAccessFile raf = new RandomAccessFile(path, "rw")) { raf.setLength(resumeAt); }
                stream = new FileOutputStream(path, true);
            }
            else stream = new FileOutputStream(path, false);
            writer = new BufferedWriter(new OutputStreamWriter(stream, StandardCharsets.US_ASCII));
        }
        long flushedSize() throws IOException { writer.flush(); stream.flush(); return stream.getChannel().size(); }
        @Override public void close() throws IOException { writer.close(); }
    }

    static Map<String, String> readCheckpoint(File file) {
        Map<String, String> m = new HashMap<>();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                int eq = line.indexOf('=');
                if (eq > 0) m.put(line.substring(0, eq), line.substring(eq + 1));
            }
        }
        catch (IOException e) { return null; }
        return m;
    }

    static void writeCheckpoint(File file, Map<String, String> values) throws IOException {
        File tmp = new File(file.getPath() + ".tmp");
        try (Writer w = new OutputStreamWriter(new FileOutputStream(tmp), StandardCharsets.UTF_8)) {
            for (Map.Entry<String, String> e : values.entrySet()) w.write(e.getKey() + "=" + e.getValue() + "\n");
        }
        Files.move(tmp.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    static void writeAscii(String path, String text) throws IOException {
        try (Writer w = open(path)) { w.write(text); }
    }

    static String edgeKind(FlowType flow) {
        if (flow.isComputed() && flow.isJump()) return "switch";
        if (flow.isConditional()) return "taken";
        if (flow.isFallthrough()) return "fallthrough";
        if (flow.isJump()) return "jump";
        return "other";
    }

    // ------------------------------------------------------------------ export pieces

    List<Object> basicBlocks(AddressSetView body) throws Exception {
        List<Map<String, Object>> blocks = new ArrayList<>();
        CodeBlockIterator iterator = blockModel.getCodeBlocksContaining(body, monitor);
        while (iterator.hasNext()) {
            CodeBlock block = iterator.next();
            List<Object[]> successors = new ArrayList<>();
            CodeBlockReferenceIterator destinations = block.getDestinations(monitor);
            while (destinations.hasNext()) {
                CodeBlockReference ref = destinations.next();
                FlowType flow = ref.getFlowType();
                if (flow.isCall()) continue;
                Address dest = ref.getDestinationAddress();
                if (dest == null || !body.contains(dest)) continue;
                successors.add(new Object[] { dest.getOffset(), edgeKind(flow) });
            }
            successors.sort((a, b) -> {
                int c = Long.compare((Long) a[0], (Long) b[0]);
                return c != 0 ? c : ((String) a[1]).compareTo((String) b[1]);
            });
            List<Object> succ = new ArrayList<>();
            for (Object[] s : successors) succ.add(Arrays.asList(s[0], s[1]));
            Map<String, Object> m = new TreeMap<>();
            m.put("start", block.getFirstStartAddress().getOffset());
            m.put("end", block.getMaxAddress().getOffset());
            m.put("succ", succ);
            blocks.add(m);
        }
        blocks.sort(Comparator.comparingLong(m -> (Long) m.get("start")));
        return new ArrayList<>(blocks);
    }

    /** Classifies a non-flow reference; returns null for stack/register/external refs. */
    Map<String, Object> dataReference(Reference ref) {
        Address to = ref.getToAddress();
        if (to == null || !to.isMemoryAddress() || to.isExternalAddress()) return null;
        // Import-table slots (read by "CALL qword ptr [->KERNEL32.DLL::X]") are covered by the external call.
        for (Reference slotRef : refManager.getReferencesFrom(to))
            if (slotRef.isExternalReference()) return null;
        Map<String, Object> entry = new TreeMap<>();
        entry.put("target", to.getOffset());
        Function targetFn = fm.getFunctionAt(to);
        Data data = listing.getDefinedDataAt(to);
        if (targetFn != null) entry.put("kind", "funcptr");
        else if (data != null && data.hasStringValue()) {
            entry.put("kind", "string");
            Object value = data.getValue();
            String text = value != null ? value.toString() : "";
            entry.put("value", prefix(text, MAX_STRING));
        }
        else {
            RefType rtype = ref.getReferenceType();
            entry.put("kind", rtype.isWrite() ? "write" : rtype.isRead() ? "read" : "data");
        }
        return entry;
    }

    /** Writes vtables found by RTTI analysis: symbols named vftable (MSVC) or vtable (Itanium). */
    int exportVtables(String path) throws IOException {
        int count = 0;
        int pointerSize = currentProgram.getDefaultPointerSize();
        try (Writer w = open(path)) {
            for (String name : new String[] { "vftable", "vtable" }) {
                SymbolIterator symbols = symbolTable.getSymbols(name);
                while (symbols.hasNext()) {
                    Symbol symbol = symbols.next();
                    Address address = symbol.getAddress();
                    if (!address.isMemoryAddress()) continue;
                    List<Object> slots = new ArrayList<>();
                    for (int i = 0; i < MAX_VTABLE_SLOTS; i++) {
                        Function target;
                        try {
                            Address slotAddress = address.add((long) i * pointerSize);
                            if (i > 0 && symbolTable.getPrimarySymbol(slotAddress) != null) break;   // next labelled object
                            long value = pointerSize == 8 ? memory.getLong(slotAddress) : (memory.getInt(slotAddress) & 0xFFFFFFFFL);
                            target = fm.getFunctionAt(address.getNewAddress(value));
                        }
                        catch (Exception e) { break; }
                        if (target == null) break;
                        slots.add(target.getEntryPoint().getOffset());
                    }
                    if (slots.isEmpty()) continue;
                    Map<String, Object> record = new TreeMap<>();
                    record.put("address", address.getOffset());
                    record.put("class", toText(symbol.getParentNamespace().getName(true)));
                    record.put("slots", slots);
                    w.write(json(record));
                    w.write("\n");
                    count++;
                }
            }
        }
        return count;
    }

    // ------------------------------------------------------------------ main

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) throw new RuntimeException("FERS: output directory argument is required");

        String outDir = new File(args[0]).getAbsolutePath();
        Map<String, Object> options = new TreeMap<>();
        options.put("decompile", 1);
        options.put("decompile_timeout", 60);
        options.put("files", 0);
        options.put("max_functions", 0);
        String resumeKey = "";
        long stopAfter = 0;   // tests: simulate an interruption after N functions (checkpoint written, metadata not)
        for (int i = 1; i < args.length; i++) {
            String item = args[i];
            int eq = item.indexOf('=');
            if (eq < 0) continue;
            String key = item.substring(0, eq).trim().toLowerCase(Locale.ROOT);
            if (key.equals("resume_key")) { resumeKey = item.substring(eq + 1).trim(); continue; }   // not an export option
            if (key.equals("stop_after")) { stopAfter = Long.parseLong(item.substring(eq + 1).trim()); continue; }   // tests only
            if (!options.containsKey(key)) continue;
            try { options.put(key, Integer.parseInt(item.substring(eq + 1).trim())); }
            catch (NumberFormatException e) { printerr("FERS: ignoring invalid option " + item); }
        }
        int optDecompile = (Integer) options.get("decompile");
        int optTimeout = (Integer) options.get("decompile_timeout");
        int optFiles = (Integer) options.get("files");
        int limit = (Integer) options.get("max_functions");

        new File(outDir).mkdirs();
        String decompDir = Paths.get(outDir, "Decompiled").toString();
        String asmDir = Paths.get(outDir, "Assembly").toString();
        if (optFiles != 0) { new File(decompDir).mkdirs(); new File(asmDir).mkdirs(); }

        // Remove a stale completion marker so an interrupted run can never look complete.
        File metadataFile = new File(outDir, "metadata.json");
        if (metadataFile.exists()) metadataFile.delete();

        Program program = currentProgram;
        listing = program.getListing();
        memory = program.getMemory();
        fm = program.getFunctionManager();
        refManager = program.getReferenceManager();
        symbolTable = program.getSymbolTable();
        long imageBase = program.getImageBase().getOffset();
        blockModel = new BasicBlockModel(program);

        DecompInterface decompiler = null;
        if (optDecompile != 0) {
            decompiler = new DecompInterface();
            DecompileOptions decompOptions = new DecompileOptions();
            decompOptions.grabFromProgram(program);
            decompiler.setOptions(decompOptions);
            decompiler.toggleCCode(true);
            decompiler.setSimplificationStyle("decompile");
            if (!decompiler.openProgram(program)) {
                printerr("FERS: decompiler failed to open program: " + decompiler.getLastMessage());
                decompiler = null;
            }
        }

        int total = fm.getFunctionCount();
        for (FunctionIterator ext = fm.getExternalFunctions(); ext.hasNext(); ext.next()) total--;
        println(String.format("FERS: exporting %d functions (decompile=%d, timeout=%ds)", total, decompiler != null ? 1 : 0, optTimeout));

        Map<String, Object> stats = new TreeMap<>();
        for (String k : new String[] { "functions", "calls", "indirect_calls", "blocks", "data_refs", "vtables",
                                       "decompile_complete", "decompile_failed", "decompile_timeout", "decompile_skipped" })
            stats.put(k, 0L);

        String jsonlTmp = Paths.get(outDir, "functions.jsonl.partial").toString();
        String jsonlFinal = Paths.get(outDir, "functions.jsonl").toString();
        String funcCsvPath = Paths.get(outDir, "FunctionDatabase.csv").toString();
        String callCsvPath = Paths.get(outDir, "FunctionCalls.csv").toString();
        File checkpointFile = new File(outDir, "export_checkpoint.txt");
        long started = System.currentTimeMillis();
        boolean cancelled = false;

        // Resume from a checkpoint written for the same saved analysis, program and options.
        String sha = String.valueOf(program.getExecutableSHA256());
        String optionText = options.toString();
        Map<String, String> checkpoint = resumeKey.isEmpty() || !checkpointFile.exists() ? null : readCheckpoint(checkpointFile);
        long resumeJsonl = -1, resumeFunc = -1, resumeCall = -1, priorMillis = 0;
        Long resumeAfter = null;
        if (checkpoint != null) {
            try {
                boolean same = "1".equals(checkpoint.get("checkpoint_version")) && resumeKey.equals(checkpoint.get("resume_key")) &&
                               sha.equals(checkpoint.get("sha256")) && optionText.equals(checkpoint.get("options"));
                long j = Long.parseLong(checkpoint.get("jsonl_bytes"));
                long f = Long.parseLong(checkpoint.get("function_csv_bytes"));
                long c = Long.parseLong(checkpoint.get("call_csv_bytes"));
                boolean filesOk = new File(jsonlTmp).length() >= j && new File(funcCsvPath).length() >= f && new File(callCsvPath).length() >= c;
                if (same && filesOk) {
                    resumeJsonl = j; resumeFunc = f; resumeCall = c;
                    resumeAfter = Long.parseLong(checkpoint.get("last_entry"), 16);
                    priorMillis = Long.parseLong(checkpoint.get("elapsed_ms"));
                    for (String k : new ArrayList<>(stats.keySet())) stats.put(k, Long.parseLong(checkpoint.get("stat." + k)));
                }
                else println("FERS: checkpoint does not match this analysis or these options; exporting from the start");
            }
            catch (RuntimeException e) {
                println("FERS: unreadable checkpoint (" + e + "); exporting from the start");
                resumeJsonl = resumeFunc = resumeCall = -1; resumeAfter = null; priorMillis = 0;
                for (String k : new ArrayList<>(stats.keySet())) stats.put(k, 0L);
            }
        }
        if (resumeAfter == null) checkpointFile.delete();
        else println(String.format("FERS: resuming export after %d functions (last entry %x)", stats.get("functions"), resumeAfter));

        long lastCheckpoint = System.currentTimeMillis();
        long sinceCheckpoint = 0;
        Long lastEntry = resumeAfter;

        try (Output jsonlOut = new Output(jsonlTmp, resumeJsonl);
             Output funcOut = new Output(funcCsvPath, resumeFunc);
             Output callOut = new Output(callCsvPath, resumeCall)) {
            Writer jsonl = jsonlOut.writer, funcCsv = funcOut.writer, callCsv = callOut.writer;
            if (resumeAfter == null) {
                writeCsvRow(funcCsv, "Function", "Entry Address", "RVA", "Size", "Signature", "Calling Convention", "Section", "Decompilation");
                writeCsvRow(callCsv, "Calling Function", "Caller Entry", "Call Site", "Called Function", "Call Destination", "Kind");
            }

            try {
                for (Function function : fm.getFunctions(true)) {
                    if (monitor.isCancelled()) { cancelled = true; println("FERS: cancelled"); break; }
                    if (limit != 0 && (Long) stats.get("functions") >= limit) break;

                    Address entry = function.getEntryPoint();
                    long entryOff = entry.getOffset();
                    if (resumeAfter != null && Long.compareUnsigned(entryOff, resumeAfter) <= 0) continue;   // already exported
                    AddressSetView body = function.getBody();
                    MemoryBlock block = memory.getBlock(entry);
                    Symbol symbol = function.getSymbol();
                    Long thunkTarget = null;
                    if (function.isThunk()) {
                        Function thunked = function.getThunkedFunction(false);
                        if (thunked != null && !thunked.isExternal()) thunkTarget = thunked.getEntryPoint().getOffset();
                    }

                    List<Object> parameters = new ArrayList<>();
                    for (Parameter p : function.getParameters()) {
                        Map<String, Object> pm = new TreeMap<>();
                        pm.put("ordinal", p.getOrdinal());
                        pm.put("name", toText(p.getName()));
                        pm.put("type", toText(p.getDataType().getDisplayName()));
                        pm.put("storage", toText(p.getVariableStorage()));
                        parameters.add(pm);
                    }

                    Map<String, Object> record = new TreeMap<>();
                    record.put("entry", entryOff);
                    record.put("name", toText(function.getName()));
                    record.put("full_name", toText(function.getName(true)));
                    record.put("name_source", symbol != null && symbol.getSource() != null ? symbol.getSource().toString() : null);
                    record.put("signature", toText(function.getPrototypeString(false, false)));
                    record.put("signature_source", function.getSignatureSource() == null ? null : function.getSignatureSource().toString());
                    record.put("calling_convention", toText(function.getCallingConventionName()));
                    record.put("return_type", toText(function.getReturnType().getDisplayName()));
                    record.put("parameters", parameters);
                    record.put("size", body.getNumAddresses());
                    record.put("min", body.getMinAddress().getOffset());
                    record.put("max", body.getMaxAddress().getOffset());
                    record.put("section", block != null ? toText(block.getName()) : null);
                    record.put("is_thunk", function.isThunk());
                    record.put("thunk_target", thunkTarget);
                    record.put("no_return", function.hasNoReturn());
                    record.put("varargs", function.hasVarArgs());
                    record.put("stack_frame_size", function.getStackFrame().getFrameSize());
                    record.put("refs_to", refManager.getReferenceCountTo(entry));

                    // Assembly and call sites.
                    List<Object> calls = new ArrayList<>();
                    List<Object> dataRefs = new ArrayList<>();
                    List<String> asmLines = new ArrayList<>();
                    InstructionIterator instructions = listing.getInstructions(body, true);
                    while (instructions.hasNext()) {
                        Instruction ins = instructions.next();
                        Address site = ins.getAddress();
                        asmLines.add(hex(site.getOffset()) + "\t" + hexBytes(ins.getBytes()) + "\t" + ins);
                        Set<String> seen = new HashSet<>();
                        for (Reference ref : ins.getReferencesFrom()) {
                            if (ref.getReferenceType().isFlow()) continue;
                            Map<String, Object> entryRef = dataReference(ref);
                            if (entryRef == null) continue;
                            String key = entryRef.get("target") + "/" + entryRef.get("kind");
                            if (!seen.add(key)) continue;
                            entryRef.put("site", site.getOffset());
                            dataRefs.add(entryRef);
                        }
                        FlowType flow = ins.getFlowType();
                        boolean isCall = flow.isCall();
                        boolean isTail = flow.isJump() && flow.isUnConditional() && !isCall;
                        if (!(isCall || isTail)) continue;

                        List<Address> targets = new ArrayList<>();
                        for (Reference ref : ins.getReferencesFrom()) {
                            RefType rtype = ref.getReferenceType();
                            if ((isCall && rtype.isCall()) || (isTail && rtype.isJump())) targets.add(ref.getToAddress());
                        }

                        if (isTail) {
                            if (targets.isEmpty() && flow.isComputed()) {
                                // e.g. "JMP RAX": an indirect tail call through a register or memory operand.
                                Map<String, Object> c = new TreeMap<>();
                                c.put("site", site.getOffset()); c.put("target", null); c.put("kind", "indirect_tailcall");
                                calls.add(c);
                                stats.put("indirect_calls", (Long) stats.get("indirect_calls") + 1);
                                continue;
                            }
                            // Only treat a jump as a tail call when it lands on another function's entry.
                            for (Address dest : targets) {
                                Function callee = fm.getFunctionAt(dest);
                                if (callee != null && !callee.getEntryPoint().equals(entry)) {
                                    Map<String, Object> c = new TreeMap<>();
                                    c.put("site", site.getOffset()); c.put("target", callee.getEntryPoint().getOffset()); c.put("kind", "tailcall");
                                    calls.add(c);
                                }
                            }
                            continue;
                        }

                        if (targets.isEmpty()) {
                            Map<String, Object> c = new TreeMap<>();
                            c.put("site", site.getOffset()); c.put("target", null); c.put("kind", "indirect");
                            calls.add(c);
                            stats.put("indirect_calls", (Long) stats.get("indirect_calls") + 1);
                            continue;
                        }

                        for (Address dest : targets) {
                            Function callee = fm.getFunctionAt(dest);
                            if (callee == null) callee = fm.getFunctionContaining(dest);
                            String kind = flow.isComputed() ? "computed" : "direct";
                            if (callee != null && callee.isExternal()) kind = "external";
                            Map<String, Object> c = new TreeMap<>();
                            c.put("site", site.getOffset());
                            c.put("target", callee != null && !callee.isExternal() ? callee.getEntryPoint().getOffset() : dest.getOffset());
                            c.put("target_name", callee != null ? toText(callee.getName(true)) : null);
                            c.put("kind", kind);
                            calls.add(c);
                        }
                    }

                    record.put("calls", calls);
                    record.put("data_refs", dataRefs);

                    // Pointers to this function stored in data (vtables, callback and registration tables).
                    List<Long> pointerSources = new ArrayList<>();
                    ReferenceIterator refsTo = refManager.getReferencesTo(entry);
                    while (refsTo.hasNext() && pointerSources.size() < MAX_POINTER_SOURCES) {
                        Reference ref = refsTo.next();
                        Address source = ref.getFromAddress();
                        if (!source.isMemoryAddress() || listing.getInstructionAt(source) != null) continue;
                        if (fm.getFunctionContaining(source) != null) continue;
                        MemoryBlock sourceBlock = memory.getBlock(source);
                        if (sourceBlock != null && UNWIND_BLOCKS.contains(sourceBlock.getName())) continue;   // unwind tables
                        pointerSources.add(source.getOffset());
                    }
                    Collections.sort(pointerSources);
                    record.put("pointer_sources", new ArrayList<Object>(pointerSources));
                    stats.put("data_refs", (Long) stats.get("data_refs") + dataRefs.size());
                    String asm = String.join("\n", asmLines);
                    record.put("asm", asm);
                    List<Object> blocks = basicBlocks(body);
                    record.put("blocks", blocks);
                    stats.put("blocks", (Long) stats.get("blocks") + blocks.size());
                    stats.put("calls", (Long) stats.get("calls") + calls.size());

                    // Decompilation.
                    String status = "skipped";
                    String error = null;
                    String pseudocode = null;
                    if (decompiler != null) {
                        DecompileResults result = decompiler.decompileFunction(function, optTimeout, monitor);
                        if (result != null && result.decompileCompleted() && result.getDecompiledFunction() != null) {
                            pseudocode = result.getDecompiledFunction().getC();
                            status = "complete";
                        }
                        else {
                            error = result != null ? result.getErrorMessage() : "no result";
                            status = (result != null && result.isTimedOut()) ? "timeout" : "failed";
                        }
                    }
                    stats.put("decompile_" + status, (Long) stats.get("decompile_" + status) + 1);
                    record.put("decompile_status", status);
                    record.put("decompile_error", error != null && !error.isEmpty() ? error : null);
                    record.put("pseudocode", pseudocode);

                    jsonl.write(json(record));
                    jsonl.write("\n");

                    String name = (String) record.get("name");
                    writeCsvRow(funcCsv, name, hex(entryOff), hex(entryOff - imageBase), record.get("size"), record.get("signature"),
                                record.get("calling_convention"), record.get("section"), status);
                    for (Object o : calls) {
                        @SuppressWarnings("unchecked") Map<String, Object> call = (Map<String, Object>) o;
                        Object targetName = call.get("target_name");
                        Object target = call.get("target");
                        writeCsvRow(callCsv, name, hex(entryOff), hex((Long) call.get("site")),
                                    targetName == null || targetName.toString().isEmpty() ? "" : targetName,
                                    target == null ? "" : hex((Long) target), call.get("kind"));
                    }

                    if (optFiles != 0) {
                        String fileName = safeFileName(name) + "_" + hex(entryOff);
                        if (pseudocode != null && !pseudocode.isEmpty())
                            writeAscii(Paths.get(decompDir, fileName + ".c").toString(), backslashReplace(
                                "// FERS reconstructed pseudocode (Ghidra)\n// Function: " + name + "\n// Entry: " + hex(entryOff) + "\n\n" + pseudocode));
                        writeAscii(Paths.get(asmDir, fileName + ".asm.txt").toString(), backslashReplace(
                            "; Function: " + name + "\n; Entry: " + hex(entryOff) + "\n\n" + asm));
                    }

                    long done = (Long) stats.get("functions") + 1;
                    stats.put("functions", done);
                    lastEntry = entryOff;
                    if (done % 1000 == 0)
                        println(String.format("FERS: progress %d/%d functions (%.0fs elapsed)", done, total,
                            (priorMillis + System.currentTimeMillis() - started) / 1000.0));

                    boolean stopNow = stopAfter > 0 && done >= stopAfter;
                    if (!resumeKey.isEmpty() && (stopNow || ++sinceCheckpoint >= 100 || System.currentTimeMillis() - lastCheckpoint >= 30_000)) {
                        Map<String, String> cp = new LinkedHashMap<>();
                        cp.put("checkpoint_version", "1");
                        cp.put("resume_key", resumeKey);
                        cp.put("sha256", sha);
                        cp.put("options", optionText);
                        cp.put("last_entry", hex(lastEntry));
                        cp.put("jsonl_bytes", Long.toString(jsonlOut.flushedSize()));
                        cp.put("function_csv_bytes", Long.toString(funcOut.flushedSize()));
                        cp.put("call_csv_bytes", Long.toString(callOut.flushedSize()));
                        cp.put("elapsed_ms", Long.toString(priorMillis + System.currentTimeMillis() - started));
                        for (Map.Entry<String, Object> e : stats.entrySet()) cp.put("stat." + e.getKey(), e.getValue().toString());
                        writeCheckpoint(checkpointFile, cp);
                        sinceCheckpoint = 0;
                        lastCheckpoint = System.currentTimeMillis();
                    }
                    if (stopNow) throw new RuntimeException("FERS: stopped after " + done + " functions (stop_after, simulated interruption)");
                }
            }
            finally {
                if (decompiler != null) decompiler.dispose();
            }
        }

        if (cancelled) throw new RuntimeException("FERS: export cancelled; metadata.json not written");

        Files.move(Paths.get(jsonlTmp), Paths.get(jsonlFinal), StandardCopyOption.REPLACE_EXISTING);
        stats.put("vtables", (long) exportVtables(Paths.get(outDir, "vtables.jsonl").toString()));

        List<Object> memoryBlocks = new ArrayList<>();
        for (MemoryBlock b : memory.getBlocks()) {
            Map<String, Object> m = new TreeMap<>();
            m.put("name", toText(b.getName()));
            m.put("start", b.getStart().getOffset());
            m.put("end", b.getEnd().getOffset());
            m.put("size", b.getSize());
            m.put("read", b.isRead());
            m.put("write", b.isWrite());
            m.put("execute", b.isExecute());
            m.put("initialized", b.isInitialized());
            memoryBlocks.add(m);
        }

        String ghidraVersion;
        try { ghidraVersion = toText(Application.getApplicationVersion()); }
        catch (Exception e) { ghidraVersion = null; }

        SimpleDateFormat utc = new SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.ROOT);
        utc.setTimeZone(TimeZone.getTimeZone("UTC"));

        Map<String, Object> metadata = new TreeMap<>();
        metadata.put("format", "fers-export");
        metadata.put("format_version", FORMAT_VERSION);
        metadata.put("program_name", toText(program.getName()));
        metadata.put("executable_path", toText(program.getExecutablePath()));
        metadata.put("executable_sha256", toText(program.getExecutableSHA256()));
        metadata.put("executable_format", toText(program.getExecutableFormat()));
        metadata.put("image_base", imageBase);
        metadata.put("language", toText(program.getLanguageID()));
        metadata.put("compiler_spec", toText(program.getCompilerSpec().getCompilerSpecID()));
        metadata.put("pointer_size", program.getDefaultPointerSize());
        metadata.put("ghidra_version", ghidraVersion);
        metadata.put("exported_utc", utc.format(new Date()));
        metadata.put("export_seconds", (priorMillis + System.currentTimeMillis() - started) / 1000);
        metadata.put("options", options);
        metadata.put("stats", stats);
        metadata.put("memory_blocks", memoryBlocks);
        writeAscii(metadataFile.getPath(), jsonIndented(metadata));
        checkpointFile.delete();

        println("FERS: export complete");
        println(String.format("FERS: functions = %d, call sites = %d (indirect %d)",
            stats.get("functions"), stats.get("calls"), stats.get("indirect_calls")));
        println(String.format("FERS: decompiled = %d, failed = %d, timeout = %d, skipped = %d",
            stats.get("decompile_complete"), stats.get("decompile_failed"), stats.get("decompile_timeout"), stats.get("decompile_skipped")));
        println("FERS: output = " + outDir);
    }
}
