//@category Decompiler
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class DecompAt extends GhidraScript {
  public void run() throws Exception {
    String[] a = getScriptArgs();
    String out = a[0];
    DecompInterface d = new DecompInterface();
    d.openProgram(currentProgram);
    PrintWriter w = new PrintWriter(new FileWriter(out));
    Set<Long> done = new HashSet<>();
    for (int i = 1; i < a.length; i++) {
      Address ad = toAddr(Long.parseLong(a[i], 16));
      Function f = getFunctionContaining(ad);
      if (f == null) { disassemble(ad); f = createFunction(ad, null); }
      if (f == null) { w.println("// no function at " + a[i]); continue; }
      if (!done.add(f.getEntryPoint().getOffset())) continue;
      DecompileResults r = d.decompileFunction(f, 120, monitor);
      w.println("// ===== " + f.getName() + " @ " + f.getEntryPoint() + " (query " + a[i] + ")");
      // callers
      StringBuilder cs = new StringBuilder("// callers:");
      for (Reference ref : getReferencesTo(f.getEntryPoint())) cs.append(" ").append(ref.getFromAddress());
      w.println(cs);
      if (r.decompileCompleted()) w.println(r.getDecompiledFunction().getC()); else w.println("// decompile failed");
    }
    w.close();
  }
}
