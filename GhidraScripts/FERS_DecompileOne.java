// FERS_DecompileOne.java
// Decompiles a single function from an already-analysed Ghidra project (Java port of FERS_DecompileOne.py,
// identical output; runs on every Ghidra version without Python).
//
// Used by the FERS Function Explorer "Re-decompile" action, normally with:
//   analyzeHeadless <project_dir> <project_name> -process <program> -noanalysis -readOnly
//       -scriptPath <dir> -postScript FERS_DecompileOne.java <entry_hex> <output_json> [timeout_seconds]
//
// Writes a JSON object: {"entry", "status", "pseudocode", "error", "signature"}. Never modifies the program.
// @category FERS

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

import ghidra.app.decompiler.*;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;

public class FERS_DecompileOne extends GhidraScript {

    // JSON identical to Python json.dumps(ensure_ascii=True); same code as FERS_Export.java (scripts are standalone).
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


    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) throw new RuntimeException("FERS: usage FERS_DecompileOne.java <entry_hex> <output_json> [timeout]");

        String entryText = args[0].toLowerCase(Locale.ROOT).replace("0x", "");
        String outPath = args[1];
        int timeout = args.length > 2 ? Integer.parseInt(args[2].trim()) : 300;

        Map<String, Object> result = new LinkedHashMap<>();   // Python dict insertion order
        result.put("entry", Long.parseUnsignedLong(entryText, 16));
        result.put("status", "failed");
        result.put("pseudocode", null);
        result.put("error", null);
        result.put("signature", null);

        Function function = null;
        try {
            Address address = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(Long.parseUnsignedLong(entryText, 16));
            function = currentProgram.getFunctionManager().getFunctionAt(address);
        }
        catch (Exception exc) { result.put("error", "invalid address: " + exc.getMessage()); }

        if (function == null && result.get("error") == null) result.put("error", "no function starts at " + entryText);

        if (function != null) {
            DecompInterface decompiler = new DecompInterface();
            DecompileOptions options = new DecompileOptions();
            options.grabFromProgram(currentProgram);
            decompiler.setOptions(options);
            decompiler.toggleCCode(true);
            decompiler.setSimplificationStyle("decompile");
            try {
                if (!decompiler.openProgram(currentProgram)) result.put("error", String.valueOf(decompiler.getLastMessage()));
                else {
                    DecompileResults res = decompiler.decompileFunction(function, timeout, monitor);
                    if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
                        result.put("status", "complete");
                        result.put("pseudocode", String.valueOf(res.getDecompiledFunction().getC()));
                        result.put("signature", String.valueOf(res.getDecompiledFunction().getSignature()));
                    }
                    else {
                        result.put("status", res != null && res.isTimedOut() ? "timeout" : "failed");
                        result.put("error", res != null ? String.valueOf(res.getErrorMessage()) : "no result");
                    }
                }
            }
            finally { decompiler.dispose(); }
        }

        try (Writer w = new OutputStreamWriter(new FileOutputStream(outPath), StandardCharsets.US_ASCII)) {
            w.write(json(result));
        }
        println("FERS: decompile " + entryText + " -> " + result.get("status"));
    }
}
