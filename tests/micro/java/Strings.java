import java.util.*;

public class Strings {
    public static void main(String[] args) {
        String s = "Hello, World";
        System.out.println(s.length() + " " + s.charAt(4) + " " + s.indexOf("o") + " " + s.lastIndexOf('o') + " " + s.indexOf('o', 5) + " " + s.indexOf("zz") + " " + s.substring(7) + " " + s.substring(0, 5));
        System.out.println(s.toUpperCase() + s.toLowerCase() + " " + s.replace('l', 'L') + " " + s.replace("World", "You") + " " + s.contains("World") + s.startsWith("Hell") + s.endsWith("x"));
        System.out.println("  trim me ".trim() + "|" + "  a b ".strip() + "|" + " x ".stripLeading() + "|" + " x ".stripTrailing() + "|" + "ab".repeat(3) + "|" + "".isEmpty() + "  ".isBlank());
        System.out.println(Arrays.toString("a,b,,c,,".split(",")) + Arrays.toString("a1b22c".split("\\d+")) + Arrays.toString("a b  c".split(" ")) + Arrays.toString("abc".split("")) + Arrays.toString("a,b,c".split(",", 2)) + Arrays.toString("a,b,,".split(",", -1)) + "x".split(",").length + " " + ",".split(",").length);
        System.out.println(String.join("-", "a", "b", "c") + " " + String.join("/", List.of("x", "y")) + " " + String.valueOf(3.0) + String.valueOf(true) + String.valueOf('c'));
        System.out.println("apple".compareTo("banana") + " " + "a".compareTo("abc") + " " + "B".compareToIgnoreCase("a") + " " + "abc".equals("ABC") + "abc".equalsIgnoreCase("ABC"));
        String a = "hi", b = "hi", c = new String("hi"), d = "h" + "i";
        System.out.println((a == b) + " " + (a == c) + " " + a.equals(c) + " " + (a == c.intern()));
        StringBuilder sb = new StringBuilder("abc");
        sb.append(1).append('x').append(2.5).append(true).append("end").insert(0, "<<").reverse();
        System.out.println(sb + " " + sb.length() + " " + sb.charAt(2) + " " + sb.indexOf("e"));
        sb.setLength(5); sb.setCharAt(0, 'Z'); sb.deleteCharAt(1); sb.delete(1, 2); sb.replace(0, 1, "QQ");
        System.out.println(sb.toString());
        System.out.println(String.format("%d|%5d|%-5d|%05d|%x|%X|%o|%,d|%+d|%(d", 42, 42, 42, 42, 255, 255, 8, 1234567, 5, -7));
        System.out.println(String.format("%f|%.2f|%10.3f|%-10.1f|%e|%.3e|%g|%,.2f", 3.14159, 3.14159, 3.14159, 3.14159, 12345.678, 0.00012, 0.5, 9876543.215));
        System.out.println(String.format("%s|%10s|%-10s|%.3s|%c|%b|%%|%n", "str", "right", "left", "truncate", 'c', true).trim());
        System.out.println(String.format("%2$s %1$s %s %s", "a", "b") + String.format("%08.3f", -3.14159) + String.format("%h", "hello"));
        System.out.printf("%s is %d years and %.1f%% done%n", "Bob", 42, 99.5);
        System.out.println("%d items".formatted(5));
        System.out.println("a-b-c".replaceAll("-", "+") + " " + "x1y22".replaceAll("[0-9]+", "#") + " " + "John Smith".replaceAll("(\\w+) (\\w+)", "$2, $1") + " " + "aaa".replaceFirst("a", "b"));
        System.out.println("hello123".matches("[a-z]+\\d+") + " " + "Hello".matches("[a-z]+") + " " + "a@b.com".matches("^[\\w.]+@[\\w.]+$"));
        String text = """
            Hello
              "Block"
            end\
             joined
            """;
        System.out.print(text);
        System.out.println("tab\there \"quoted\" back\\slash \u0041 \101 " + "é".length() + "ü".toUpperCase() + "ß");
        int vowels = 0;
        for (char ch : "the quick brown fox".toCharArray()) if ("aeiou".indexOf(ch) >= 0) vowels++;
        System.out.println(vowels);
        System.out.println("hello".chars().filter(ch -> ch == 'l').count() + " " + "abc".chars().sum() + " " + "banana".chars().distinct().count());
        System.out.println("hello".hashCode() + " " + "".hashCode() + " " + "The quick brown fox jumps".hashCode() + " " + Objects.hash(1, "a", 2.0) + " " + Arrays.hashCode(new int[] { 1, 2, 3 }) + " " + List.of(1, 2, 3).hashCode() + " " + Boolean.hashCode(true) + " " + Double.hashCode(1.5) + " " + Long.hashCode(1L << 33) + " " + "x".repeat(0).length());
        String rev = new StringBuilder("racecar").reverse().toString();
        System.out.println(rev.equals("racecar") ? "palindrome" : "no");
        System.out.println("one\ntwo\nthree".lines().count() + " " + "a\nb".lines().toList() + "  x".indent(2) + "|");
        char[] arr = { 'd', 'a', 't', 'a' };
        System.out.println(String.valueOf(arr) + new String(arr, 1, 2) + String.copyValueOf(arr).length());
        System.out.println("Ab1 _z".codePointAt(0) + " " + (int) "€".charAt(0) + " " + "😀".length() + " " + "😀x".codePointCount(0, 3) + " " + "a😀b".indexOf("b"));
        StringBuilder t = new StringBuilder();
        for (int i = 0; i < 5; i++) t.append(i).append(i < 4 ? ", " : "\n");
        System.out.print(t);
        System.out.println(t.isEmpty() + " " + "abc".contentEquals(new StringBuilder("abc")) + " " + "A,B;C".split("[,;]").length + " " + "x".compareTo("y"));
        String multi = "k1=v1;k2=v2";
        Map<String, String> m = new TreeMap<>();
        for (String kv : multi.split(";")) { String[] p = kv.split("="); m.put(p[0], p[1]); }
        System.out.println(m);
        System.out.println(1 + 2 + "3" + 4 + 5 + " " + (char) ('a' + 2) + " " + (1 + 'a') + " " + "" + 1 + 'a');
        System.out.println("%s %s".formatted(new int[0].length, Arrays.asList(1, 2)) + "é".getBytes(java.nio.charset.StandardCharsets.UTF_8).length);
        String str = "a"; str += 1; str += 'b'; str += 2.0; str += null; System.out.println(str);
        System.out.println("  lead".indexOf("lead") + "Mississippi".replace("ss", "SS").lastIndexOf("SS") + " " + "Mississippi".indexOf("ss", 3) + "abcabc".lastIndexOf("abc", 2));
        System.out.println("z".equals(null) + " " + "title case words".substring(0, 1).toUpperCase() + "title case words".substring(1));
        System.out.println(Integer.compare(3, 5) + Boolean.compare(true, false) + Character.compare('a', 'c') + " " + "b".compareTo("a"));
    }
}
