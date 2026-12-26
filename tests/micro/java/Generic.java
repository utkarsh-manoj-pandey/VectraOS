import java.util.*;
import java.util.function.*;

interface Stack2<T> extends Iterable<T> { void push(T t); T pop(); T peek(); boolean isEmpty(); int size(); static <E> Stack2<E> create() { return new ArrayStack<>(); } }
class ArrayStack<T> implements Stack2<T> {
    private T[] data; private int n;
    @SuppressWarnings("unchecked") ArrayStack() { data = (T[]) new Object[2]; }
    public void push(T t) { if (n == data.length) data = Arrays.copyOf(data, n * 2); data[n++] = t; }
    public T pop() { if (n == 0) throw new RuntimeException("underflow"); T t = data[--n]; data[n] = null; return t; }
    public T peek() { return n == 0 ? null : data[n - 1]; }
    public boolean isEmpty() { return n == 0; }
    public int size() { return n; }
    @Override public Iterator<T> iterator() { return new Iterator<>() { int i = n; @Override public boolean hasNext() { return i > 0; } @Override public T next() { return data[--i]; } }; }
}
class Bst<K extends Comparable<K>, V> {
    private class Node { K key; V val; Node left, right; int size = 1; Node(K k, V v) { key = k; val = v; } }
    private Node root;
    void put(K k, V v) { root = put(root, k, v); }
    private Node put(Node x, K k, V v) { if (x == null) return new Node(k, v); int c = k.compareTo(x.key); if (c < 0) x.left = put(x.left, k, v); else if (c > 0) x.right = put(x.right, k, v); else x.val = v; x.size = 1 + size(x.left) + size(x.right); return x; }
    private int size(Node x) { return x == null ? 0 : x.size; }
    int size() { return size(root); }
    V get(K k) { Node x = root; while (x != null) { int c = k.compareTo(x.key); if (c == 0) return x.val; x = c < 0 ? x.left : x.right; } return null; }
    int height() { return height(root); }
    private int height(Node x) { return x == null ? 0 : 1 + Math.max(height(x.left), height(x.right)); }
    void each(BiConsumer<? super K, ? super V> f) { each(root, f); }
    private void each(Node x, BiConsumer<? super K, ? super V> f) { if (x == null) return; each(x.left, f); f.accept(x.key, x.val); each(x.right, f); }
}
class LinkedL<E> { private static class N<E> { E v; N<E> next; N(E v) { this.v = v; } } private N<E> head, tail; private int size; LinkedL<E> add(E e) { N<E> n = new N<>(e); if (head == null) head = tail = n; else { tail.next = n; tail = n; } size++; return this; } void reverse() { N<E> prev = null, cur = head; tail = head; while (cur != null) { N<E> nx = cur.next; cur.next = prev; prev = cur; cur = nx; } head = prev; } @Override public String toString() { StringBuilder sb = new StringBuilder("["); for (N<E> n = head; n != null; n = n.next) sb.append(n.v).append(n.next == null ? "" : " -> "); return sb.append("]").toString(); } <R> LinkedL<R> map(Function<? super E, ? extends R> f) { LinkedL<R> r = new LinkedL<>(); for (N<E> n = head; n != null; n = n.next) r.add(f.apply(n.v)); return r; } }
abstract class Animal { protected String name; private static int count = 0; Animal(String n) { name = n; count++; init(); } protected void init() { System.out.println("init " + name + " " + kind()); } abstract String sound(); String kind() { return getClass().getSimpleName(); } public String toString() { return kind() + ":" + name + " says " + sound(); } static int count() { return count; } }
class Dog extends Animal { int age = 3; { System.out.println("dog block " + age); } Dog(String n) { this(n, 5); System.out.println("dog ctor 1"); } Dog(String n, int a) { super(n); age = a; System.out.println("dog ctor 2 " + age); } String sound() { return "Woof" + age; } @Override protected void init() { super.init(); System.out.println("dog init " + age); } }
class Puppy extends Dog { static { System.out.println("Puppy loaded"); } Puppy() { super("tiny"); } @Override String sound() { return super.sound().toLowerCase() + "!"; } }
class Event<T> { private final Map<String, List<Consumer<T>>> handlers = new LinkedHashMap<>(); void on(String n, Consumer<T> h) { handlers.computeIfAbsent(n, k -> new ArrayList<>()).add(h); } void fire(String n, T t) { handlers.getOrDefault(n, List.of()).forEach(h -> h.accept(t)); } }
class Matrix { final double[][] a; final int n, m; Matrix(int n, int m) { this.n = n; this.m = m; a = new double[n][m]; } Matrix(double[][] d) { this(d.length, d[0].length); for (int i = 0; i < n; i++) a[i] = d[i].clone(); } Matrix times(Matrix o) { Matrix r = new Matrix(n, o.m); for (int i = 0; i < n; i++) for (int j = 0; j < o.m; j++) for (int k = 0; k < m; k++) r.a[i][j] += a[i][k] * o.a[k][j]; return r; } @Override public String toString() { return Arrays.deepToString(a); } @Override public boolean equals(Object o) { return o instanceof Matrix x && Arrays.deepEquals(a, x.a); } @Override public int hashCode() { return Arrays.deepHashCode(a); } }

