import java.util.*;

public class Basics {
    static final int MAX = 5;
    static int counter;
    static long fact(int n) { return n <= 1 ? 1 : n * fact(n - 1); }
    static int fib(int n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
    static int sum(int... xs) { int s = 0; for (int x : xs) s += x; return s; }
    static String join(String sep, Object... xs) { StringBuilder b = new StringBuilder(); for (Object x : xs) { if (b.length() > 0) b.append(sep); b.append(x); } return b.toString(); }
    static boolean isPrime(int n) { if (n < 2) return false; for (int i = 2; i * i <= n; i++) if (n % i == 0) return false; return true; }
    static int gcd(int a, int b) { return b == 0 ? a : gcd(b, a % b); }

    public static void main(String[] args) {
        int a = 17, b = 5;
        System.out.println(a + b + " " + (a - b) + " " + a * b + " " + a / b + " " + a % b);
        System.out.println(-17 / 5 + " " + -17 % 5 + " " + 17 / -5 + " " + 17 % -5);
        System.out.println(a / 2.0 + " " + 10 / 4 + " " + 10 / 4f + " " + 1e10 + " " + 1.0 / 3 + " " + 100.0 + " " + 1e-5);
        System.out.println(Integer.MAX_VALUE + 1);
        System.out.println(Long.MAX_VALUE + " " + Long.MIN_VALUE + " " + (Long.MAX_VALUE + 1));
        System.out.println((byte) 200 + " " + (short) 70000 + " " + (int) 3.99 + " " + (int) -3.99 + " " + (char) 66 + " " + (int) 'A' + " " + (long) 1e19 + " " + (int) Double.NaN);
        System.out.println(1 << 33 | 5 + (1L << 33));
        System.out.println(-16 >> 2);
        System.out.println(-16 >>> 28);
        System.out.println((5 & 3) + " " + (5 | 3) + " " + (5 ^ 3) + " " + ~5);
        char c = 'a';
        c++;
        c += 2;
        System.out.println(c + " " + (c + 1) + " " + (char) (c + 1) + " " + c + 'x' + " " + (int) c);
        byte bb = 127;
        bb++;
        System.out.println(bb);
        short sh = 10;
        sh *= 2.5;
        System.out.println(sh);
        int x = 10;
        x += 3.7;
        System.out.println(x + " " + x++ + " " + ++x + " " + x-- + " " + --x);
        System.out.println(0.1 + 0.2);
        System.out.println(0.1f + 0.2f);
        System.out.println(1.0f * 3 + " " + 3.14159f + " " + 1.0E-10f + " " + 123456789.0f + " " + 1.0e7 + " " + 12345678.9);
        System.out.println(5.0 / 0 + " " + -5.0 / 0 + " " + 0.0 / 0 + " " + 5 % 3.5);
        System.out.println(true && false || true ^ true);
        String s = null;
        System.out.println("null: " + s + " " + (s == null));
        for (int i = 0; i < MAX; i++) { if (i == 1) continue; if (i == 4) break; System.out.print(i + " "); counter += i; }
        System.out.println(counter);
        int n = 0;
        while (true) { if (++n > 3) break; }
        do { n--; } while (n > 0);
        System.out.println(n);
        outer:
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { if (j == 2) continue outer; if (i == 2) break outer; System.out.print(i + "" + j + " "); }
        System.out.println();
        System.out.println(fact(20) + " " + fib(20) + " " + sum() + " " + sum(1) + " " + sum(1, 2, 3) + " " + sum(new int[] { 4, 5 }) + " " + join("-", 1, 'c', 2.5, "s", null, true));
        System.out.println(isPrime(97) + " " + isPrime(91) + " " + gcd(84, 36));
        int[] arr = { 5, 3, 9, 1 };
        int[][] grid = new int[3][4];
        grid[1][2] = 7;
        int[][] jag = { { 1 }, { 2, 3 }, {} };
        System.out.println(arr.length + " " + arr[2] + " " + grid[1][2] + grid[0][0] + " " + grid.length + "x" + grid[0].length + " " + jag[1][1] + jag[2].length);
        arr[0] += 10; arr[1]++; --arr[2]; arr[3] <<= 3;
        System.out.println(Arrays.toString(arr) + " " + Arrays.deepToString(jag) + Arrays.deepToString(grid));
        Arrays.sort(arr);
        System.out.println(Arrays.toString(arr) + Arrays.binarySearch(arr, 8) + " " + Arrays.stream(arr).sum());
        String[] names = new String[2];
        names[0] = "x";
        System.out.println(names[0] + names[1] + Arrays.asList(names));
        char[] cs = "hello".toCharArray();
        Arrays.sort(cs);
        System.out.println(new String(cs) + cs.length + String.valueOf(cs, 1, 2));
        System.out.println(cs);
        int v = 3;
        switch (v) { case 1: System.out.println("one"); case 3: System.out.println("three"); case 4: System.out.println("four"); break; default: System.out.println("other"); }
        String day = "TUE";
        switch (day) { case "MON", "TUE" -> System.out.println("work"); case "SUN" -> { System.out.println("free"); } default -> System.out.println("?"); }
        int len = switch (day) { case "MON" -> 1; case "TUE" -> { int q = 5; yield q * 2; } default -> 0; };
        System.out.println(len);
        var list = new ArrayList<Integer>();
        for (var i = 0; i < 3; i++) list.add(i * i);
        System.out.println(list);
        long big = 1L << 40; int hex = 0xFF, oct = 017, bin = 0b1010; long under = 1_000_000L;
        System.out.println(big + " " + hex + " " + oct + " " + bin + " " + under);
        System.out.println(10 == 10.0);
        System.out.println('a' + 'b' + "c" + 'd' + 1);
        final int k; if (a > 3) k = 1; else k = 2; System.out.println(k);
        System.out.println(a > b ? "big" : a == b ? "same" : "small");
        int i1 = 5; i1 = i1++ + ++i1; System.out.println(i1);
        long l = 5; l += 2.9; System.out.println(l); l = l * 3 / 2; System.out.println(l);
        double avg = (a + b) / 2; System.out.println(avg);
        System.out.println((Object) 5 instanceof Integer);
        System.out.println(Integer.toBinaryString(42) + " " + Integer.toHexString(-1) + " " + Long.toBinaryString(5L) + " " + Integer.parseInt("-42") + " " + Integer.valueOf(77) + " " + Double.parseDouble("3.5e2") + " " + Integer.toString(255, 16) + " " + Integer.parseInt("zz", 36));
        System.out.println(Integer.MIN_VALUE + " " + Math.abs(Integer.MIN_VALUE) + " " + -Integer.MIN_VALUE + " " + Integer.MIN_VALUE / -1);
        System.out.println(Character.isDigit('5') + " " + Character.toUpperCase('q') + " " + Character.getNumericValue('7') + " " + (char) ('a' + 1) + " " + (int) Character.forDigit(11, 16));
    }
}
