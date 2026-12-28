// Ghidra 12.2 Headless script: apply 3dokit AIF metadata & batch-decompile to C.
// Usage (via analyzeHeadless -postScript):
//   Decompile3do.java <meta.json> <out_dir>
//@category 3DO

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.CodeUnit;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.SymbolTable;

import java.io.BufferedWriter;
import java.io.File;
import java.io.FileWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class Decompile3do extends GhidraScript {

    private static class FnSpec {
        long addr;
        String name;
        int insns;
    }

    private static long extractLong(String json, String key, long def) {
        Matcher m = Pattern.compile("\"" + key + "\"\\s*:\\s*(\\d+)").matcher(json);
        return m.find() ? Long.parseLong(m.group(1)) : def;
    }

    private static List<FnSpec> extractFunctions(String json) {
        List<FnSpec> out = new ArrayList<>();
        Matcher m = Pattern.compile(
            "\\{\\s*\"addr\"\\s*:\\s*(\\d+)\\s*,\\s*\"name\"\\s*:\\s*\"([^\"]+)\"\\s*,\\s*\"insns\"\\s*:\\s*(\\d+)\\s*\\}"
        ).matcher(json);
        while (m.find()) {
            FnSpec s = new FnSpec();
            s.addr = Long.parseLong(m.group(1));
            s.name = m.group(2);
            s.insns = Integer.parseInt(m.group(3));
            out.add(s);
        }
        return out;
    }

    private static List<String[]> extractHexMap(String json, String sectionKey) {
        List<String[]> out = new ArrayList<>();
        int idx = json.indexOf("\"" + sectionKey + "\"");
        if (idx < 0) return out;
        int open = json.indexOf('{', idx);
        int close = json.indexOf('}', open);
        if (open < 0 || close < 0) return out;
        String body = json.substring(open + 1, close);
        Matcher m = Pattern.compile("\"0x([0-9a-fA-F]+)\"\\s*:\\s*\"([^\"]+)\"").matcher(body);
        while (m.find()) {
            out.add(new String[] { m.group(1), m.group(2) });
        }
        return out;
    }

    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            printerr("Usage: Decompile3do.java <meta.json> <out_dir>");
            return;
        }
        File metaFile = new File(args[0]);
        File outDir = new File(args[1]);
        outDir.mkdirs();

        String json = Files.readString(metaFile.toPath(), StandardCharsets.UTF_8);
        long bssStart = extractLong(json, "bss_start", 0);
        long bssSize = extractLong(json, "bss_size", 0);
        long fileSize = extractLong(json, "file_size", 0);

        // Ensure BSS memory block exists so Ghidra resolves global pointers cleanly.
        Memory mem = currentProgram.getMemory();
        long mapStart = Math.max(bssStart, fileSize);
        long bssEnd = bssStart + bssSize + 0x20000L; // extra headroom for globals/scratch
        if (bssEnd > mapStart) {
            Address aStart = toAddr(mapStart);
            if (mem.getBlock(aStart) == null) {
                MemoryBlock bss = mem.createUninitializedBlock(".bss", aStart, bssEnd - mapStart, false);
                bss.setRead(true);
                bss.setWrite(true);
                bss.setExecute(false);
                println(String.format("Created .bss block: 0x%x - 0x%x", mapStart, bssEnd));
            }
        }

        // Apply known global labels.
        SymbolTable symtab = currentProgram.getSymbolTable();
        List<String[]> globals = extractHexMap(json, "globals");
        for (String[] g : globals) {
            long addr = Long.parseLong(g[0], 16);
            try {
                symtab.createLabel(toAddr(addr), g[1], SourceType.USER_DEFINED);
            } catch (Exception ignored) {
            }
        }

        // Apply Portfolio SWI / folio comments.
        List<String[]> comments = extractHexMap(json, "comments");
        for (String[] c : comments) {
            long addr = Long.parseLong(c[0], 16);
            setEOLComment(toAddr(addr), c[1]);
        }

        // Create and name every verified function from 3dokit.recomp.discover.
        FunctionManager fm = currentProgram.getFunctionManager();
        List<FnSpec> specs = extractFunctions(json);
        int created = 0;
        for (FnSpec s : specs) {
            Address a = toAddr(s.addr);
            disassemble(a);
            Function f = fm.getFunctionAt(a);
            if (f == null) {
                f = createFunction(a, s.name);
                if (f != null) created++;
            } else {
                try {
                    f.setName(s.name, SourceType.USER_DEFINED);
                } catch (Exception ignored) {
                }
            }
        }
        println(String.format("Functions processed: %d (%d newly created)", specs.size(), created));

        // Re-run analysis briefly so newly created functions get signatures & xrefs.
        analyzeAll(currentProgram);

        // Batch-decompile every function to C pseudocode.
        DecompInterface decomp = new DecompInterface();
        DecompileOptions opts = new DecompileOptions();
        decomp.setOptions(opts);
        decomp.toggleCCode(true);
        decomp.toggleSyntaxTree(false);
        decomp.setSimplificationStyle("decompile");
        if (!decomp.openProgram(currentProgram)) {
            printerr("Failed to open DecompInterface");
            return;
        }

        File allC = new File(outDir, "all_functions.c");
        File indexTxt = new File(outDir, "index.txt");
        specs.sort(Comparator.comparingLong(x -> x.addr));

        int okCount = 0;
        int failCount = 0;
        try (BufferedWriter cw = new BufferedWriter(new FileWriter(allC, StandardCharsets.UTF_8));
             BufferedWriter iw = new BufferedWriter(new FileWriter(indexTxt, StandardCharsets.UTF_8))) {

            cw.write("// Auto-decompiled 3DO ARM60 (ARM:BE:32:v4) C pseudocode via Ghidra 12.2 + 3dokit\n\n");
            for (FnSpec s : specs) {
                Function f = fm.getFunctionAt(toAddr(s.addr));
                if (f == null) {
                    failCount++;
                    continue;
                }
                DecompileResults res = decomp.decompileFunction(f, 30, monitor);
                if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
                    String code = res.getDecompiledFunction().getC();
                    cw.write(String.format("// ============================================================\n"));
                    cw.write(String.format("// 0x%08x  %s  (%d insns)\n", s.addr, f.getName(), s.insns));
                    cw.write(String.format("// ============================================================\n"));
                    cw.write(code);
                    cw.write("\n");
                    iw.write(String.format("0x%08x  %-38s  %5d insns\n", s.addr, f.getName(), s.insns));
                    okCount++;
                } else {
                    failCount++;
                    iw.write(String.format("0x%08x  %-38s  %5d insns  [FAILED]\n", s.addr, f.getName(), s.insns));
                }
            }
        } finally {
            decomp.dispose();
        }

        println(String.format("Decompilation complete: %d OK, %d failed -> %s",
                              okCount, failCount, allC.getAbsolutePath()));
    }
}
