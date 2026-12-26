import java.io.*;
import java.util.*;

public class Errors1 {
    static class AppException extends Exception { final int code; AppException(String m, int code) { super(m); this.code = code; } AppException(String m, Throwable cause) { super(m, cause); code = -1; } }
    static class Res implements AutoCloseable { final String n; Res(String n) { this.n = n; System.out.println("open " + n); } void use(boolean fail) { if (fail) throw new IllegalStateException("use " + n); System.out.println("use " + n); } @Override public void close() { System.out.println("close " + n); } }
    static class BadClose implements AutoCloseable { public void close() throws IOException { throw new IOException("close failed"); } }
    static int f(int n) { try { if (n == 0) throw new RuntimeException("zero"); return n; } catch (RuntimeException e) { return -1; } finally { System.out.print("fin" + n + " "); } }
    @SuppressWarnings("finally") static int g() { try { return 1; } finally { return 2; } }
    static int h() { int x = 1; try { return x; } finally { x = 5; } }
    static void check(int v) throws AppException { if (v > 2) throw new AppException("too big: " + v, v); }
    static void wrap() throws AppException { try { Object o = null; o.toString(); } catch (NullPointerException e) { throw new AppException("wrapped", e); } }
    static int depth = 0; static void recurse() { depth++; recurse(); }
    public static void main(String[] args) {
        System.out.println(f(0) + " " + f(3)); System.out.println(g() + " " + h());
        try { check(1); check(5); } catch (AppException e) { System.out.println(e.getMessage() + " " + e.code + " " + e); }
        try { wrap(); } catch (AppException e) { System.out.println(e.getMessage() + " <- " + e.getCause().getClass().getName()); }
        try (Res a = new Res("A"); Res b = new Res("B")) { a.use(false); b.use(true); } catch (IllegalStateException e) { System.out.println("caught " + e.getMessage()); } finally { System.out.println("finally"); }
        try (BadClose bc = new BadClose()) { throw new RuntimeException("body"); } catch (Exception e) { System.out.println(e.getMessage() + " suppressed " + e.getSuppressed().length + " " + e.getSuppressed()[0].getMessage()); }
        try { int[] a = new int[3]; a[3] = 1; } catch (ArrayIndexOutOfBoundsException e) { System.out.println(e.getMessage()); }
        try { System.out.println(1 / (args.length)); } catch (ArithmeticException e) { System.out.println(e); }
        try { Object s = "x"; Integer i = (Integer) s; } catch (ClassCastException e) { System.out.println(e.getMessage()); }
        try { Integer.parseInt("12x"); } catch (NumberFormatException e) { System.out.println(e.getMessage()); } try { Integer.parseInt(""); } catch (NumberFormatException e) { System.out.println(e.getMessage()); } try { Long.parseLong(null); } catch (NumberFormatException e) { System.out.println(e.getMessage()); } try { Double.parseDouble("abc"); } catch (NumberFormatException e) { System.out.println(e.getMessage()); } try { Integer.parseInt("99999999999"); } catch (NumberFormatException e) { System.out.println(e.getMessage()); }
        try { "abc".substring(5); } catch (StringIndexOutOfBoundsException e) { System.out.println(e.getMessage()); } try { "abc".charAt(10); } catch (StringIndexOutOfBoundsException e) { System.out.println(e.getMessage()); } try { "abc".substring(2, 1); } catch (IndexOutOfBoundsException e) { System.out.println(e.getMessage()); }
        try { int[] neg = new int[-1]; } catch (NegativeArraySizeException e) { System.out.println(e); } try { Object[] oa = new String[1]; oa[0] = 1; } catch (ArrayStoreException e) { System.out.println(e); }
        try { throw new Error("err"); } catch (Throwable t) { System.out.println(t); } try { Objects.requireNonNull(null, "must not be null"); } catch (NullPointerException e) { System.out.println(e.getMessage()); }
        try { try { throw new IOException("inner"); } finally { System.out.println("inner fin"); } } catch (FileNotFoundException e) { System.out.println("no"); } catch (IOException | IllegalStateException e) { System.out.println("multi " + e.getMessage()); }
        try { recurse(); } catch (StackOverflowError e) { System.out.println("overflow " + (depth > 1000) + " " + e.getMessage()); }
        try { new ArrayList<>(List.of(1, 2)).get(5); } catch (Exception e) { System.out.println(e.getClass().getSimpleName() + " " + e.getMessage()); } try { int[][] t = new int[2][3]; t[1][5]++; } catch (Exception e) { System.out.println(e.getMessage()); } try { List.of(1, null); } catch (NullPointerException e) { System.out.println("npe"); } try { Iterator<String> it = List.<String>of().iterator(); it.next(); } catch (NoSuchElementException e) { System.out.println("nse"); }
        for (int i = 0; i < 3; i++) { try { if (i == 1) continue; if (i == 2) break; System.out.println("i" + i); } finally { System.out.println("f" + i); } }
        try { Class.forName("no.Such"); } catch (ClassNotFoundException e) { System.out.println(e); } StringWriter sw = new StringWriter(); new AppException("trace", 3).printStackTrace(new PrintWriter(sw)); System.out.println(sw.toString().lines().findFirst().get());
        assert args.length > 100 : "not checked"; StackTraceElement[] st = new Throwable().getStackTrace(); System.out.println(st[0].getMethodName() + " " + st.length);
        level1(new int[]{1, 2, 3});
    }
    static void level1(int[] a) { level2(a, 7); }
    static void level2(int[] a, int i) {
        try {
            a[i] = 1;
        } catch (ArrayIndexOutOfBoundsException e) {
            throw new IllegalStateException("bad index", e);
        }
    }
}
