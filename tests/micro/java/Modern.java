import java.util.*;
import java.util.function.*;

public class Modern {
    sealed interface Shape permits Circle, Rect, Tri {}
    record Circle(double r) implements Shape {}
    record Rect(double w, double h) implements Shape { Rect { if (w < 0) throw new IllegalArgumentException("negative width: " + w); } static Rect square(double s) { return new Rect(s, s); } double area() { return w * h; } }
    record Tri(double b, double h) implements Shape {}
    static double area(Shape s) { return switch (s) { case Circle c -> Math.PI * c.r() * c.r(); case Rect(double w, double h) -> w * h; case Tri(var b, var h) when b > 100 -> -1; case Tri t -> t.b() * t.h() / 2; }; }
    record Pair<A, B>(A first, B second) { <C> Pair<A, C> withSecond(C c) { return new Pair<>(first, c); } }
    record Point(int x, int y) implements Comparable<Point> { static final Point ORIGIN = new Point(0, 0); Point() { this(1, 1); } double dist() { return Math.sqrt(x * x + y * y); } public int compareTo(Point o) { return x != o.x ? Integer.compare(x, o.x) : Integer.compare(y, o.y); } }
    enum Planet { MERCURY(3.303e+23, 2.4397e6), EARTH(5.976e+24, 6.37814e6); final double mass, radius; Planet(double m, double r) { mass = m; radius = r; } double gravity() { return 6.67300E-11 * mass / (radius * radius); } }
    enum Op implements IntBinaryOperator { ADD("+") { public int applyAsInt(int a, int b) { return a + b; } }, MUL("*") { public int applyAsInt(int a, int b) { return a * b; } }; final String sym; Op(String s) { sym = s; } @Override public String toString() { return "Op" + sym; } }
    enum Level { LOW, MID, HIGH; Level next() { return values()[(ordinal() + 1) % values().length]; } }
    static String describe(Object o) {
        return switch (o) {
            case null -> "null!";
            case Integer i when i > 100 -> "big " + i;
            case Integer i -> "int " + i;
            case Long l -> "long " + l;
            case String s when s.isEmpty() -> "empty string";
            case String s -> "string " + s.length();
            case int[] a -> "ints " + a.length;
            case List<?> l -> "list of " + l.size();
            case Level lv -> "level " + lv.ordinal();
            case Pair(Integer a, Pair(var b, String c)) -> "nested " + a + b + c;
            case Pair<?, ?> p -> "pair " + p.first();
            default -> o.getClass().getSimpleName();
        };
    }
    static int days(int month, boolean leap) { return switch (month) { case 4, 6, 9, 11 -> 30; case 2 -> { int d = 28; if (leap) d++; yield d; } default -> 31; }; }
    static String old(int n) { String r = ""; switch (n) { case 1: r += "one "; case 2: r += "two "; break; case 3: { r += "three "; break; } default: r += "many "; } return r; }
    interface Greeter { String name(); default String greet() { return "Hello, " + name() + suffix(); } private String suffix() { return "!"; } static Greeter of(String n) { return () -> n; } }
    interface Visitor<R> { R num(int n); R add(Expr a, Expr b); R mul(Expr a, Expr b); }
    interface Expr { <R> R accept(Visitor<R> v); }
    static Expr num(int n) { return new Expr() { public <R> R accept(Visitor<R> v) { return v.num(n); } }; }
    static Expr add(Expr a, Expr b) { return new Expr() { public <R> R accept(Visitor<R> v) { return v.add(a, b); } }; }
    static Expr mul(Expr a, Expr b) { return new Expr() { public <R> R accept(Visitor<R> v) { return v.mul(a, b); } }; }
    static <T extends Comparable<T>> T maxOf(List<? extends T> l) { T best = null; for (T t : l) if (best == null || t.compareTo(best) > 0) best = t; return best; }
    static int sum(int... v) { int s = 0; for (int x : v) s += x; return s; }
    static String fmt(String f, Object... a) { return a.length + ":" + String.format(f, a); }
    static class Node<T> implements Iterable<T> { T val; Node<T> next; Node(T v, Node<T> n) { val = v; next = n; } public Iterator<T> iterator() { return new Iterator<T>() { Node<T> cur = Node.this; public boolean hasNext() { return cur != null; } public T next() { T v = cur.val; cur = cur.next; return v; } }; } }
    static class Counter { private int n; private static int made; Counter() { made++; } Counter inc() { n++; return this; } class View { int twice() { return n * 2; } } static int made() { return made; } }
    static class Builder { private final StringBuilder sb = new StringBuilder(); Builder add(String s) { sb.append(s); return this; } Builder nl() { sb.append('\n'); return this; } String build() { return sb.toString(); } }
    public static void main(String[] args) {
        for (Shape s : new Shape[]{new Circle(1.5), new Rect(2, 3.5), new Tri(4, 5), Rect.square(2)}) System.out.printf("%s %.3f%n", s, area(s));
        try { new Rect(-1, 2); } catch (IllegalArgumentException e) { System.out.println(e.getMessage()); }
        var p = new Pair<>("a", 1); System.out.println(p + " " + p.withSecond(2.5) + " " + p.equals(new Pair<>("a", 1)) + " " + (p.hashCode() == new Pair<>("a", 1).hashCode()) + " " + new Point().dist() + " " + Point.ORIGIN + " " + new Point(3, 4).dist());
        for (Planet pl : Planet.values()) System.out.printf("%s %.2f %d%n", pl, pl.gravity(), pl.ordinal());
        for (Op op : Op.values()) System.out.println(op + " " + op.name() + " " + op.applyAsInt(3, 4) + " " + op.sym + " " + op.getDeclaringClass().getSimpleName());
        System.out.println(Level.valueOf("MID").next() + " " + Level.HIGH.next() + " " + Level.LOW.compareTo(Level.HIGH) + " " + Arrays.toString(Level.values()));
        try { Level.valueOf("NONE"); } catch (IllegalArgumentException e) { System.out.println(e.getMessage()); }
        Object[] things = {null, 5, 500, 7L, "", "word", new int[3], List.of(1, 2), Level.MID, new Pair<>(1, new Pair<>('x', "y")), new Pair<>(1, 2), 2.5, 'c', new StringBuilder("x"), new ArrayList<>(List.of(1)), Optional.empty()};
        for (Object o : things) System.out.println(describe(o));
        System.out.println(days(2, true) + " " + days(4, false) + " " + days(12, false) + " " + old(1) + old(2) + old(3) + old(9));
        System.out.println(Greeter.of("Bo").greet() + " " + new Greeter() { public String name() { return "Anon"; } }.greet());
        Expr e = add(num(2), mul(num(3), num(4)));
        System.out.println(e.accept(new Visitor<Integer>() { public Integer num(int n) { return n; } public Integer add(Expr a, Expr b) { return a.accept(this) + b.accept(this); } public Integer mul(Expr a, Expr b) { return a.accept(this) * b.accept(this); } }) + " = " + e.accept(new Visitor<String>() { public String num(int n) { return "" + n; } public String add(Expr a, Expr b) { return "(" + a.accept(this) + " + " + b.accept(this) + ")"; } public String mul(Expr a, Expr b) { return a.accept(this) + " * " + b.accept(this); } }));
        System.out.println(maxOf(List.of(3, 9, 4)) + maxOf(Arrays.asList("pear", "zoo", "ant")) + " " + sum() + sum(1) + sum(1, 2, 3) + sum(new int[]{4, 5}) + " " + fmt("%s-%s", "a", 1) + " " + fmt("none"));
        int total = 0; for (int v : new Node<>(1, new Node<>(2, new Node<>(3, null)))) total += v; System.out.println(total);
        Counter c = new Counter().inc().inc(); Counter.View view = c.new View(); System.out.println(view.twice() + " " + Counter.made());
        String text = """
            Hello,
              "World" \
            joined
            tab\there
            end""";
        System.out.println(text); System.out.println(new Builder().add("x").nl().add("y").build().lines().count());
        outer: for (int i = 0; i < 5; i++) { for (int j = 0; j < 5; j++) { if (j == 3) continue outer; if (i == 2) break outer; System.out.print(i * 10 + j + " "); } } System.out.println();
        Object o = "pattern"; if (o instanceof String s && s.length() > 3) System.out.println(s.toUpperCase()); if (!(o instanceof Integer n)) System.out.println("not int"); else System.out.println(n);
        if (new Pair<>("k", 5) instanceof Pair<String, Integer>(String k, Integer v) && v > 3) System.out.println(k + v);
        Runnable[] rs = new Runnable[3]; for (int i = 0; i < 3; i++) { final int j = i; rs[i] = () -> System.out.print("r" + j + " "); } for (Runnable r : rs) r.run(); System.out.println();
        Supplier<Supplier<String>> nest = () -> () -> "deep"; System.out.println(nest.get().get()); Function<Integer, Function<Integer, Integer>> curry = a -> b -> a - b; System.out.println(curry.apply(10).apply(3));
        class Local { int v = 5; int plus(int x) { return v + x + total2(); } int total2() { return 100; } } System.out.println(new Local().plus(1)); int x = 5; x += 3.7; System.out.println(x); byte b = (byte) 200; b += 100; System.out.println(b); char ch = 'a'; ch++; ch += 1; System.out.println(ch); System.out.println((char) (ch + 1)); System.out.println(ch + 1); short sh = (short) 70000; System.out.println(sh); System.out.println(1 + 2 + "s" + 1 + 2 + 'c' + 1.0f + null + true);
        var list = new ArrayList<Map<String, List<Integer>>>(); list.add(Map.of("k", List.of(1, 2))); for (var m : list) for (var en : m.entrySet()) System.out.println(en.getKey() + en.getValue().get(1)); int[] fib = new int[10]; fib[0] = fib[1] = 1; for (int i = 2; i < fib.length; i++) fib[i] = fib[i - 1] + fib[i - 2]; System.out.println(Arrays.toString(fib)); long big = 1L << 40; System.out.println(big + " " + (int) big + " " + (1 << 33) + " " + (-17 >> 2) + " " + (-17 >>> 28) + " " + (-17 % 5) + " " + (-17 / 5) + " " + Math.floorMod(-17, 5));
    }
}
