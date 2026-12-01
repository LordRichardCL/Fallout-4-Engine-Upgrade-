// FERS_AnalysisOptions.java
// Pre-script for analyzeHeadless: sets Ghidra analysis options before auto-analysis starts.
//   -preScript FERS_AnalysisOptions.java "Decompiler Parameter ID=false" "Create Address Tables=false"
// An unknown option name stops the run and discards the import (ABORT_AND_DELETE): a renamed analyzer in a future
// Ghidra must never turn a requested lighter analysis silently into a different one, and nothing is saved, so FERS
// does not record an analysis.
// @category FERS

import java.util.Map;

import ghidra.app.util.headless.HeadlessScript.HeadlessContinuationOption;

public class FERS_AnalysisOptions extends ghidra.app.util.headless.HeadlessScript {

    @Override
    public void run() throws Exception {
        Map<String, String> current = getCurrentAnalysisOptionsAndValues(currentProgram);
        for (String arg : getScriptArgs()) {
            int eq = arg.lastIndexOf('=');
            String name = eq <= 0 ? arg : arg.substring(0, eq).trim();
            String value = eq <= 0 ? "" : arg.substring(eq + 1).trim();
            if (eq <= 0 || !current.containsKey(name)) {
                printerr("FERS: this Ghidra version has no analysis option named '" + name + "'; stopping without analysis");
                setHeadlessContinuationOption(HeadlessContinuationOption.ABORT_AND_DELETE);
                return;
            }
            setAnalysisOption(currentProgram, name, value);
            println("FERS: analysis option " + name + " = " + value + " (default " + current.get(name) + ")");
        }
    }
}
