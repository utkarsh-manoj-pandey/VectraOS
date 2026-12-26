import java.util.*;
import java.util.function.*;
import java.util.stream.*;

public class Streams {
    record Employee(String name, String dept, double salary, int age) {}
    public static void main(String[] args) {
        List<Employee> staff = List.of(new Employee("Ann", "IT", 5200.5, 31), new Employee("Bob", "HR", 3100, 45), new Employee("Cid", "IT", 4800, 28), new Employee("Dora", "Sales", 3900.25, 39), new Employee("Eve", "HR", 3500, 52), new Employee("Finn", "Sales", 4100, 24));
        System.out.println(staff.stream().filter(e -> e.salary() > 3800).map(Employee::name).collect(Collectors.toList()));
        System.out.println(staff.stream().mapToDouble(Employee::salary).sum() + " " + staff.stream().mapToInt(Employee::age).average().getAsDouble() + " " + staff.stream().mapToInt(Employee::age).max().getAsInt());
        System.out.println(staff.stream().collect(Collectors.groupingBy(Employee::dept)));
        System.out.println(staff.stream().collect(Collectors.groupingBy(Employee::dept, Collectors.counting())));
        System.out.println("" + staff.stream().collect(Collectors.groupingBy(Employee::dept, TreeMap::new, Collectors.averagingDouble(Employee::salary))));
        System.out.println("" + staff.stream().collect(Collectors.groupingBy(Employee::dept, TreeMap::new, Collectors.mapping(Employee::name, Collectors.joining("/", "<", ">")))));
        System.out.println(staff.stream().collect(Collectors.partitioningBy(e -> e.age() > 35, Collectors.mapping(Employee::name, Collectors.toList()))));
        System.out.println(staff.stream().collect(Collectors.toMap(Employee::name, Employee::age)));
        System.out.println("" + staff.stream().collect(Collectors.toMap(Employee::dept, Employee::salary, Double::sum, LinkedHashMap::new)));
        System.out.println(staff.stream().sorted(Comparator.comparingDouble(Employee::salary).reversed()).limit(2).map(Employee::name).collect(Collectors.joining(", ", "[", "]")));
        System.out.println(staff.stream().max(Comparator.comparing(Employee::age)).get() + " " + staff.stream().min(Comparator.comparing(Employee::age)).map(Employee::name).orElse("?"));
        System.out.println(IntStream.rangeClosed(1, 5).boxed().collect(Collectors.toList()) + " " + IntStream.range(0, 5).map(x -> x * x).sum() + " " + IntStream.of(3, 1, 2).sorted().boxed().toList());
        System.out.println(Stream.iterate(1, x -> x * 2).limit(10).map(String::valueOf).collect(Collectors.joining(",")) + " " + Stream.iterate(1, x -> x < 50, x -> x * 3).toList());
        System.out.println(Stream.of("b", "a", "c", "a").distinct().sorted().toList() + " " + Stream.of(1, 2, 3, 4).reduce(0, Integer::sum) + " " + Stream.of(1, 2, 3, 4).reduce(Integer::max).get());
        System.out.println(Stream.of(List.of(1, 2), List.of(3), List.<Integer>of()).flatMap(List::stream).map(x -> x + 1).toList());
        System.out.println("" + Arrays.stream("the cat sat on the mat".split(" ")).collect(Collectors.groupingBy(Function.identity(), LinkedHashMap::new, Collectors.counting())));
        System.out.println("hello world".chars().filter(Character::isLetter).mapToObj(c -> (char) c).map(Character::toUpperCase).map(String::valueOf).collect(Collectors.joining()));
        System.out.println("banana".chars().mapToObj(c -> (char) c).collect(Collectors.groupingBy(c -> c, Collectors.counting())));
        System.out.println(IntStream.rangeClosed(1, 20).filter(n -> IntStream.rangeClosed(2, (int) Math.sqrt(n)).noneMatch(d -> n % d == 0) && n > 1).boxed().map(Object::toString).collect(Collectors.joining(" ")));
        IntSummaryStatistics st = staff.stream().mapToInt(Employee::age).summaryStatistics(); System.out.println(st + " " + st.getAverage());
        System.out.println(staff.stream().collect(Collectors.summarizingDouble(Employee::salary)));
        System.out.println(Stream.of(1, 2, 3, 4, 5, 6).takeWhile(x -> x < 4).toList() + " " + Stream.of(1, 2, 3, 4, 5, 6).dropWhile(x -> x < 4).toList() + " " + Stream.of(1, 2, 3, 4).skip(2).toList());
        System.out.println(Stream.of(1, 2, 3).anyMatch(x -> x > 2) + " " + Stream.of(1, 2, 3).allMatch(x -> x > 2) + " " + Stream.of(1, 2, 3).count() + " " + Stream.of(5, 6).findFirst() + " " + Stream.empty().findAny());
        Stream.of("one", "two", "three").peek(s -> System.out.print("<" + s + ">")).filter(s -> s.length() > 3).forEach(System.out::println);
        System.out.println(DoubleStream.of(1.5, 2.5, 3.5).map(x -> x * 2).boxed().toList() + " " + DoubleStream.of(1, 2, 3).average().orElse(0) + " " + LongStream.rangeClosed(1, 20).reduce(1, (a, b) -> a * b));
        System.out.println(Stream.of("a", "bb", "ccc").collect(Collectors.collectingAndThen(Collectors.toList(), Collections::unmodifiableList)) + " " + Stream.of(4, 5).collect(Collectors.reducing(0, x -> x * 2, Integer::sum)));
        System.out.println("" + Stream.of(1, 2, 3, 4, 5).collect(Collectors.teeing(Collectors.summingInt(x -> x), Collectors.counting(), (s, c) -> s + "/" + c)));
        System.out.println(Stream.of("x", "y").toArray().length + " " + Arrays.toString(Stream.of("x", "y").toArray(String[]::new)) + " " + Arrays.toString(IntStream.range(0, 4).toArray()));
        Supplier<Stream<Integer>> sup = () -> Stream.of(3, 1, 2); System.out.println(sup.get().sorted(Collections.reverseOrder()).toList() + " " + sup.get().mapToInt(Integer::intValue).max().getAsInt());
        System.out.println(Stream.of(1, 2, 3, 4).mapMulti((Integer x, Consumer<Object> c) -> { if (x % 2 == 0) { c.accept(x); c.accept(x * 10); } }).toList() + " " + Stream.concat(Stream.of(1), Stream.of(2)).toList());
        Optional<String> o = Optional.of("hey"); System.out.println(o.map(String::length).filter(n -> n > 2).isPresent() + " " + o + " " + Optional.empty() + " " + Optional.ofNullable((String) null).or(() -> Optional.of("alt")).get() + " " + o.flatMap(s -> Optional.of(s + "!")).get());
        o.ifPresentOrElse(v -> System.out.println("got " + v), () -> System.out.println("nothing")); System.out.println(OptionalInt.of(4) + " " + OptionalDouble.empty() + " " + Optional.of(1).equals(Optional.of(1)));
        try { Optional.empty().orElseThrow(); } catch (NoSuchElementException e) { System.out.println(e.getMessage()); } try { Optional.empty().orElseThrow(() -> new IllegalStateException("custom")); } catch (IllegalStateException e) { System.out.println(e); }
        try { Stream.of("a", "a").collect(Collectors.toMap(x -> x, x -> 1)); } catch (IllegalStateException e) { System.out.println(e.getMessage()); }
        Function<Integer, Integer> dbl = x -> x * 2, inc = x -> x + 1; System.out.println(dbl.andThen(inc).apply(5) + " " + dbl.compose(inc).apply(5) + " " + Function.<Integer>identity().apply(9));
        Predicate<String> empty = String::isEmpty; System.out.println(empty.negate().test("") + " " + empty.or(s -> s.length() > 3).test("long") + " " + empty.and(s -> true).test("") + " " + Predicate.not(empty).test("x") + " " + Predicate.isEqual("a").test("a"));
        BiFunction<Integer, Integer, Integer> mul = (a, b) -> a * b; System.out.println(mul.andThen(x -> -x).apply(3, 4)); UnaryOperator<String> up = String::toUpperCase; System.out.println(up.apply("abc")); BinaryOperator<Integer> mx = BinaryOperator.maxBy(Comparator.naturalOrder()); System.out.println(mx.apply(3, 9));
        IntBinaryOperator ib = Math::max; IntPredicate even = n -> n % 2 == 0; IntFunction<String> stars = "*"::repeat; ToIntFunction<String> len = String::length; System.out.println(ib.applyAsInt(4, 7) + " " + even.test(3) + " " + stars.apply(4) + " " + len.applyAsInt("four"));
        System.out.println("" + IntStream.iterate(10, i -> i - 3).limit(4).mapToObj(Integer::toString).collect(Collectors.toCollection(ArrayDeque::new)) + " " + Stream.generate(() -> "z").limit(3).collect(Collectors.joining()));
        List<int[]> triples = IntStream.rangeClosed(1, 20).boxed().flatMap(a -> IntStream.rangeClosed(a, 20).mapToObj(b -> new int[]{a, b, (int) Math.sqrt(a * a + b * b)})).filter(t -> t[0] * t[0] + t[1] * t[1] == t[2] * t[2]).toList(); triples.forEach(t -> System.out.print(Arrays.toString(t))); System.out.println();
        System.out.println(staff.stream().map(Employee::dept).collect(Collectors.toSet()) + " " + staff.stream().collect(Collectors.filtering(e -> e.age() < 30, Collectors.mapping(Employee::name, Collectors.toList()))) + " " + staff.stream().collect(Collectors.groupingBy(Employee::dept, Collectors.maxBy(Comparator.comparingInt(Employee::age)))).get("IT").get().name());
    }
}
