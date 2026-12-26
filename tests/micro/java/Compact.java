// args: Ada 3
record Point(int x, int y) { Point { if (x < 0) throw new IllegalArgumentException("x < 0"); } double dist() { return Math.sqrt(x * x + y * y); } static Point origin() { return new Point(0, 0); } }
sealed interface Expr permits Num, Add, Mul {}
record Num(int v) implements Expr {}
record Add(Expr l, Expr r) implements Expr {}
record Mul(Expr l, Expr r) implements Expr {}

int calls = 0;
final List<String> log = new ArrayList<>();

int eval(Expr e) {
    calls++;
    return switch (e) { case Num(int v) -> v; case Add(var l, var r) -> eval(l) + eval(r); case Mul(Expr l, Expr r) -> eval(l) * eval(r); };
}
String show(Expr e) { return switch (e) { case Num n -> "" + n.v(); case Add a -> "(" + show(a.l()) + " + " + show(a.r()) + ")"; case Mul m -> show(m.l()) + " * " + show(m.r()); }; }

void main(String[] args) {
    IO.println("Hello, " + args[0] + "!");
    for (int i = 0; i < Integer.parseInt(args[1]); i++) IO.print(i + " ");
    IO.println();
    Expr e = new Add(new Num(2), new Mul(new Num(3), new Add(new Num(4), new Num(5))));
    IO.println(show(e) + " = " + eval(e) + " in " + calls + " calls");
    log.add("a"); log.add("b");
    IO.println(log + " " + new Point(3, 4).dist() + " " + Point.origin() + " " + new Point(1, 2).equals(new Point(1, 2)));
    try { new Point(-1, 0); } catch (IllegalArgumentException x) { IO.println(x.getMessage()); }
    var text = """
        Dear %s,
          this is a "text block" \
        on one line.
        Bye\tnow
        """;
    IO.print(text.formatted("Bob"));
    Map<String, List<Integer>> m = new TreeMap<>();
    for (int i = 0; i < 10; i++) m.computeIfAbsent(i % 2 == 0 ? "even" : "odd", k -> new ArrayList<>()).add(i);
    m.forEach((k, v) -> IO.println(k + v));
    IO.println(Stream.iterate(1, x -> x * 2).limit(8).map(String::valueOf).collect(Collectors.joining("-")));
}
