import java.util.*;
import java.util.function.*;

public class Collections1 {
    static class LRU<K, V> extends LinkedHashMap<K, V> {
        private final int cap;
        LRU(int cap) { super(16, 0.75f, true); this.cap = cap; }
        @Override protected boolean removeEldestEntry(Map.Entry<K, V> e) { return size() > cap; }
    }
    static class Person implements Comparable<Person> {
        final String name; final int age;
        Person(String name, int age) { this.name = name; this.age = age; }
        public int compareTo(Person o) { return Integer.compare(age, o.age); }
        @Override public boolean equals(Object o) { return o instanceof Person p && p.name.equals(name) && p.age == age; }
        @Override public int hashCode() { return Objects.hash(name, age); }
        @Override public String toString() { return name + "(" + age + ")"; }
        String getName() { return name; }
        int getAge() { return age; }
    }
    public static void main(String[] args) {
        List<Integer> list = new ArrayList<>(List.of(5, 3, 8, 1, 9, 2));
        list.add(7); list.add(0, 4); list.remove(Integer.valueOf(8)); list.remove(1);
        System.out.println(list + " " + list.size() + " " + list.contains(9) + " " + list.indexOf(9));
        Collections.sort(list);
        System.out.println(list);
        list.sort(Comparator.reverseOrder());
        System.out.println(list);
        Collections.shuffle(list, new Random(42));
        System.out.println(list);
        Collections.reverse(list);
        Collections.swap(list, 0, 2);
        System.out.println(list + " " + Collections.max(list) + " " + Collections.min(list));
        System.out.println(Collections.nCopies(3, "ab") + " " + Collections.frequency(List.of(1, 2, 1), 1));
        list.replaceAll(x -> x * 10);
        list.removeIf(x -> x > 50);
        System.out.println(list);
        ListIterator<Integer> li = list.listIterator();
        while (li.hasNext()) { int i = li.nextIndex(); int v = li.next(); if (i % 2 == 0) li.set(v + 1); else if (v == 20) li.remove(); }
        System.out.println(list);
        Map<String, Integer> map = new HashMap<>();
        for (String w : "the quick brown fox jumps over the lazy dog and the cat sat on the mat".split(" ")) map.merge(w, 1, Integer::sum);
        System.out.println(map);
        System.out.println(map.keySet());
        System.out.println(map.values());
        for (Map.Entry<String, Integer> e : map.entrySet()) if (e.getValue() > 1) System.out.println(e.getKey() + "=" + e.getValue());
        System.out.println(map.getOrDefault("cow", -1) + " " + map.get("cow") + " " + map.containsKey("fox") + " " + map.containsValue(4));
        map.putIfAbsent("cow", 3); map.computeIfAbsent("pig", k -> k.length()); map.computeIfPresent("pig", (k, v) -> v + 10); map.compute("fox", (k, v) -> v == null ? 1 : null);
        System.out.println(map.get("cow") + " " + map.get("pig") + " " + map.get("fox") + " " + map.size());
        TreeMap<String, Integer> tree = new TreeMap<>(map);
        System.out.println(tree);
        System.out.println(tree.firstKey() + " " + tree.lastEntry() + " " + tree.headMap("fox") + " " + tree.tailMap("quick", false) + " " + tree.floorKey("m") + " " + tree.ceilingKey("m") + " " + tree.higherKey("mat") + " " + tree.lowerKey("mat"));
        System.out.println(tree.descendingMap());
        System.out.println(tree.pollFirstEntry() + " " + tree.subMap("c", "e"));
        LRU<String, Integer> lru = new LRU<>(3);
        lru.put("a", 1); lru.put("b", 2); lru.put("c", 3); lru.get("a"); lru.put("d", 4);
        System.out.println(lru + " " + lru.size());
        Set<Integer> hs = new HashSet<>(Arrays.asList(100, 17, 33, 1, 65536, -5, 20));
        System.out.println(hs);
        hs.retainAll(Set.of(17, 33, 20, 5)); System.out.println(hs + " " + hs.add(17) + " " + hs.add(18));
        Set<String> lhs = new LinkedHashSet<>(List.of("z", "a", "m")); lhs.add("b"); lhs.remove("a"); System.out.println(lhs);
        TreeSet<Integer> ts = new TreeSet<>(List.of(10, 5, 20, 15));
        System.out.println(ts + " " + ts.first() + " " + ts.last() + " " + ts.floor(12) + " " + ts.ceiling(12) + " " + ts.headSet(15) + " " + ts.tailSet(15) + " " + ts.descendingSet() + " " + ts.pollLast());
        Deque<Integer> dq = new ArrayDeque<>();
        dq.push(1); dq.push(2); dq.addLast(3); dq.offerFirst(4); System.out.println(dq + " " + dq.peek() + " " + dq.pollLast() + " " + dq.pop() + " " + dq);
        Queue<String> q = new LinkedList<>(); q.offer("x"); q.add("y"); System.out.println(q.poll() + q.peek() + q.size());
        PriorityQueue<Person> pq = new PriorityQueue<>();
        pq.add(new Person("Ann", 30)); pq.add(new Person("Bob", 20)); pq.add(new Person("Cid", 25)); pq.add(new Person("Dan", 10));
        System.out.println(pq);
        StringBuilder sb = new StringBuilder(); while (!pq.isEmpty()) sb.append(pq.poll()).append(' '); System.out.println(sb.toString().trim());
        PriorityQueue<int[]> pq2 = new PriorityQueue<>((a, b) -> b[1] - a[1]);
        pq2.offer(new int[]{1, 5}); pq2.offer(new int[]{2, 9}); pq2.offer(new int[]{3, 7}); System.out.println(pq2.poll()[0] + " " + pq2.poll()[0]);
        List<Person> people = new ArrayList<>(List.of(new Person("Zed", 30), new Person("Amy", 30), new Person("Bob", 22)));
        people.sort(Comparator.comparing(Person::getAge).thenComparing(Person::getName)); System.out.println(people);
        people.sort(Comparator.comparingInt(Person::getAge).reversed().thenComparing(Person::getName, Comparator.reverseOrder())); System.out.println(people);
        people.sort(null); System.out.println(people);
        System.out.println(new HashSet<>(List.of(new Person("A", 1), new Person("B", 2))).contains(new Person("A", 1)));
        Map<Character, List<String>> groups = new TreeMap<>();
        for (String s : List.of("apple", "avocado", "banana", "blueberry", "cherry")) groups.computeIfAbsent(s.charAt(0), k -> new ArrayList<>()).add(s);
        System.out.println(groups);
        int[] arr = {5, 2, 9, 1}; Arrays.sort(arr); System.out.println(Arrays.toString(arr) + " " + Arrays.binarySearch(arr, 5) + " " + Arrays.stream(arr).sum());
        Integer[] boxed = {5, 2, 9, 1}; Arrays.sort(boxed, Collections.reverseOrder()); System.out.println(Arrays.asList(boxed));
        int[][] grid = new int[3][4]; grid[1][2] = 7; System.out.println(Arrays.deepToString(grid)); int[] copy = Arrays.copyOf(arr, 6); System.out.println(Arrays.toString(copy) + Arrays.toString(Arrays.copyOfRange(arr, 1, 3)) + Arrays.equals(arr, arr.clone()));
        Arrays.fill(copy, 3); System.out.println(Arrays.hashCode(copy) + " " + list.hashCode() + " " + map.hashCode() + " " + List.of("a", "b").hashCode());
        List<Integer> sub = new ArrayList<>(List.of(0, 1, 2, 3, 4, 5, 6)); sub.subList(2, 5).clear(); System.out.println(sub + " " + sub.subList(1, 3));
        System.out.println(List.of(1, 2).equals(Arrays.asList(1, 2)) + " " + new ArrayList<>(List.of(1)).equals(new LinkedList<>(List.of(1))));
        try { List.of(1).add(2); } catch (UnsupportedOperationException e) { System.out.println("immutable " + e.getMessage()); }
        try { for (Integer i : sub) if (i == 1) sub.remove(i); } catch (ConcurrentModificationException e) { System.out.println("CME " + e.getMessage()); }
        try { new ArrayList<Integer>().get(0); } catch (IndexOutOfBoundsException e) { System.out.println(e.getMessage()); }
        try { new ArrayDeque<Integer>().pop(); } catch (NoSuchElementException e) { System.out.println("empty " + e.getMessage()); }
        try { new TreeMap<String, Integer>().firstKey(); } catch (NoSuchElementException e) { System.out.println("none " + e.getMessage()); }
        Iterator<Integer> it = sub.iterator(); it.next(); it.remove(); System.out.println(sub);
        EnumMap<Day, String> em = new EnumMap<>(Day.class); em.put(Day.WED, "mid"); em.put(Day.MON, "start"); System.out.println(em);
        EnumSet<Day> es = EnumSet.of(Day.SUN, Day.MON); System.out.println(es + " " + EnumSet.complementOf(es) + " " + EnumSet.range(Day.TUE, Day.THU) + EnumSet.noneOf(Day.class) + EnumSet.allOf(Day.class).size());
        BitSet bits = new BitSet(); bits.set(3); bits.set(5, 8); System.out.println(bits + " " + bits.cardinality() + " " + bits.nextClearBit(5) + " " + bits.get(6) + " " + bits.length());
        Stack<Integer> st = new Stack<>(); st.push(1); st.push(2); System.out.println(st + " " + st.peek() + " " + st.pop() + " " + st.empty() + " " + st.search(1));
        Map<String, Integer> im = Map.of("one", 1); System.out.println(im + " " + Map.entry("k", 2) + " " + new AbstractMap.SimpleEntry<>("a", 5));
        System.out.println(String.join("|", new TreeSet<>(Set.of("q", "w", "e"))) + " " + Collections.unmodifiableList(sub) + Collections.emptyList() + Collections.singletonList(4));
        List<List<Integer>> tri = new ArrayList<>(); for (int i = 0; i < 5; i++) { List<Integer> row = new ArrayList<>(); for (int j = 0; j <= i; j++) row.add(j == 0 || j == i ? 1 : tri.get(i - 1).get(j - 1) + tri.get(i - 1).get(j)); tri.add(row); } System.out.println(tri);
        Collections.addAll(sub, 9, 8, 7); System.out.println(sub + " " + Collections.disjoint(sub, List.of(100)) + " " + sub.reversed() + " " + sub.getFirst() + sub.getLast()); Collections.rotate(sub, 2); System.out.println(sub);
    }
    enum Day { MON, TUE, WED, THU, FRI, SAT, SUN }
}
