import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.stream.*;

public class Input {
    public static void main(String[] args) throws IOException {
        Scanner in = new Scanner(System.in);
        int n = in.nextInt(); long sum = 0; for (int i = 0; i < n; i++) sum += in.nextInt(); System.out.println("sum " + sum);
        in.nextLine(); String line = in.nextLine(); System.out.println("[" + line + "]"); System.out.println(in.nextDouble() + " " + in.next() + " " + in.hasNextInt() + " " + in.nextBoolean());
        in.nextLine(); while (in.hasNextLine()) { String l = in.nextLine(); if (l.isBlank()) break; String[] p = l.split("\\s*,\\s*"); System.out.println(p.length + " " + Arrays.toString(p)); }
        try { in.nextInt(); } catch (InputMismatchException e) { System.out.println("mismatch " + e.getMessage()); } System.out.println(in.next() + " " + in.hasNext()); try { in.next(); } catch (NoSuchElementException e) { System.out.println("no more"); }
        Path dir = Files.createTempDirectory("mj"); Path f = dir.resolve("a.txt"); Files.writeString(f, "one\ntwo\nthree\n"); System.out.println(Files.readAllLines(f) + " " + Files.size(f) + " " + Files.exists(f) + " " + f.getFileName());
        Files.write(f, List.of("x", "y"), StandardOpenOption.APPEND); try (Stream<String> s = Files.lines(f)) { System.out.println(s.map(String::toUpperCase).collect(Collectors.joining(","))); }
        try (BufferedWriter w = new BufferedWriter(new FileWriter(f.toFile()))) { w.write("first"); w.newLine(); w.write("second"); } try (BufferedReader r = new BufferedReader(new FileReader(f.toString()))) { String l; int k = 0; while ((l = r.readLine()) != null) System.out.println(++k + ": " + l); }
        try (PrintWriter pw = new PrintWriter(new File(dir.toFile(), "b.txt"))) { pw.printf("%d %s%n", 5, "five"); pw.println(3.5); } try (Scanner s = new Scanner(dir.resolve("b.txt").toFile())) { System.out.println(s.nextInt() + s.next() + s.nextDouble()); }
        try { new FileReader("/no/such/file"); } catch (FileNotFoundException e) { System.out.println(e.getMessage()); } try { Files.readString(Path.of("/no/such")); } catch (NoSuchFileException e) { System.out.println(e.getMessage()); }
        File[] fs = dir.toFile().listFiles(); Arrays.sort(fs); for (File x : fs) System.out.println(x.getName() + " " + x.length() + " " + x.isDirectory()); for (File x : fs) x.delete(); System.out.println(dir.toFile().delete() + " " + Files.exists(dir));
        System.err.println("to stderr"); System.exit(3);
    }
}
