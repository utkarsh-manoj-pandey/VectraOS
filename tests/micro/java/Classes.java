import java.util.*;

interface Shape { double area(); default String describe() { return getClass().getSimpleName() + " with area " + String.format("%.2f", area()); } static Shape unit() { return new Square(1); } }
abstract class Base implements Shape, Comparable<Shape> {
    private static int created = 0;
    protected final int id;
    Base() { id = ++created; init(); }
    void init() { System.out.println("init Base " + id); }
    static int count() { return created; }
    public int compareTo(Shape o) { return Double.compare(area(), o.area()); }
    @Override public String toString() { return "#" + id + ":" + describe(); }
}
class Circle extends Base { final double r; Circle(double r) { this.r = r; } public double area() { return Math.PI * r * r; } }
class Square extends Base {
    double side;
    Square(double side) { super(); this.side = side; }
    Square() { this(2); System.out.println("default square"); }
    public double area() { return side * side; }
    @Override void init() { super.init(); System.out.println("init Square " + side); }
    @Override public String describe() { return "Sq " + super.describe(); }
}
class Animal { String name = "animal"; String sound() { return "..."; } String hello() { return name + " says " + sound(); } static String kind() { return "Animal"; } }
class Dog extends Animal { String name = "dog"; Dog() { super.name = "DOG"; } @Override String sound() { return "Woof"; } String both() { return name + "/" + super.name + "/" + super.sound(); } static String kind() { return "Dog"; } }
class Puppy extends Dog { @Override String sound() { return super.sound().toLowerCase() + "!"; } }
class Counter {
    private int c;
    Counter inc() { c++; return this; }
    int get() { return c; }
    class Step { int by; Step(int by) { this.by = by; } void go() { c += by; } Counter owner() { return Counter.this; } }
    static class Helper { static int twice(Counter k) { return k.c * 2; } }
}
class Point implements Cloneable {
    int x, y;
    Point(int x, int y) { this.x = x; this.y = y; }
    @Override public boolean equals(Object o) { if (this == o) return true; if (!(o instanceof Point)) return false; Point p = (Point) o; return x == p.x && y == p.y; }
    @Override public int hashCode() { return Objects.hash(x, y); }
    @Override public String toString() { return "(" + x + ", " + y + ")"; }
    @Override public Point clone() { try { return (Point) super.clone(); } catch (CloneNotSupportedException e) { throw new AssertionError(e); } }
}
class Node<T extends Comparable<T>> {
    T value; Node<T> left, right;
    Node(T v) { value = v; }
    void insert(T v) { if (v.compareTo(value) < 0) { if (left == null) left = new Node<>(v); else left.insert(v); } else { if (right == null) right = new Node<>(v); else right.insert(v); } }
    void walk(List<T> out) { if (left != null) left.walk(out); out.add(value); if (right != null) right.walk(out); }
    int depth() { return 1 + Math.max(left == null ? 0 : left.depth(), right == null ? 0 : right.depth()); }
}
class Pair<A, B> { private final A a; private final B b; Pair(A a, B b) { this.a = a; this.b = b; } A first() { return a; } B second() { return b; } <C> Pair<A, C> with(C c) { return new Pair<>(a, c); } static <X> Pair<X, X> twin(X x) { return new Pair<>(x, x); } public String toString() { return "<" + a + "," + b + ">"; } }
class Init { static final List<String> LOG = new ArrayList<>(); static { LOG.add("static"); } int v; { LOG.add("block"); v = 7; } Init() { LOG.add("ctor " + v); } }

public class Classes {
    static int calls;
    static int next() { return ++calls; }
    public static void main(String[] args) {
        List<Base> shapes = new ArrayList<>(List.of(new Circle(1.5), new Square(3), new Square()));
        for (Shape s : shapes) System.out.println(s.describe());
        Collections.sort(shapes);
        System.out.println(shapes);
        System.out.println(Base.count() + " " + Collections.max(shapes) + " " + (shapes.get(0) instanceof Square sq ? sq.side : -1));
        Animal a = new Dog(), p = new Puppy();
        System.out.println(a.hello() + " | " + p.hello() + " | " + ((Dog) a).both() + " | " + a.name + " " + ((Dog) a).name + " " + Animal.kind() + Dog.kind());
        Counter c = new Counter().inc().inc();
        Counter.Step st = c.new Step(5);
        st.go();
        System.out.println(c.get() + " " + (st.owner() == c) + " " + Counter.Helper.twice(c));
        Point p1 = new Point(1, 2), p2 = new Point(1, 2), p3 = p1.clone();
        p3.x = 9;
        System.out.println(p1.equals(p2) + " " + (p1 == p2) + " " + p1 + p3 + " " + new HashSet<>(List.of(p1, p3)).contains(p2) + " " + p1.hashCode());
        Node<Integer> root = new Node<>(50);
        for (int v : new int[] { 30, 70, 20, 40, 60, 80, 10 }) root.insert(v);
        List<Integer> out = new ArrayList<>();
        root.walk(out);
        System.out.println(out + " depth " + root.depth());
        Node<String> names = new Node<>("m");
        for (String s : "q c x a n".split(" ")) names.insert(s);
        List<String> o2 = new ArrayList<>(); names.walk(o2); System.out.println(o2);
        Pair<String, Integer> pr = new Pair<>("a", 1);
        System.out.println(pr + " " + pr.with(2.5) + " " + Pair.twin('z') + " " + pr.first().length() + pr.second());
        new Init(); new Init();
        System.out.println(Init.LOG);
        Object[] objs = { 1, "s", 'c', 2.5, null, new int[] { 1 }, p1, 5L, 1.5f, true };
        for (Object o : objs) {
            String k = o == null ? "null" : o instanceof Integer i && i > 0 ? "pos int " + i : o instanceof Number n ? "number " + n.intValue() : o instanceof String s ? "string " + s.length() : o instanceof Point ? "a point" : o.getClass().getSimpleName();
            System.out.print(k + "; ");
        }
        System.out.println();
        Shape anon = new Shape() { int n = 3; public double area() { return n * 2; } @Override public String describe() { return "anon " + area(); } };
        System.out.println(anon.describe() + " " + Shape.unit().area() + " [" + anon.getClass().getSimpleName() + "]");
        int[] data = { next(), next() + next(), calls };
        System.out.println(Arrays.toString(data));
        System.out.println(new Object().equals(null) + " " + p1.getClass().getName() + " " + (p1.getClass() == Point.class) + " " + int[].class.getSimpleName() + " " + st.getClass().getName());
    }
}
