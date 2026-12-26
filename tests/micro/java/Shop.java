import java.io.*;
import java.util.*;
import java.util.function.Predicate;
import java.util.stream.Collectors;

interface Priced { double price(); default double withTax(double rate) { return Math.round(price() * (1 + rate) * 100) / 100.0; } static Priced free() { return () -> 0; } }
abstract class Item implements Priced, Comparable<Item> {
    private static int nextId = 1; protected final String name; private final double price; public final int id;
    Item(String name, double price) { if (price < 0) throw new IllegalArgumentException("Negative price: " + price); this.name = name; this.price = price; id = nextId++; }
    public double price() { return price; } public abstract String kind();
    @Override public int compareTo(Item o) { return Double.compare(price, o.price); }
    @Override public String toString() { return String.format("#%d %s (%s) $%.2f", id, name, kind(), price()); }
    @Override public boolean equals(Object o) { if (this == o) return true; if (!(o instanceof Item)) return false; Item i = (Item) o; return name.equals(i.name) && kind().equals(i.kind()); } @Override public int hashCode() { return Objects.hash(name, kind()); }
}
class Book extends Item { private final String author; Book(String n, String a, double p) { super(n, p); author = a; } @Override public String kind() { return "book"; } @Override public String toString() { return super.toString() + " by " + author; } }
class Food extends Item { final int days; Food(String n, double p, int days) { super(n, p); this.days = days; } public String kind() { return "food"; } @Override public double price() { return days < 3 ? super.price() / 2 : super.price(); } }
class OutOfStock extends Exception { private final int missing; OutOfStock(String msg, int missing) { super(msg); this.missing = missing; } int getMissing() { return missing; } }
class Stock {
    private final Map<Item, Integer> count = new LinkedHashMap<>(); private double income;
    void add(Item i, int n) { count.merge(i, n, Integer::sum); }
    void sell(String name, int n) throws OutOfStock { Item i = find(x -> x.name.equalsIgnoreCase(name)).orElseThrow(() -> new NoSuchElementException("No such item: " + name)); int have = count.get(i); if (have < n) throw new OutOfStock("Only " + have + " of " + i.name, n - have); if (have == n) count.remove(i); else count.put(i, have - n); income += n * i.price(); }
    Optional<Item> find(Predicate<? super Item> p) { return count.keySet().stream().filter(p).findFirst(); } double income() { return income; } Map<Item, Integer> all() { return Collections.unmodifiableMap(count); }
}
class Res implements AutoCloseable { final String n; Res(String n) { this.n = n; System.out.println("open " + n); } void use() { System.out.println("use " + n); if (n.equals("b")) throw new IllegalStateException("broken " + n); } @Override public void close() { System.out.println("close " + n); } }
public class Shop {
    static int depth = 0; static int down(int n) { depth++; return down(n + 1) + 1; }
    static int tryit(int x) { try { if (x == 0) return 1; if (x == 1) throw new RuntimeException("x"); return 2; } catch (RuntimeException e) { return 3; } finally { System.out.print("finally "); if (x == 5) return 9; } }
    public static void main(String[] args) throws IOException {
        Stock s = new Stock(); s.add(new Book("Dune", "Herbert", 9.99), 3); s.add(new Food("Milk", 1.5, 2), 10); s.add(new Food("Rice", 2.25, 300), 5); s.add(new Book("Dune", "Herbert", 9.99), 2);
        for (Map.Entry<Item, Integer> e : s.all().entrySet()) System.out.println(e.getKey() + " x" + e.getValue()); String[][] orders = { { "dune", "2" }, { "milk", "11" }, { "bread", "1" }, { "Rice", "5" }, { "Dune", "x" } };
        for (String[] o : orders) { try { s.sell(o[0], Integer.parseInt(o[1])); System.out.println("sold " + o[1] + " " + o[0]); } catch (OutOfStock e) { System.out.println(e.getMessage() + ", missing " + e.getMissing()); } catch (NoSuchElementException | NumberFormatException e) { System.out.println(e.getClass().getSimpleName() + ": " + e.getMessage()); } finally { System.out.print("."); } } System.out.printf("%nincome %.2f, left %s%n", s.income(), s.all().values());
        List<Item> l = new ArrayList<>(s.all().keySet()); Collections.sort(l); System.out.println(l.get(0).name + " " + l.get(0).withTax(0.19) + " " + Priced.free().withTax(1)); try { s.all().clear(); } catch (UnsupportedOperationException e) { System.out.println("read only"); } try { new Book("x", "y", -1); } catch (IllegalArgumentException e) { System.out.println(e.getMessage()); }
        try (Res a = new Res("a"); Res b = new Res("b")) { a.use(); b.use(); } catch (IllegalStateException e) { System.out.println("caught " + e.getMessage()); } System.out.println(tryit(0) + " " + tryit(1) + " " + tryit(2) + " " + tryit(5)); try { down(0); } catch (StackOverflowError e) { System.out.println("deep " + (depth > 1000)); }
        StringWriter sw = new StringWriter(); PrintWriter pw = new PrintWriter(sw); pw.printf("%d items%n", 3); pw.println("done"); pw.flush(); System.out.print(sw); BufferedReader r = new BufferedReader(new StringReader("one\ntwo\n\nthree")); String line; int n = 0; while ((line = r.readLine()) != null) if (!line.isBlank()) n++; System.out.println(n + " lines"); Map<String, Double> by = l.stream().collect(Collectors.groupingBy(Item::kind, TreeMap::new, Collectors.averagingDouble(Item::price))); System.out.println(by);
        File f = File.createTempFile("shop", ".txt"); try (PrintWriter w = new PrintWriter(new FileWriter(f))) { for (Item i : l) w.println(i.name + ";" + i.price()); } try (Scanner in = new Scanner(f)) { while (in.hasNextLine()) { String[] p = in.nextLine().split(";"); System.out.println(p[0] + "=" + Double.parseDouble(p[1])); } } System.out.println(f.length() + " " + f.delete() + " " + f.exists()); try { new FileReader("/no/such/file"); } catch (FileNotFoundException e) { System.out.println(e.getMessage()); }
        int[] data = { 1, 2, 3 }; try { data[3] = 1; } catch (ArrayIndexOutOfBoundsException e) { System.out.println(e.getMessage()); } Object o = "str"; try { Integer i = (Integer) o; } catch (ClassCastException e) { System.out.println("cast"); } try { Object[] oa = new String[1]; oa[0] = 1; } catch (ArrayStoreException e) { System.out.println(e.getMessage()); } String nul = null; try { nul.length(); } catch (NullPointerException e) { System.out.println("npe"); } System.out.println(10 / 3 + " " + -7 / 2 + " " + -7 % 3 + " " + 7.0 / 2 + " " + 1 / 3.0f + " " + (char) ('a' + 1) + " " + ('a' + 1) + " " + (byte) 200 + " " + (int) 3.99e10 + " " + (5 & 3 | 4 ^ 1) + " " + (-16 >> 2) + " " + (-16 >>> 28) + " " + 0.1 + 0.2 + " " + (0.1 + 0.2) + " " + 1e10 + " " + 100.0 + " " + 1.0f / 0 + " " + 0.0 / 0);
        throw new IllegalStateException("the end", new RuntimeException("cause"));
    }
}