public class Generic {
    static <T extends Comparable<? super T>> void sort(List<T> l) { for (int i = 1; i < l.size(); i++) { T x = l.get(i); int j = i - 1; while (j >= 0 && l.get(j).compareTo(x) > 0) { l.set(j + 1, l.get(j)); j--; } l.set(j + 1, x); } }
    static <A, B, C> Function<A, C> compose(Function<A, B> f, Function<B, C> g) { return a -> g.apply(f.apply(a)); }
    static <T> Map<Boolean, List<T>> split(Collection<T> c, Predicate<? super T> p) { Map<Boolean, List<T>> m = new TreeMap<>(); m.put(true, new ArrayList<>()); m.put(false, new ArrayList<>()); for (T t : c) m.get(p.test(t)).add(t); return m; }
    static double total(List<? extends Number> l) { double s = 0; for (Number n : l) s += n.doubleValue(); return s; }
    static <T> T firstOr(T d, List<T> l) { return l.isEmpty() ? d : l.get(0); }
    @SafeVarargs static <T> List<T> listOf(T... xs) { return new ArrayList<>(Arrays.asList(xs)); }
    static void over(int x) { System.out.print("int "); } static void over(long x) { System.out.print("long "); } static void over(double x) { System.out.print("double "); } static void over(Integer x) { System.out.print("Integer "); } static void over(Object x) { System.out.print("Object "); } static void over(String x) { System.out.print("String "); } static void over(int... x) { System.out.print("varargs "); } static void over(char x) { System.out.print("char "); }
    static int memo(int n, Map<Integer, Integer> m) { if (n < 2) return n; Integer c = m.get(n); if (c != null) return c; int r = memo(n - 1, m) + memo(n - 2, m); m.put(n, r); return r; }
    public static void main(String[] args) {
        Stack2<String> st = Stack2.create(); for (String s : "a b c d e".split(" ")) st.push(s); System.out.println(st.pop() + st.peek() + st.size()); for (String s : st) System.out.print(s); System.out.println(); while (!st.isEmpty()) st.pop(); try { st.pop(); } catch (RuntimeException e) { System.out.println(e.getMessage()); }
        Bst<String, Integer> t = new Bst<>(); String[] ws = "the quick brown fox jumps over the lazy dog".split(" "); for (int i = 0; i < ws.length; i++) t.put(ws[i], i); System.out.println(t.size() + " " + t.height() + " " + t.get("the") + " " + t.get("cat")); StringBuilder sb = new StringBuilder(); t.each((k, v) -> sb.append(k).append('=').append(v).append(' ')); System.out.println(sb);
        LinkedL<Integer> ll = new LinkedL<Integer>().add(1).add(2).add(3); ll.reverse(); System.out.println(ll + " " + ll.map(x -> "n" + x) + " " + ll.<Double>map(x -> x / 2.0));
        Animal[] zoo = {new Dog("Rex"), new Puppy(), new Animal("Tom") { String sound() { return "Meow"; } @Override String kind() { return "Cat"; } }}; for (Animal a : zoo) System.out.println(a); System.out.println(Animal.count() + " " + (zoo[1] instanceof Dog) + " " + zoo[1].getClass().getName() + " " + zoo[1].getClass().getSuperclass().getSimpleName() + " [" + zoo[2].getClass().getSimpleName() + "] " + zoo[2].getClass().getName());
        Event<String> ev = new Event<>(); List<String> log = new ArrayList<>(); ev.on("x", log::add); ev.on("x", s -> log.add(s + s)); ev.on("y", s -> log.add("never")); ev.fire("x", "hi"); ev.fire("z", "no"); System.out.println(log);
        Matrix m = new Matrix(new double[][]{{1, 2}, {3, 4}}); System.out.println(m.times(m) + " " + m.equals(new Matrix(new double[][]{{1, 2}, {3, 4}})) + " " + m.hashCode());
        List<Integer> nums = listOf(5, 2, 8, 1); sort(nums); System.out.println(nums + " " + compose((Integer x) -> x + 1, x -> "v" + x).apply(4) + " " + split(nums, x -> x > 2) + " " + total(List.of(1, 2.5, 3L)) + " " + firstOr("z", List.of()) + firstOr(1, nums));
        byte b = 1; short s = 2; long l = 3; float f = 4; over(b); over(s); over('c'); over(5); over(l); over(f); over(5.0); over(Integer.valueOf(5)); over("s"); over(new int[0]); over(); over(1, 2); over(true); over((Object) "x"); System.out.println();
        System.out.println(memo(40, new HashMap<>()) + " " + new HashMap<Integer, Integer>() {{ put(1, 2); put(3, 4); }});
        BiFunction<Integer, Integer, Integer> add = Integer::sum; Supplier<List<String>> mk = ArrayList::new; Function<Integer, int[]> arr = int[]::new; Function<String, Integer> parse = Integer::parseInt; Comparator<String> byLen = Comparator.comparing(String::length); List<String> names = mk.get(); names.addAll(List.of("ccc", "a", "bb")); names.sort(byLen); System.out.println(add.apply(2, 3) + " " + names + " " + arr.apply(3).length + " " + parse.andThen(x -> x * 2).apply("21")); Runnable r = Generic::hello; r.run(); Function<String, String> up = String::toUpperCase; Function<Object, String> str = Object::toString; System.out.println(up.apply("x") + str.apply(12)); Function<String, Dog> mkDog = Dog::new; System.out.println(mkDog.apply("Fn").age);
        int[] counter = {0}; Runnable inc = () -> counter[0]++; for (int i = 0; i < 5; i++) inc.run(); System.out.println(counter[0]); Object o = (Runnable & java.io.Serializable) () -> System.out.println("both"); ((Runnable) o).run(); Optional<? extends Number> on = Optional.of(5); System.out.println(on.get().intValue() + 1); Map<String, Map<String, Integer>> nested = new TreeMap<>(); nested.computeIfAbsent("a", k -> new TreeMap<>()).merge("x", 1, Integer::sum); nested.computeIfAbsent("a", k -> new TreeMap<>()).merge("x", 1, Integer::sum); System.out.println(nested);
        var anon = new Object() { int hidden = 42; int twice() { return hidden * 2; } }; System.out.println(anon.hidden + anon.twice()); Iterator<Integer> it = new Iterator<>() { int c = 0; public boolean hasNext() { return c < 3; } public Integer next() { return c++; } }; it.forEachRemaining(x -> System.out.print(x + ";")); System.out.println(); Iterable<Integer> once = () -> List.of(7, 8).iterator(); for (int x : once) System.out.print(x + " "); System.out.println();
    }
    static void hello() { System.out.println("hello from ref"); }
}
