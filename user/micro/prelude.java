// SPDX-License-Identifier: GPL-3.0-or-later
// The part of Micro Java's library that is written in Java. Types are left out where they would only repeat "Object".
package java.lang;
interface Runnable { void run(); }
interface Comparable<T> { int compareTo(T o); }
interface AutoCloseable { void close(); }
interface Cloneable {}
interface CharSequence {}
interface Iterable<T> {
    Iterator iterator();
    default void forEach(Consumer f) { Iterator i = iterator(); while (i.hasNext()) f.accept(i.next()); }
    default Object spliterator() { return this; }
}
class Throwable {
    String message; Throwable cause; Object trace; ArrayList suppressed;
    Throwable() { trace = VM.trace(this); }
    Throwable(String message) { this.message = message; trace = VM.trace(this); }
    Throwable(String message, Throwable cause) { this.message = message; this.cause = cause; trace = VM.trace(this); }
    Throwable(Throwable cause) { this.cause = cause; if (cause != null) message = cause.toString(); trace = VM.trace(this); }
    String getMessage() { return message; }
    String getLocalizedMessage() { return getMessage(); }
    Throwable getCause() { return cause; }
    Throwable initCause(Throwable c) { cause = c; return this; }
    Throwable fillInStackTrace() { return this; }
    void printStackTrace() { VM.printTrace(this); }
    void printStackTrace(Object to) { to.print(VM.traceText(this)); }
    StackTraceElement[] getStackTrace() { return VM.elements(trace); }
    void setStackTrace(Object t) {}
    void addSuppressed(Throwable t) { if (suppressed == null) suppressed = new ArrayList(); suppressed.add(t); }
    Throwable[] getSuppressed() { Throwable[] r = new Throwable[suppressed == null ? 0 : suppressed.size()]; for (int i = 0; i < r.length; i++) r[i] = (Throwable) suppressed.get(i); return r; }
    public String toString() { String m = getLocalizedMessage(), n = getClass().getName(); return m != null ? n + ": " + m : n; }
}
record StackTraceElement(String className, String methodName, String fileName, int lineNumber) {
    String getClassName() { return className; }
    String getMethodName() { return methodName; }
    String getFileName() { return fileName; }
    int getLineNumber() { return lineNumber; }
    public String toString() { return className + "." + methodName + "(" + fileName + ":" + lineNumber + ")"; }
}
class Exception extends Throwable {}
class Error extends Throwable {}
class RuntimeException extends Exception {}
class ArithmeticException extends RuntimeException {}
class ArrayStoreException extends RuntimeException {}
class ClassCastException extends RuntimeException {}
class IllegalArgumentException extends RuntimeException {}
class NumberFormatException extends IllegalArgumentException {}
class IllegalStateException extends RuntimeException {}
class IllegalMonitorStateException extends RuntimeException {}
class IndexOutOfBoundsException extends RuntimeException {
    IndexOutOfBoundsException() {}
    IndexOutOfBoundsException(String s) { super(s); }
    IndexOutOfBoundsException(int i) { super("Index out of range: " + i); }
}
class ArrayIndexOutOfBoundsException extends IndexOutOfBoundsException {}
class StringIndexOutOfBoundsException extends IndexOutOfBoundsException {}
class NegativeArraySizeException extends RuntimeException {}
class NullPointerException extends RuntimeException {}
class UnsupportedOperationException extends RuntimeException {}
class SecurityException extends RuntimeException {}
class MatchException extends RuntimeException {}
class EnumConstantNotPresentException extends RuntimeException {}
class ReflectiveOperationException extends Exception {}
class ClassNotFoundException extends ReflectiveOperationException {}
class NoSuchFieldException extends ReflectiveOperationException {}
class NoSuchMethodException extends ReflectiveOperationException {}
class CloneNotSupportedException extends Exception {}
class InterruptedException extends Exception {}
class AssertionError extends Error {
    AssertionError() {}
    AssertionError(Object o) { super(String.valueOf(o)); }
    AssertionError(String s, Throwable c) { super(s, c); }
}
class LinkageError extends Error {}
class ExceptionInInitializerError extends LinkageError {}
class VirtualMachineError extends Error {}
class StackOverflowError extends VirtualMachineError {}
class OutOfMemoryError extends VirtualMachineError {}
class Thread implements Runnable {
    static int count, named; static Thread main = new Thread(null, "main"); static UncaughtExceptionHandler all;
    Runnable r; String name; int life, prio = 5, id; boolean daemon, virt, intr; UncaughtExceptionHandler handler; HashMap locals;
    static final int MIN_PRIORITY = 1, NORM_PRIORITY = 5, MAX_PRIORITY = 10;
    interface UncaughtExceptionHandler { void uncaughtException(Thread t, Throwable e); }
    enum State { NEW, RUNNABLE, BLOCKED, WAITING, TIMED_WAITING, TERMINATED }
    Thread() { this((Runnable) null, "Thread-" + named++); }
    Thread(Runnable r) { this(r, "Thread-" + named++); }
    Thread(String name) { this((Runnable) null, name); }
    Thread(Runnable r, String name) { this.r = r; this.name = name; id = count == 0 ? 1 : count + 21; count++; }
    public void run() { if (r != null) r.run(); }
    void start() {
        if (life != 0) throw new IllegalThreadStateException();
        life = 1;
        VM.start(this, daemon);
    }
    void go() {
        try { run(); } catch (Throwable e) { if (handler != null) handler.uncaughtException(this, e); else if (all != null) all.uncaughtException(this, e); else VM.threadDied(name, e); }
        synchronized (this) { life = 2; notifyAll(); }
    }
    static Thread currentThread() { Object t = VM.self(); return t == null ? main : (Thread) t; }
    static void waitOn(Object o, long ms) {
        Thread t = currentThread();
        if (t.intr || VM.wait(o, ms) == 2) { t.intr = false; throw new InterruptedException(); }
    }
    static void sleep(long ms) {
        if (ms < 0) throw new IllegalArgumentException("timeout value is negative");
        Thread t = currentThread();
        if (t.intr || VM.sleep(ms)) { t.intr = false; throw new InterruptedException("sleep interrupted"); }
    }
    static void sleep(long ms, int ns) { sleep(ms); }
    static void sleep(Duration d) { sleep(d.toMillis()); }
    final void join() { synchronized (this) { while (life == 1) wait(); } }
    final void join(long ms) {
        if (ms == 0) { join(); return; }
        long end = System.nanoTime() + ms * 1000000;
        synchronized (this) { while (life == 1) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) break; wait(left); } }
    }
    boolean join(Duration d) { join(Math.max(d.toMillis(), 1)); return life == 2; }
    void interrupt() { if (life == 2) return; intr = true; VM.interrupt(this, this == main); }
    boolean isInterrupted() { return intr; }
    static boolean interrupted() { Thread t = currentThread(); boolean b = t.intr; t.intr = false; return b; }
    boolean isAlive() { return life == 1 || this == main; }
    State getState() { if (life == 0 && this != main) return State.NEW; if (life == 2) return State.TERMINATED; return switch (VM.state(this)) { case 1 -> State.WAITING; case 2 -> State.TIMED_WAITING; default -> State.RUNNABLE; }; }
    boolean isDaemon() { return daemon; }
    void setDaemon(boolean d) { if (life == 1) throw new IllegalThreadStateException(); daemon = d; }
    boolean isVirtual() { return virt; }
    void setPriority(int p) { if (p < 1 || p > 10) throw new IllegalArgumentException(); prio = p; }
    int getPriority() { return prio; }
    void setName(String n) { name = n; }
    void setUncaughtExceptionHandler(UncaughtExceptionHandler h) { handler = h; }
    static void setDefaultUncaughtExceptionHandler(UncaughtExceptionHandler h) { all = h; }
    UncaughtExceptionHandler getUncaughtExceptionHandler() { return handler; }
    String getName() { return name; }
    long getId() { return id; }
    long threadId() { return id; }
    StackTraceElement[] getStackTrace() { return new Throwable().getStackTrace(); }
    static void yield() { VM.yield(); }
    static void onSpinWait() { VM.yield(); }
    static int activeCount() { return 1; }
    static boolean holdsLock(Object o) { return VM.owned(o); }
    static Thread startVirtualThread(Runnable r) { return ofVirtual().start(r); }
    static Builder ofVirtual() { Builder b = new Builder(); b.virt = true; b.day = true; b.n = ""; return b; }
    static Builder ofPlatform() { return new Builder(); }
    static class Builder {
        String n; long next = -1; boolean virt, day;
        Builder name(String s) { n = s; return this; }
        Builder name(String s, long i) { n = s; next = i; return this; }
        Builder daemon() { day = true; return this; }
        Builder daemon(boolean b) { day = b; return this; }
        Builder priority(int p) { return this; }
        Thread unstarted(Runnable r) { Thread t = n == null ? new Thread(r) : new Thread(r, next < 0 ? n : n + next++); t.virt = virt; t.daemon = day; return t; }
        Thread start(Runnable r) { Thread t = unstarted(r); t.start(); return t; }
        ThreadFactory factory() { return r -> unstarted(r); }
    }
    public String toString() { return virt ? "VirtualThread[#" + id + (name.isEmpty() ? "" : "," + name) + "]/runnable@ForkJoinPool-1-worker-1" : "Thread[#" + id + "," + name + "," + prio + "," + (life == 2 ? "" : "main") + "]"; }
}
class IllegalThreadStateException extends IllegalArgumentException {}
class ThreadLocal<T> {
    Supplier s;
    static ThreadLocal withInitial(Supplier s) { ThreadLocal t = new ThreadLocal(); t.s = s; return t; }
    protected Object initialValue() { return s == null ? null : s.get(); }
    private HashMap map() { Thread t = Thread.currentThread(); if (t.locals == null) t.locals = new HashMap(); return t.locals; }
    Object get() { HashMap m = map(); if (!m.containsKey(this)) m.put(this, initialValue()); return m.get(this); }
    void set(Object x) { map().put(this, x); }
    void remove() { map().remove(this); }
}
class InheritableThreadLocal<T> extends ThreadLocal {}

package java.io;
interface Closeable extends AutoCloseable {}
interface Serializable {}
class IOException extends Exception {}
class FileNotFoundException extends IOException {}
class EOFException extends IOException {}
class UncheckedIOException extends RuntimeException {}
package java.nio.file;
class FileSystemException extends java.io.IOException {}
class NoSuchFileException extends FileSystemException {}
class FileAlreadyExistsException extends FileSystemException {}
class DirectoryNotEmptyException extends FileSystemException {}
class InvalidPathException extends IllegalArgumentException {}
interface OpenOption {}
interface CopyOption {}
enum StandardOpenOption implements OpenOption { READ, WRITE, APPEND, TRUNCATE_EXISTING, CREATE, CREATE_NEW, DELETE_ON_CLOSE, SPARSE, SYNC, DSYNC }
enum StandardCopyOption implements CopyOption { REPLACE_EXISTING, COPY_ATTRIBUTES, ATOMIC_MOVE }

package java.util.regex;
class PatternSyntaxException extends IllegalArgumentException { String getDescription() { return message.substring(0, message.indexOf(" near index")); } }

package java.util;
interface Iterator<T> {
    boolean hasNext();
    Object next();
    default void remove() { throw new UnsupportedOperationException("remove"); }
    default void forEachRemaining(Consumer f) { while (hasNext()) f.accept(next()); }
}
class NoSuchElementException extends RuntimeException {}
class InputMismatchException extends NoSuchElementException {}
class ConcurrentModificationException extends RuntimeException {}
class EmptyStackException extends RuntimeException {}
class IllegalFormatException extends IllegalArgumentException {}
class MissingFormatArgumentException extends IllegalFormatException {}
class UnknownFormatConversionException extends IllegalFormatException {}
class IllegalFormatConversionException extends IllegalFormatException {}
class DuplicateFormatFlagsException extends IllegalFormatException {}
class MissingResourceException extends RuntimeException {}
interface Comparator<T> {
    int compare(Object a, Object b);
    default Comparator reversed() { return (a, b) -> compare(b, a); }
    default Comparator thenComparing(Object f) {
        Comparator g = VM.arity(f) == 1 ? comparing((Function) f) : (Comparator) f;
        return (a, b) -> { int c = compare(a, b); return c != 0 ? c : g.compare(a, b); };
    }
    default Comparator thenComparing(Function f, Comparator h) { return (a, b) -> { int c = compare(a, b); return c != 0 ? c : h.compare(f.apply(a), f.apply(b)); }; }
    default Comparator thenComparingInt(ToIntFunction f) { return thenComparing(comparingInt(f)); }
    default Comparator thenComparingLong(ToLongFunction f) { return thenComparing(comparingLong(f)); }
    default Comparator thenComparingDouble(ToDoubleFunction f) { return thenComparing(comparingDouble(f)); }
    static Comparator comparing(Function f) { return (a, b) -> VM.compare(f.apply(a), f.apply(b)); }
    static Comparator comparing(Function f, Comparator h) { return (a, b) -> h.compare(f.apply(a), f.apply(b)); }
    static Comparator comparingInt(ToIntFunction f) { return (a, b) -> VM.compare(f.applyAsInt(a), f.applyAsInt(b)); }
    static Comparator comparingLong(ToLongFunction f) { return (a, b) -> VM.compare(f.applyAsLong(a), f.applyAsLong(b)); }
    static Comparator comparingDouble(ToDoubleFunction f) { return (a, b) -> VM.compare(f.applyAsDouble(a), f.applyAsDouble(b)); }
    static Comparator naturalOrder() { return (a, b) -> VM.compare(a, b); }
    static Comparator reverseOrder() { return (a, b) -> VM.compare(b, a); }
    static Comparator nullsFirst(Comparator h) { return (a, b) -> a == null ? b == null ? 0 : -1 : b == null ? 1 : h.compare(a, b); }
    static Comparator nullsLast(Comparator h) { return (a, b) -> a == null ? b == null ? 0 : 1 : b == null ? -1 : h.compare(a, b); }
}
class Optional<T> {
    Object v;
    static Optional EMPTY = new Optional();
    static Optional make(Object x) { Optional o = new Optional(); o.v = x; return o; }
    static Optional of(Object x) { if (x == null) throw new NullPointerException(); return make(x); }
    static Optional ofNullable(Object x) { return x == null ? EMPTY : make(x); }
    static Optional empty() { return EMPTY; }
    boolean isPresent() { return v != null; }
    boolean isEmpty() { return v == null; }
    Object get() { if (v == null) throw new NoSuchElementException("No value present"); return v; }
    int getAsInt() { return (Integer) get(); }
    long getAsLong() { return (Long) get(); }
    double getAsDouble() { return (Double) get(); }
    Object orElseThrow() { return get(); }
    Object orElseThrow(Supplier s) { if (v == null) throw (Throwable) s.get(); return v; }
    Object orElse(Object x) { return v == null ? x : v; }
    Object orElseGet(Supplier s) { return v == null ? s.get() : v; }
    void ifPresent(Consumer f) { if (v != null) f.accept(v); }
    void ifPresentOrElse(Consumer f, Runnable g) { if (v != null) f.accept(v); else g.run(); }
    Optional map(Function f) { return v == null ? this : ofNullable(f.apply(v)); }
    Optional flatMap(Function f) { return v == null ? this : (Optional) f.apply(v); }
    Optional filter(Predicate f) { return v == null || f.test(v) ? this : EMPTY; }
    Optional or(Supplier s) { return v == null ? (Optional) s.get() : this; }
    Object stream() { return v == null ? Stream.empty() : Stream.of(v); }
    public boolean equals(Object o) { return o instanceof Optional p && Objects.equals(v, p.v); }
    public int hashCode() { return Objects.hashCode(v); }
    public String toString() { String n = getClass().getSimpleName(); return v == null ? n + ".empty" : n + "[" + v + "]"; }
}
class OptionalInt extends Optional {
    static OptionalInt of(int x) { OptionalInt o = new OptionalInt(); o.v = x; return o; }
    static OptionalInt empty() { return new OptionalInt(); }
}
class OptionalLong extends Optional {
    static OptionalLong of(long x) { OptionalLong o = new OptionalLong(); o.v = x; return o; }
    static OptionalLong empty() { return new OptionalLong(); }
}
class OptionalDouble extends Optional {
    static OptionalDouble of(double x) { OptionalDouble o = new OptionalDouble(); o.v = x; return o; }
    static OptionalDouble empty() { return new OptionalDouble(); }
}
class Objects {
    static boolean equals(Object a, Object b) { return a == null ? b == null : a.equals(b); }
    static boolean deepEquals(Object a, Object b) { return Arrays.deepEquals(new Object[] { a }, new Object[] { b }); }
    static int hashCode(Object a) { return a == null ? 0 : a.hashCode(); }
    static int hash(Object... a) { return Arrays.hashCode(a); }
    static String toString(Object a) { return String.valueOf(a); }
    static String toString(Object a, String d) { return a == null ? d : a.toString(); }
    static boolean isNull(Object a) { return a == null; }
    static boolean nonNull(Object a) { return a != null; }
    static Object requireNonNull(Object a) { if (a == null) throw new NullPointerException(); return a; }
    static Object requireNonNull(Object a, Object m) { if (a == null) throw new NullPointerException(m instanceof String s ? s : (String) ((Supplier) m).get()); return a; }
    static Object requireNonNullElse(Object a, Object b) { return a != null ? a : b; }
    static Object requireNonNullElseGet(Object a, Supplier b) { return a != null ? a : b.get(); }
    static int compare(Object a, Object b, Comparator c) { return a == b ? 0 : c.compare(a, b); }
    static int checkIndex(int i, int n) { if (i < 0 || i >= n) throw new IndexOutOfBoundsException("Index " + i + " out of bounds for length " + n); return i; }
}
class StringJoiner {
    String sep, pre = "", post = ""; StringBuilder b; String none;
    StringJoiner(Object sep) { this.sep = sep.toString(); }
    StringJoiner(Object sep, Object pre, Object post) { this.sep = sep.toString(); this.pre = pre.toString(); this.post = post.toString(); }
    StringJoiner add(Object s) { if (b == null) b = new StringBuilder(); else b.append(sep); b.append(s); return this; }
    StringJoiner setEmptyValue(String s) { none = s; return this; }
    int length() { return toString().length(); }
    public String toString() { return b == null && none != null ? none : pre + (b == null ? "" : b) + post; }
}
class Random {
    long seed; double next; boolean have;
    Random() { seed = (VM.random() ^ 0x5DEECE66DL) & ((1L << 48) - 1); }
    Random(long s) { setSeed(s); }
    void setSeed(long s) { seed = (s ^ 0x5DEECE66DL) & ((1L << 48) - 1); have = false; }
    int next(int bits) { seed = (seed * 0x5DEECE66DL + 0xBL) & ((1L << 48) - 1); return (int) (seed >>> (48 - bits)); }
    int nextInt() { return next(32); }
    int nextInt(int bound) {
        if (bound <= 0) throw new IllegalArgumentException("bound must be positive");
        int r = next(31), m = bound - 1;
        if ((bound & m) == 0) return (int) ((bound * (long) r) >> 31);
        for (int u = r; u - (r = u % bound) + m < 0; u = next(31)) {}
        return r;
    }
    int nextInt(int from, int to) {
        if (from >= to) throw new IllegalArgumentException("bound must be greater than origin");
        int r = nextInt(), n = to - from, m = n - 1;
        if ((n & m) == 0) return (r & m) + from;
        if (n > 0) { for (int u = r >>> 1; u + m - (r = u % n) < 0; u = nextInt() >>> 1) {} return r + from; }
        while (r < from || r >= to) r = nextInt();
        return r;
    }
    long nextLong() { return ((long) next(32) << 32) + next(32); }
    long nextLong(long to) { return nextLong(0, to); }
    long nextLong(long from, long to) {
        long r = nextLong(), n = to - from, m = n - 1;
        if ((n & m) == 0L) return (r & m) + from;
        for (long u = r >>> 1; u + m - (r = u % n) < 0L; u = nextLong() >>> 1) {}
        return r + from;
    }
    boolean nextBoolean() { return next(1) != 0; }
    double nextDouble() { return (((long) next(26) << 27) + next(27)) * 1.1102230246251565E-16; }
    double nextDouble(double to) { return nextDouble() * to; }
    double nextDouble(double from, double to) { return nextDouble() * (to - from) + from; }
    float nextFloat() { return next(24) * 5.9604645E-8f; }
    double nextGaussian() {
        if (have) { have = false; return next; }
        double a, b, s;
        do { a = 2 * nextDouble() - 1; b = 2 * nextDouble() - 1; s = a * a + b * b; } while (s >= 1 || s == 0);
        double m = Math.sqrt(-2 * Math.log(s) / s);
        next = b * m; have = true;
        return a * m;
    }
    void nextBytes(byte[] b) { for (int i = 0; i < b.length;) for (int r = nextInt(), n = Math.min(b.length - i, 4); n-- > 0; r >>= 8) b[i++] = (byte) r; }
    Object ints(long n, int a, int b) { return IntStream.generate(() -> nextInt(a, b)).limit(n); }
    Object ints(long n) { return IntStream.generate(() -> nextInt()).limit(n); }
    Object ints(int a, int b) { return IntStream.generate(() -> nextInt(a, b)); }
    Object doubles(long n) { return DoubleStream.generate(() -> nextDouble()).limit(n); }
    Object doubles() { return DoubleStream.generate(() -> nextDouble()); }
}
class SplittableRandom extends Random { SplittableRandom() {} SplittableRandom(long s) { super(s); } }
class ThreadLocalRandom extends Random { static ThreadLocalRandom one = new ThreadLocalRandom(); static ThreadLocalRandom current() { return one; } }
class SecureRandom extends Random {}
class UUID {
    String s;
    static UUID randomUUID() {
        UUID u = new UUID();
        Random r = new Random();
        u.s = String.format("%08x-%04x-4%03x-%04x-%08x%04x", r.nextInt(), r.nextInt(65536), r.nextInt(4096), 0x8000 | r.nextInt(16384), r.nextInt(), r.nextInt(65536));
        return u;
    }
    static UUID fromString(String s) { if (!s.matches("[0-9a-fA-F]{1,8}(-[0-9a-fA-F]{1,4}){3}-[0-9a-fA-F]{1,12}")) throw new IllegalArgumentException("Invalid UUID string: " + s); UUID u = new UUID(); u.s = s.toLowerCase(); return u; }
    public boolean equals(Object o) { return o instanceof UUID u && u.s.equals(s); }
    public int hashCode() { return s.hashCode(); }
    public String toString() { return s; }
}
class IntSummaryStatistics {
    long n, sum; int min = Integer.MAX_VALUE, max = Integer.MIN_VALUE;
    void accept(int x) { n++; sum += x; min = Math.min(min, x); max = Math.max(max, x); }
    long getCount() { return n; }
    long getSum() { return sum; }
    int getMin() { return min; }
    int getMax() { return max; }
    double getAverage() { return n == 0 ? 0.0 : (double) sum / n; }
    public String toString() { return String.format("IntSummaryStatistics{count=%d, sum=%d, min=%d, average=%f, max=%d}", n, sum, min, getAverage(), max); }
}
class LongSummaryStatistics {
    long n, sum, min = Long.MAX_VALUE, max = Long.MIN_VALUE;
    void accept(long x) { n++; sum += x; min = Math.min(min, x); max = Math.max(max, x); }
    long getCount() { return n; }
    long getSum() { return sum; }
    long getMin() { return min; }
    long getMax() { return max; }
    double getAverage() { return n == 0 ? 0.0 : (double) sum / n; }
    public String toString() { return String.format("LongSummaryStatistics{count=%d, sum=%d, min=%d, average=%f, max=%d}", n, sum, min, getAverage(), max); }
}
class DoubleSummaryStatistics {
    long n; double sum, min = Double.POSITIVE_INFINITY, max = Double.NEGATIVE_INFINITY;
    void accept(double x) { n++; sum += x; min = Math.min(min, x); max = Math.max(max, x); }
    long getCount() { return n; }
    double getSum() { return sum; }
    double getMin() { return min; }
    double getMax() { return max; }
    double getAverage() { return n == 0 ? 0.0 : sum / n; }
    public String toString() { return String.format("DoubleSummaryStatistics{count=%d, sum=%f, min=%f, average=%f, max=%f}", n, sum, min, getAverage(), max); }
}

package java.util.function;
interface Function<T, R> {
    Object apply(Object a);
    default Function andThen(Function g) { return x -> g.apply(apply(x)); }
    default Function compose(Function g) { return x -> apply(g.apply(x)); }
    static Function identity() { return x -> x; }
}
interface BiFunction<T, U, R> { Object apply(Object a, Object b); default BiFunction andThen(Function g) { return (a, b) -> g.apply(apply(a, b)); } }
interface UnaryOperator<T> extends Function { static UnaryOperator identity() { return x -> x; } }
interface BinaryOperator<T> extends BiFunction {
    static BinaryOperator minBy(Comparator c) { return (a, b) -> c.compare(a, b) <= 0 ? a : b; }
    static BinaryOperator maxBy(Comparator c) { return (a, b) -> c.compare(a, b) >= 0 ? a : b; }
}
interface Supplier<T> { Object get(); }
interface Consumer<T> { void accept(Object a); default Consumer andThen(Consumer g) { return x -> { accept(x); g.accept(x); }; } }
interface BiConsumer<T, U> { void accept(Object a, Object b); default BiConsumer andThen(BiConsumer g) { return (x, y) -> { accept(x, y); g.accept(x, y); }; } }
interface Predicate<T> {
    boolean test(Object a);
    default Predicate and(Predicate g) { return x -> test(x) && g.test(x); }
    default Predicate or(Predicate g) { return x -> test(x) || g.test(x); }
    default Predicate negate() { return x -> !test(x); }
    static Predicate not(Predicate g) { return x -> !g.test(x); }
    static Predicate isEqual(Object o) { return x -> Objects.equals(o, x); }
}
interface BiPredicate<T, U> { boolean test(Object a, Object b); default BiPredicate negate() { return (x, y) -> !test(x, y); } default BiPredicate and(BiPredicate g) { return (x, y) -> test(x, y) && g.test(x, y); } }
interface IntFunction<R> { Object apply(int a); }
interface LongFunction<R> { Object apply(long a); }
interface DoubleFunction<R> { Object apply(double a); }
interface IntPredicate {
    boolean test(int a);
    default IntPredicate and(IntPredicate g) { return x -> test(x) && g.test(x); }
    default IntPredicate or(IntPredicate g) { return x -> test(x) || g.test(x); }
    default IntPredicate negate() { return x -> !test(x); }
}
interface LongPredicate { boolean test(long a); }
interface DoublePredicate { boolean test(double a); }
interface IntUnaryOperator {
    int applyAsInt(int a);
    default IntUnaryOperator andThen(IntUnaryOperator g) { return x -> g.applyAsInt(applyAsInt(x)); }
    default IntUnaryOperator compose(IntUnaryOperator g) { return x -> applyAsInt(g.applyAsInt(x)); }
    static IntUnaryOperator identity() { return x -> x; }
}
interface LongUnaryOperator { long applyAsLong(long a); }
interface DoubleUnaryOperator {
    double applyAsDouble(double a);
    default DoubleUnaryOperator andThen(DoubleUnaryOperator g) { return x -> g.applyAsDouble(applyAsDouble(x)); }
    default DoubleUnaryOperator compose(DoubleUnaryOperator g) { return x -> applyAsDouble(g.applyAsDouble(x)); }
    static DoubleUnaryOperator identity() { return x -> x; }
}
interface IntBinaryOperator { int applyAsInt(int a, int b); }
interface LongBinaryOperator { long applyAsLong(long a, long b); }
interface DoubleBinaryOperator { double applyAsDouble(double a, double b); }
interface ToIntFunction<T> { int applyAsInt(Object a); }
interface ToLongFunction<T> { long applyAsLong(Object a); }
interface ToDoubleFunction<T> { double applyAsDouble(Object a); }
interface ToIntBiFunction<T, U> { int applyAsInt(Object a, Object b); }
interface ToLongBiFunction<T, U> { long applyAsLong(Object a, Object b); }
interface ToDoubleBiFunction<T, U> { double applyAsDouble(Object a, Object b); }
interface IntToDoubleFunction { double applyAsDouble(int a); }
interface IntToLongFunction { long applyAsLong(int a); }
interface DoubleToIntFunction { int applyAsInt(double a); }
interface IntConsumer { void accept(int a); default IntConsumer andThen(IntConsumer g) { return x -> { accept(x); g.accept(x); }; } }
interface LongConsumer { void accept(long a); }
interface DoubleConsumer { void accept(double a); }
interface ObjIntConsumer<T> { void accept(Object a, int b); }
interface IntSupplier { int getAsInt(); }
interface LongSupplier { long getAsLong(); }
interface DoubleSupplier { double getAsDouble(); }
interface BooleanSupplier { boolean getAsBoolean(); }

package java.util.stream;
class Collector<T, A, R> {
    Supplier s; BiConsumer a; Function f;
    static Collector of(Supplier s, BiConsumer a, Object combine, Function f) { Collector c = new Collector(); c.s = s; c.a = a; c.f = f; return c; }
    static Collector of(Supplier s, BiConsumer a, Object combine) { return of(s, a, combine, null); }
    Object finish(Object o) { return f == null ? o : f.apply(o); }
    Supplier supplier() { return s; }
    BiConsumer accumulator() { return a; }
    Function finisher() { return x -> finish(x); }
}
class Collectors {
    static Collector to(Supplier s, BiConsumer a, Function f) { return Collector.of(s, a, null, f); }
    static Collector toList() { return to(() -> new ArrayList(), (l, x) -> l.add(x), null); }
    static Collector toUnmodifiableList() { return to(() -> new ArrayList(), (l, x) -> l.add(x), l -> List.copyOf(l)); }
    static Collector toSet() { return to(() -> new HashSet(), (l, x) -> l.add(x), null); }
    static Collector toUnmodifiableSet() { return toSet(); }
    static Collector toCollection(Supplier s) { return to(s, (l, x) -> l.add(x), null); }
    static Collector joining() { return joining(""); }
    static Collector joining(Object sep) { return to(() -> new StringJoiner(sep), (j, x) -> j.add(x), j -> j.toString()); }
    static Collector joining(Object sep, Object pre, Object post) { return to(() -> new StringJoiner(sep, pre, post), (j, x) -> j.add(x), j -> j.toString()); }
    static Collector counting() { return to(() -> new long[1], (c, x) -> c[0]++, c -> c[0]); }
    static Collector summingInt(ToIntFunction f) { return to(() -> new int[1], (c, x) -> c[0] += f.applyAsInt(x), c -> c[0]); }
    static Collector summingLong(ToLongFunction f) { return to(() -> new long[1], (c, x) -> c[0] += f.applyAsLong(x), c -> c[0]); }
    static Collector summingDouble(ToDoubleFunction f) { return to(() -> new double[1], (c, x) -> c[0] += f.applyAsDouble(x), c -> c[0]); }
    static Collector averagingDouble(ToDoubleFunction f) { return to(() -> new double[2], (c, x) -> { c[0] += f.applyAsDouble(x); c[1]++; }, c -> c[1] == 0 ? 0.0 : c[0] / c[1]); }
    static Collector averagingInt(ToDoubleFunction f) { return averagingDouble(f); }
    static Collector averagingLong(ToDoubleFunction f) { return averagingDouble(f); }
    static Collector summarizingInt(ToIntFunction f) { return to(() -> new IntSummaryStatistics(), (c, x) -> c.accept(f.applyAsInt(x)), null); }
    static Collector summarizingLong(ToLongFunction f) { return to(() -> new LongSummaryStatistics(), (c, x) -> c.accept(f.applyAsLong(x)), null); }
    static Collector summarizingDouble(ToDoubleFunction f) { return to(() -> new DoubleSummaryStatistics(), (c, x) -> c.accept(f.applyAsDouble(x)), null); }
    static Collector minBy(Comparator h) { return reducing((a, b) -> h.compare(a, b) <= 0 ? a : b); }
    static Collector maxBy(Comparator h) { return reducing((a, b) -> h.compare(a, b) >= 0 ? a : b); }
    static Collector reducing(BinaryOperator f) { return to(() -> new Object[1], (c, x) -> c[0] = c[0] == null ? x : f.apply(c[0], x), c -> Optional.ofNullable(c[0])); }
    static Collector reducing(Object first, BinaryOperator f) { return to(() -> new Object[] { first }, (c, x) -> c[0] = f.apply(c[0], x), c -> c[0]); }
    static Collector reducing(Object first, Function g, BinaryOperator f) { return to(() -> new Object[] { first }, (c, x) -> c[0] = f.apply(c[0], g.apply(x)), c -> c[0]); }
    static Collector mapping(Function g, Collector d) { return to(d.s, (c, x) -> d.a.accept(c, g.apply(x)), d.f); }
    static Collector filtering(Predicate g, Collector d) { return to(d.s, (c, x) -> { if (g.test(x)) d.a.accept(c, x); }, d.f); }
    static Collector flatMapping(Function g, Collector d) { return to(d.s, (c, x) -> g.apply(x).forEach(y -> d.a.accept(c, y)), d.f); }
    static Collector collectingAndThen(Collector d, Function g) { return to(d.s, d.a, c -> g.apply(d.finish(c))); }
    static Collector groupingBy(Function f) { return groupingBy(f, () -> new HashMap(), toList()); }
    static Collector groupingBy(Function f, Collector d) { return groupingBy(f, () -> new HashMap(), d); }
    static Collector groupingBy(Function f, Supplier m, Collector d) {
        return to(m, (c, x) -> {
            Object k = Objects.requireNonNull(f.apply(x), "element cannot be mapped to a null key"), v = c.get(k);
            if (v == null) c.put(k, v = d.s.get());
            d.a.accept(v, x);
        }, c -> { if (d.f != null) c.replaceAll((k, v) -> d.f.apply(v)); return c; });
    }
    static Collector groupingByConcurrent(Function f) { return groupingBy(f); }
    static Collector partitioningBy(Predicate f) { return partitioningBy(f, toList()); }
    static Collector partitioningBy(Predicate f, Collector d) {
        return to(() -> { Map m = new LinkedHashMap(); m.put(false, d.s.get()); m.put(true, d.s.get()); return m; }, (c, x) -> d.a.accept(c.get(f.test(x)), x),
            c -> { if (d.f != null) c.replaceAll((k, v) -> d.f.apply(v)); return c; });
    }
    static Collector toMap(Function k, Function v) { return toMap(k, v, null, () -> new HashMap()); }
    static Collector toMap(Function k, Function v, BinaryOperator f) { return toMap(k, v, f, () -> new HashMap()); }
    static Collector toMap(Function k, Function v, BinaryOperator f, Supplier m) {
        return to(m, (c, x) -> {
            Object key = k.apply(x), val = Objects.requireNonNull(v.apply(x));
            if (!c.containsKey(key)) c.put(key, val);
            else if (f == null) throw new IllegalStateException("Duplicate key " + key + " (attempted merging values " + c.get(key) + " and " + val + ")");
            else c.put(key, f.apply(c.get(key), val));
        }, null);
    }
    static Collector toUnmodifiableMap(Function k, Function v) { return toMap(k, v); }
    static Collector teeing(Collector a, Collector b, BiFunction f) { return to(() -> new Object[] { a.s.get(), b.s.get() }, (c, x) -> { a.a.accept(c[0], x); b.a.accept(c[1], x); }, c -> f.apply(a.finish(c[0]), b.finish(c[1]))); }
}

package java.util.concurrent.atomic;
class AtomicInteger {
    int v;
    AtomicInteger() {}
    AtomicInteger(int x) { v = x; }
    int get() { return v; }
    int intValue() { return v; }
    void set(int x) { v = x; }
    void lazySet(int x) { v = x; }
    int incrementAndGet() { return ++v; }
    int decrementAndGet() { return --v; }
    int getAndIncrement() { return v++; }
    int getAndDecrement() { return v--; }
    int addAndGet(int x) { return v += x; }
    int getAndAdd(int x) { int o = v; v += x; return o; }
    int getAndSet(int x) { int o = v; v = x; return o; }
    boolean compareAndSet(int a, int b) { if (v != a) return false; v = b; return true; }
    int updateAndGet(IntUnaryOperator f) { return v = f.applyAsInt(v); }
    int getAndUpdate(IntUnaryOperator f) { int o = v; v = f.applyAsInt(v); return o; }
    int accumulateAndGet(int x, IntBinaryOperator f) { return v = f.applyAsInt(v, x); }
    public String toString() { return "" + v; }
}
class AtomicLong {
    long v;
    AtomicLong() {}
    AtomicLong(long x) { v = x; }
    long get() { return v; }
    long longValue() { return v; }
    void set(long x) { v = x; }
    long incrementAndGet() { return ++v; }
    long decrementAndGet() { return --v; }
    long getAndIncrement() { return v++; }
    long getAndDecrement() { return v--; }
    long addAndGet(long x) { return v += x; }
    long getAndAdd(long x) { long o = v; v += x; return o; }
    long getAndSet(long x) { long o = v; v = x; return o; }
    boolean compareAndSet(long a, long b) { if (v != a) return false; v = b; return true; }
    long updateAndGet(LongUnaryOperator f) { return v = f.applyAsLong(v); }
    long accumulateAndGet(long x, LongBinaryOperator f) { return v = f.applyAsLong(v, x); }
    public String toString() { return "" + v; }
}
class LongAdder extends AtomicLong { void add(long x) { v += x; } void increment() { v++; } void decrement() { v--; } long sum() { return v; } void reset() { v = 0; } }
class AtomicBoolean {
    boolean v;
    AtomicBoolean() {}
    AtomicBoolean(boolean x) { v = x; }
    boolean get() { return v; }
    void set(boolean x) { v = x; }
    boolean getAndSet(boolean x) { boolean o = v; v = x; return o; }
    boolean compareAndSet(boolean a, boolean b) { if (v != a) return false; v = b; return true; }
    public String toString() { return "" + v; }
}
class AtomicReference<T> {
    Object v;
    AtomicReference() {}
    AtomicReference(Object x) { v = x; }
    Object get() { return v; }
    void set(Object x) { v = x; }
    Object getAndSet(Object x) { Object o = v; v = x; return o; }
    boolean compareAndSet(Object a, Object b) { if (v != a) return false; v = b; return true; }
    Object updateAndGet(UnaryOperator f) { return v = f.apply(v); }
    Object getAndUpdate(UnaryOperator f) { Object o = v; v = f.apply(v); return o; }
    Object accumulateAndGet(Object x, BinaryOperator f) { return v = f.apply(v, x); }
    public String toString() { return "" + v; }
}
class AtomicIntegerArray {
    int[] v;
    AtomicIntegerArray(int n) { v = new int[n]; }
    int get(int i) { return v[i]; }
    void set(int i, int x) { v[i] = x; }
    int length() { return v.length; }
    int incrementAndGet(int i) { return ++v[i]; }
    int getAndIncrement(int i) { return v[i]++; }
    int addAndGet(int i, int x) { return v[i] += x; }
    public String toString() { return Arrays.toString(v); }
}

package java.util.concurrent;
interface Callable<T> { Object call(); }
interface Executor { void execute(Runnable r); }
class ExecutionException extends Exception {}
class TimeoutException extends Exception {}
class CancellationException extends IllegalStateException {}
class CompletionException extends RuntimeException {}
class RejectedExecutionException extends RuntimeException {}
class BrokenBarrierException extends Exception {}
enum TimeUnit {
    NANOSECONDS(1L), MICROSECONDS(1000L), MILLISECONDS(1000000L), SECONDS(1000000000L), MINUTES(60000000000L), HOURS(3600000000000L), DAYS(86400000000000L);
    final long ns;
    TimeUnit(long n) { ns = n; }
    void sleep(long n) { Thread.sleep(n * ns / 1000000); }
    long convert(long n, TimeUnit u) { return n * u.ns / ns; }
    long toMillis(long n) { return n * ns / 1000000; }
    long toSeconds(long n) { return n * ns / 1000000000; }
    long toMinutes(long n) { return n * ns / 60000000000L; }
    long toNanos(long n) { return n * ns; }
    long toMicros(long n) { return n * ns / 1000; }
    long toHours(long n) { return n * ns / 3600000000000L; }
    long toDays(long n) { return n * ns / 86400000000000L; }
}
interface ThreadFactory { Thread newThread(Runnable r); }
class Future<T> {
    Object v; Throwable e; int state; ArrayList then;                                                     // state 0: not yet, 1: has a value, 2: failed, 3: cancelled
    enum State { RUNNING, SUCCESS, FAILED, CANCELLED }
    State state() { return State.values()[state]; }
    boolean finish(int s, Object v, Throwable e) {
        ArrayList l;
        synchronized (this) { if (state != 0) return false; state = s; this.v = v; this.e = e; notifyAll(); l = then; then = null; }
        if (l != null) for (Object r : l) ((Runnable) r).run();
        return true;
    }
    void after(Runnable r) { synchronized (this) { if (state == 0) { if (then == null) then = new ArrayList(); then.add(r); return; } } r.run(); }
    synchronized void await(long ms) {
        if (ms < 0) { while (state == 0) wait(); return; }
        long end = System.nanoTime() + ms * 1000000;
        while (state == 0) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) throw new TimeoutException(); wait(left); }
    }
    Object value() { if (state == 3) throw new CancellationException(); if (state == 2) throw new ExecutionException(e instanceof CompletionException && e.getCause() != null ? e.getCause() : e); return v; }
    Object get() { await(-1); return value(); }
    Object get(long n, TimeUnit u) { await(u.toMillis(n)); return value(); }
    Object resultNow() { if (state != 1) throw new IllegalStateException(state == 0 ? "Task has not completed" : "Task completed with exception"); return v; }
    Throwable exceptionNow() { return e; }
    boolean isDone() { return state != 0; }
    boolean isCancelled() { return state == 3; }
    boolean cancel(boolean b) { return finish(3, null, new CancellationException()); }
}
interface RunnableFuture<T> extends Runnable {}
class FutureTask<T> extends Future implements RunnableFuture {
    Object c; Thread runner;
    FutureTask(Object c) { this.c = c; }
    FutureTask(Runnable r, Object v) { c = (Callable) () -> { r.run(); return v; }; }
    public void run() {
        if (state != 0) return;
        runner = Thread.currentThread();
        try { finish(1, VM.call(c), null); } catch (Throwable t) { finish(2, null, t); }
        runner = null;
    }
    boolean cancel(boolean b) { boolean r = super.cancel(b); if (r && b && runner != null) runner.interrupt(); return r; }
    public String toString() { return super.toString() + (state == 0 ? "[Not completed, task = " + c + "]" : state == 1 ? "[Completed normally]" : state == 2 ? "[Completed exceptionally: " + e + "]" : "[Cancelled]"); }
}
class ScheduledFuture<T> extends FutureTask {
    long at, every; ScheduledExecutorService ex;
    ScheduledFuture(Object c, long at, long every, ScheduledExecutorService ex) { super(c); this.at = at; this.every = every; this.ex = ex; }
    long getDelay(TimeUnit u) { return (at - System.nanoTime()) / u.ns; }
    public void run() {
        if (every == 0) { super.run(); return; }
        if (state != 0) return;
        long b = System.nanoTime();
        try { VM.call(c); } catch (Throwable t) { finish(2, null, t); return; }
        at = every > 0 ? at + every : System.nanoTime() - every;
        if (state == 0) ex.add(this);
    }
}
class CompletionStage<T> extends Future {}
class CompletableFuture<T> extends CompletionStage {
    static Throwable wrap(Throwable t) { return t instanceof CompletionException ? t : new CompletionException(t); }
    void from(Supplier s) { try { finish(1, s.get(), null); } catch (Throwable t) { finish(2, null, wrap(t)); } }
    static CompletableFuture supplyAsync(Supplier s) { return supplyAsync(s, ForkJoinPool.common); }
    static CompletableFuture supplyAsync(Supplier s, Executor ex) { CompletableFuture f = new CompletableFuture(); ex.execute(() -> f.from(s)); return f; }
    static CompletableFuture runAsync(Runnable r) { return runAsync(r, ForkJoinPool.common); }
    static CompletableFuture runAsync(Runnable r, Executor ex) { return supplyAsync(() -> { r.run(); return null; }, ex); }
    static CompletableFuture completedFuture(Object v) { CompletableFuture f = new CompletableFuture(); f.finish(1, v, null); return f; }
    static CompletableFuture failedFuture(Throwable t) { CompletableFuture f = new CompletableFuture(); f.finish(2, null, t); return f; }
    static CompletableFuture allOf(CompletableFuture... all) {
        CompletableFuture f = new CompletableFuture();
        int[] left = { all.length };
        if (all.length == 0) f.finish(1, null, null);
        for (CompletableFuture x : all) x.after(() -> { if (--left[0] == 0) { for (CompletableFuture y : all) if (y.e != null) { f.finish(2, null, wrap(y.e)); return; } f.finish(1, null, null); } });
        return f;
    }
    static CompletableFuture anyOf(CompletableFuture... all) { CompletableFuture f = new CompletableFuture(); for (CompletableFuture x : all) x.after(() -> f.finish(x.state, x.v, x.e)); return f; }
    static Executor delayedExecutor(long n, TimeUnit u) { return r -> { Thread t = new Thread(() -> { u.sleep(n); r.run(); }, "CompletableFutureDelayScheduler"); t.setDaemon(true); t.start(); }; }
    boolean complete(Object x) { return finish(1, x, null); }
    boolean completeExceptionally(Throwable t) { return finish(2, null, t); }
    boolean isCompletedExceptionally() { return state > 1; }
    CompletableFuture orTimeout(long n, TimeUnit u) { delayedExecutor(n, u).execute(() -> finish(2, null, new TimeoutException())); return this; }
    CompletableFuture completeOnTimeout(Object x, long n, TimeUnit u) { delayedExecutor(n, u).execute(() -> finish(1, x, null)); return this; }
    private CompletableFuture next(Executor ex, boolean bad, Supplier s) {                                   // bad: also after an error
        CompletableFuture f = new CompletableFuture();
        after(() -> { if (e != null && !bad) f.finish(2, null, wrap(e)); else if (ex == null) f.from(s); else ex.execute(() -> f.from(s)); });
        return f;
    }
    private CompletableFuture both(CompletableFuture o, Supplier s) { return allOf(this, o).next(null, false, s); }
    CompletableFuture thenApply(Function f) { return next(null, false, () -> f.apply(v)); }
    CompletableFuture thenApplyAsync(Function f) { return next(ForkJoinPool.common, false, () -> f.apply(v)); }
    CompletableFuture thenApplyAsync(Function f, Executor ex) { return next(ex, false, () -> f.apply(v)); }
    CompletableFuture thenAccept(Consumer f) { return next(null, false, () -> { f.accept(v); return null; }); }
    CompletableFuture thenAcceptAsync(Consumer f) { return next(ForkJoinPool.common, false, () -> { f.accept(v); return null; }); }
    CompletableFuture thenRun(Runnable r) { return next(null, false, () -> { r.run(); return null; }); }
    CompletableFuture thenRunAsync(Runnable r) { return next(ForkJoinPool.common, false, () -> { r.run(); return null; }); }
    CompletableFuture thenCompose(Function f) {
        CompletableFuture r = new CompletableFuture();
        after(() -> { if (e != null) r.finish(2, null, wrap(e)); else try { CompletableFuture x = (CompletableFuture) f.apply(v); x.after(() -> r.finish(x.state, x.v, x.e == null ? null : wrap(x.e))); } catch (Throwable t) { r.finish(2, null, wrap(t)); } });
        return r;
    }
    CompletableFuture thenComposeAsync(Function f) { return thenCompose(f); }
    CompletableFuture thenCombine(CompletableFuture o, BiFunction f) { return both(o, () -> f.apply(v, o.v)); }
    CompletableFuture thenCombineAsync(CompletableFuture o, BiFunction f) { return thenCombine(o, f); }
    CompletableFuture thenAcceptBoth(CompletableFuture o, BiConsumer f) { return both(o, () -> { f.accept(v, o.v); return null; }); }
    CompletableFuture runAfterBoth(CompletableFuture o, Runnable r) { return both(o, () -> { r.run(); return null; }); }
    CompletableFuture applyToEither(CompletableFuture o, Function f) { return anyOf(this, o).thenApply(f); }
    CompletableFuture acceptEither(CompletableFuture o, Consumer f) { return anyOf(this, o).thenAccept(f); }
    CompletableFuture exceptionally(Function f) { return next(null, true, () -> e == null ? v : f.apply(e)); }
    CompletableFuture handle(BiFunction f) { return next(null, true, () -> f.apply(v, e)); }
    CompletableFuture handleAsync(BiFunction f) { return next(ForkJoinPool.common, true, () -> f.apply(v, e)); }
    CompletableFuture whenComplete(BiConsumer f) {
        CompletableFuture r = new CompletableFuture();
        after(() -> { try { f.accept(v, e); } catch (Throwable t) { if (e == null) { r.finish(2, null, wrap(t)); return; } } r.finish(state, v, e == null ? null : wrap(e)); });
        return r;
    }
    CompletableFuture whenCompleteAsync(BiConsumer f) { return whenComplete(f); }
    Object join() { await(-1); if (state == 3) throw new CancellationException(); if (state == 2) throw e instanceof CompletionException ? e : new CompletionException(e); return v; }
    Object getNow(Object d) { return state == 0 ? d : join(); }
}
class AbstractExecutorService implements Executor, AutoCloseable {
    boolean down;
    public void execute(Runnable r) { r.run(); }
    FutureTask task(Object c) { if (c == null) throw new NullPointerException(); return new FutureTask(c); }
    Future submit(Object c) { FutureTask f = task(c); execute(f); return f; }
    Future submit(Runnable r, Object v) { FutureTask f = new FutureTask(r, v); execute(f); return f; }
    List invokeAll(Object tasks) { List l = new ArrayList(); for (Object t : tasks) l.add(submit(t)); for (Object f : l) ((Future) f).await(-1); return l; }
    Object invokeAny(Object tasks) { ExecutionException x = null; for (Object f : invokeAll(tasks)) try { return ((Future) f).get(); } catch (ExecutionException e) { x = e; } throw x; }
    void shutdown() { down = true; }
    List shutdownNow() { shutdown(); return new ArrayList(); }
    public void close() { shutdown(); awaitTermination(1000000, TimeUnit.DAYS); }
    boolean isShutdown() { return down; }
    boolean isTerminated() { return down; }
    boolean awaitTermination(long n, TimeUnit u) { return true; }
}
class ExecutorService extends AbstractExecutorService {
    int size, live, idle, turn, done, busy; boolean day; String title; LinkedList queue = new LinkedList(); ThreadFactory make; static int pools; ArrayList workers = new ArrayList();
    ExecutorService(int size, ThreadFactory make) { this.size = size; this.make = make; title = "pool-" + (make == null ? ++pools : 0) + "-thread-"; }
    ExecutorService() {}
    class Worker implements Runnable {
        ExecutorService ex; Runnable first;
        Worker(ExecutorService ex, Runnable r) { this.ex = ex; first = r; }
        public void run() {
            Runnable r = first;
            first = null;
            while (r != null || (r = ex.next()) != null) {
                ex.busy++;
                try { r.run(); } catch (Throwable t) { VM.threadDied(Thread.currentThread().getName(), t); }
                r = null; ex.busy--; ex.done++;
                Thread.interrupted();
                VM.yield();
            }
            synchronized (ex) { ex.live--; ex.workers.remove(Thread.currentThread()); ex.notifyAll(); }
        }
    }
    synchronized Runnable next() {
        while (queue.isEmpty()) {
            if (down) return null;
            idle++;
            VM.daemon(true);                                                                                 // nobody waits for a worker without work
            try { wait(); } catch (InterruptedException e) {} finally { VM.daemon(day); idle--; }
        }
        return (Runnable) queue.removeFirst();
    }
    void hire(Runnable r) {
        Runnable w = new Worker(this, r);
        Thread t = make != null ? make.newThread(w) : new Thread(w, title + ++turn);
        live++; if (day) t.setDaemon(true);
        workers.add(t); t.start();
    }
    public synchronized void execute(Runnable r) {
        if (r == null) throw new NullPointerException();
        if (down) throw new RejectedExecutionException("Task " + r + " rejected from " + this);
        if (live < size && (size != Integer.MAX_VALUE || idle <= queue.size())) hire(r); else { queue.add(r); notify(); }
    }
    synchronized void shutdown() { down = true; notifyAll(); }
    List shutdownNow() { List l = new ArrayList(queue); queue.clear(); shutdown(); for (Object t : new ArrayList(workers)) ((Thread) t).interrupt(); return l; }
    boolean isTerminated() { return down && live == 0; }
    synchronized boolean awaitTermination(long n, TimeUnit u) {
        long end = System.nanoTime() + (n > 9000000000L / u.ns * 1000000000L ? 9000000000000000000L - System.nanoTime() : n * u.ns);
        while (!(down && live == 0)) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return false; wait(left); }
        return true;
    }
    int getPoolSize() { return live; }
    int getActiveCount() { return busy; }
    int getCorePoolSize() { return size; }
    long getCompletedTaskCount() { return done; }
    LinkedList getQueue() { return queue; }
    public String toString() { return "java.util.concurrent.ThreadPoolExecutor@" + Integer.toHexString(System.identityHashCode(this)) + "[" + (down ? live == 0 ? "Terminated" : "Shutting down" : "Running") + ", pool size = " + live + ", active threads = " + busy + ", queued tasks = " + queue.size() + ", completed tasks = " + done + "]"; }
}
class ThreadPoolExecutor extends ExecutorService {
    ThreadPoolExecutor(int core, int max, long keep, TimeUnit u, Object q) { super(core == 0 ? max : core, null); }
    ThreadPoolExecutor(int core, int max, long keep, TimeUnit u, Object q, Object x) { super(core == 0 ? max : core, x instanceof ThreadFactory f ? f : null); }
}
class VirtualExecutor extends ExecutorService {
    ThreadFactory f;
    VirtualExecutor(ThreadFactory f) { size = Integer.MAX_VALUE; this.f = f; }
    public synchronized void execute(Runnable r) {
        if (down) throw new RejectedExecutionException();
        live++;
        VirtualExecutor ex = this;
        f.newThread(() -> { try { r.run(); } catch (Throwable t) { VM.threadDied("", t); } synchronized (ex) { ex.live--; ex.notifyAll(); } }).start();
    }
}
class ScheduledExecutorService extends ExecutorService {
    ScheduledExecutorService(int n, ThreadFactory make) { super(n, make); }
    synchronized void add(ScheduledFuture f) {
        if (f.every != 0 && down) { f.cancel(false); return; }
        int i = 0;
        while (i < queue.size() && ((ScheduledFuture) queue.get(i)).at <= f.at) i++;
        queue.add(i, f);
        if (live < size) hire(null); else notify();
    }
    synchronized Runnable next() {
        for (;;) {
            if (queue.isEmpty()) {
                if (down) return null;
                idle++;
                VM.daemon(true);
                try { wait(); } catch (InterruptedException e) {} finally { VM.daemon(day); idle--; }
            } else {
                long left = ((ScheduledFuture) queue.get(0)).at - System.nanoTime();
                if (left <= 0) return (Runnable) queue.removeFirst();
                try { wait((left + 999999) / 1000000); } catch (InterruptedException e) {}
            }
        }
    }
    private ScheduledFuture plan(Object c, long n, long every, TimeUnit u) {
        if (down) throw new RejectedExecutionException();
        ScheduledFuture f = new ScheduledFuture(c, System.nanoTime() + Math.max(n, 0) * u.ns, every * u.ns, this);
        add(f);
        return f;
    }
    public void execute(Runnable r) { plan(r, 0, 0, TimeUnit.SECONDS); }
    Future submit(Object c) { return plan(c, 0, 0, TimeUnit.SECONDS); }
    ScheduledFuture schedule(Object c, long n, TimeUnit u) { return plan(c, n, 0, u); }
    ScheduledFuture scheduleAtFixedRate(Runnable r, long n, long every, TimeUnit u) { return plan(r, n, every, u); }
    ScheduledFuture scheduleWithFixedDelay(Runnable r, long n, long every, TimeUnit u) { return plan(r, n, -every, u); }
    synchronized void shutdown() { down = true; queue.removeIf(f -> ((ScheduledFuture) f).every != 0); notifyAll(); }
}
class ScheduledThreadPoolExecutor extends ScheduledExecutorService { ScheduledThreadPoolExecutor(int n) { super(n, null); } }
class Executors {
    static ExecutorService newFixedThreadPool(int n) { if (n <= 0) throw new IllegalArgumentException(); return new ExecutorService(n, null); }
    static ExecutorService newFixedThreadPool(int n, ThreadFactory f) { return new ExecutorService(n, f); }
    static ExecutorService newCachedThreadPool() { return new ExecutorService(Integer.MAX_VALUE, null); }
    static ExecutorService newCachedThreadPool(ThreadFactory f) { return new ExecutorService(Integer.MAX_VALUE, f); }
    static ExecutorService newSingleThreadExecutor() { return new ExecutorService(1, null); }
    static ExecutorService newSingleThreadExecutor(ThreadFactory f) { return new ExecutorService(1, f); }
    static ExecutorService newWorkStealingPool() { return new ForkJoinPool(); }
    static ExecutorService newWorkStealingPool(int n) { return new ForkJoinPool(n); }
    static ExecutorService newVirtualThreadPerTaskExecutor() { return new VirtualExecutor(Thread.ofVirtual().factory()); }
    static ExecutorService newThreadPerTaskExecutor(ThreadFactory f) { return new VirtualExecutor(f); }
    static ScheduledExecutorService newScheduledThreadPool(int n) { return new ScheduledExecutorService(Math.max(n, 1), null); }
    static ScheduledExecutorService newScheduledThreadPool(int n, ThreadFactory f) { return new ScheduledExecutorService(Math.max(n, 1), f); }
    static ScheduledExecutorService newSingleThreadScheduledExecutor() { return new ScheduledExecutorService(1, null); }
    static ThreadFactory defaultThreadFactory() { return r -> new Thread(r); }
    static Callable callable(Runnable r, Object v) { return () -> { r.run(); return v; }; }
}
class ForkJoinPool extends ExecutorService {
    static ForkJoinPool common = new ForkJoinPool("ForkJoinPool.commonPool-worker-"); static int made;
    ForkJoinPool() { this(Runtime.getRuntime().availableProcessors()); }
    ForkJoinPool(int n) { size = n; day = true; title = "ForkJoinPool-" + ++made + "-worker-"; }
    ForkJoinPool(String t) { size = Math.max(Runtime.getRuntime().availableProcessors() - 1, 1); day = true; title = t; }
    static ForkJoinPool commonPool() { return common; }
    static int getCommonPoolParallelism() { return common.size; }
    int getParallelism() { return size; }
    Object invoke(ForkJoinTask t) { return t.invoke(); }
    Future submit(Object c) { if (c instanceof ForkJoinTask t) { execute(() -> t.invoke()); return t; } return super.submit(c); }
}
abstract class ForkJoinTask<T> extends Future {
    abstract Object go();
    Object invoke() { if (state == 0) try { finish(1, go(), null); } catch (Throwable t) { finish(2, null, t); } if (e != null) throw e; return v; }
    ForkJoinTask fork() { return this; }
    Object join() { return invoke(); }
    Object get() { try { return invoke(); } catch (Throwable t) { throw new ExecutionException(t); } }
    static void invokeAll(ForkJoinTask a, ForkJoinTask b) { a.invoke(); b.invoke(); }
    static Object invokeAll(Object l) { for (Object t : l) ((ForkJoinTask) t).invoke(); return l; }
    static void invokeAll(ForkJoinTask... l) { for (ForkJoinTask t : l) t.invoke(); }
}
abstract class RecursiveTask<T> extends ForkJoinTask { protected abstract Object compute(); Object go() { return compute(); } }
abstract class RecursiveAction extends ForkJoinTask { protected abstract void compute(); Object go() { compute(); return null; } }
class ExecutorCompletionService<T> {
    Executor ex; LinkedBlockingQueue q = new LinkedBlockingQueue();
    ExecutorCompletionService(Executor ex) { this.ex = ex; }
    Future submit(Object c) { FutureTask f = new FutureTask(c); f.after(() -> q.add(f)); ex.execute(f); return f; }
    Future take() { return (Future) q.take(); }
    Future poll() { return (Future) q.poll(); }
}
interface BlockingQueue<E> {}
interface BlockingDeque<E> extends BlockingQueue {}
interface TransferQueue<E> extends BlockingQueue {}
class LinkedBlockingDeque<E> extends LinkedList implements BlockingDeque {
    int cap = Integer.MAX_VALUE;
    LinkedBlockingDeque() {}
    LinkedBlockingDeque(int n) { if (n <= 0) throw new IllegalArgumentException(); cap = n; }
    private synchronized boolean give(Object x, long ms, boolean front) {                                 // ms < 0: waits for a place
        if (x == null) throw new NullPointerException();
        long end = System.nanoTime() + ms * 1000000;
        while (super.size() >= cap) { if (ms < 0) { wait(); continue; } long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return false; wait(left); }
        if (front) super.addFirst(x); else super.addLast(x);
        notifyAll();
        return true;
    }
    private synchronized Object grab(long ms, boolean last) {
        long end = System.nanoTime() + ms * 1000000;
        while (super.isEmpty()) { if (ms < 0) { wait(); continue; } long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return null; wait(left); }
        Object x = last ? super.pollLast() : super.pollFirst();
        notifyAll();
        return x;
    }
    void put(Object x) { give(x, -1, false); }
    void putFirst(Object x) { give(x, -1, true); }
    void putLast(Object x) { give(x, -1, false); }
    boolean offer(Object x) { return give(x, 0, false); }
    boolean offer(Object x, long n, TimeUnit u) { return give(x, u.toMillis(n), false); }
    boolean offerFirst(Object x) { return give(x, 0, true); }
    boolean offerLast(Object x) { return give(x, 0, false); }
    boolean add(Object x) { if (!give(x, 0, false)) throw new IllegalStateException(this instanceof LinkedBlockingDeque && !(this instanceof LinkedBlockingQueue) ? "Deque full" : "Queue full"); return true; }
    Object take() { return grab(-1, false); }
    Object takeFirst() { return grab(-1, false); }
    Object takeLast() { return grab(-1, true); }
    Object poll() { return grab(0, false); }
    Object pollFirst() { return grab(0, false); }
    Object pollLast() { return grab(0, true); }
    Object poll(long n, TimeUnit u) { return grab(u.toMillis(n), false); }
    int remainingCapacity() { return cap - super.size(); }
    synchronized int drainTo(Object c) { return drainTo(c, Integer.MAX_VALUE); }
    synchronized int drainTo(Object c, int max) { int n = 0; while (n < max && !super.isEmpty()) { c.add(super.pollFirst()); n++; } notifyAll(); return n; }
}
class LinkedBlockingQueue<E> extends LinkedBlockingDeque { LinkedBlockingQueue() {} LinkedBlockingQueue(int n) { super(n); } }
class ArrayBlockingQueue<E> extends LinkedBlockingQueue { ArrayBlockingQueue(int n) { super(n); } ArrayBlockingQueue(int n, boolean fair) { super(n); } }
class LinkedTransferQueue<E> extends LinkedBlockingQueue implements TransferQueue {}
class SynchronousQueue<E> extends LinkedBlockingQueue {
    int takers;
    SynchronousQueue() { super(1); }
    void put(Object x) { super.put(x); synchronized (this) { while (contains(x)) wait(); } }
}
class PriorityBlockingQueue<E> extends PriorityQueue implements BlockingQueue {
    PriorityBlockingQueue() {}
    PriorityBlockingQueue(int n) {}
    PriorityBlockingQueue(int n, Comparator c) { super(n, c); }
    synchronized boolean add(Object x) { super.add(x); notify(); return true; }
    boolean offer(Object x) { return add(x); }
    void put(Object x) { add(x); }
    synchronized Object take() { while (super.isEmpty()) wait(); return super.poll(); }
    synchronized Object poll(long n, TimeUnit u) { long end = System.nanoTime() + n * u.ns; while (super.isEmpty()) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return null; wait(left); } return super.poll(); }
}
class CountDownLatch {
    long n;
    CountDownLatch(int n) { if (n < 0) throw new IllegalArgumentException("count < 0"); this.n = n; }
    synchronized void countDown() { if (n > 0 && --n == 0) notifyAll(); }
    synchronized void await() { while (n > 0) wait(); }
    synchronized boolean await(long t, TimeUnit u) { long end = System.nanoTime() + t * u.ns; while (n > 0) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return false; wait(left); } return true; }
    long getCount() { return n; }
}
class CyclicBarrier {
    int size, left, round; Runnable r; boolean broken;
    CyclicBarrier(int n) { this(n, null); }
    CyclicBarrier(int n, Runnable r) { size = left = n; this.r = r; }
    synchronized int await() {
        if (broken) throw new BrokenBarrierException();
        int me = --left, now = round;
        if (me == 0) { if (r != null) r.run(); round++; left = size; notifyAll(); return 0; }
        while (round == now && !broken) wait();
        if (broken) throw new BrokenBarrierException();
        return me;
    }
    int await(long t, TimeUnit u) { return await(); }
    synchronized void reset() { if (left < size) broken = true; notifyAll(); left = size; }
    int getParties() { return size; }
    int getNumberWaiting() { return size - left; }
    boolean isBroken() { return broken; }
}
class Semaphore {
    int n;
    Semaphore(int n) { this.n = n; }
    Semaphore(int n, boolean f) { this.n = n; }
    void acquire() { acquire(1); }
    synchronized void acquire(int k) { while (n < k) wait(); n -= k; }
    void acquireUninterruptibly() { acquire(1); }
    boolean tryAcquire() { return tryAcquire(1); }
    synchronized boolean tryAcquire(int k) { if (n < k) return false; n -= k; return true; }
    boolean tryAcquire(long t, TimeUnit u) { return tryAcquire(1, t, u); }
    synchronized boolean tryAcquire(int k, long t, TimeUnit u) { long end = System.nanoTime() + t * u.ns; while (n < k) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return false; wait(left); } n -= k; return true; }
    void release() { release(1); }
    synchronized void release(int k) { n += k; notifyAll(); }
    int availablePermits() { return n; }
    int drainPermits() { int k = n; n = 0; return k; }
}
class Exchanger<T> {
    Object v; boolean have, taken;
    synchronized Object exchange(Object x) {
        while (taken) wait();
        if (have) { Object r = v; v = x; have = false; taken = true; notifyAll(); return r; }
        v = x; have = true;
        while (!taken) wait();
        taken = false; notifyAll();
        return v;
    }
}
class Phaser {
    int size, left, phase;
    Phaser() {} Phaser(int n) { size = left = n; }
    synchronized int register() { size++; left++; return phase; }
    synchronized int arriveAndDeregister() { size--; return arrive(); }
    synchronized int arrive() { int p = phase; if (--left <= 0) { phase++; left = size; notifyAll(); } return p; }
    synchronized int arriveAndAwaitAdvance() { int p = arrive(); while (phase == p) wait(); return phase; }
    synchronized int awaitAdvance(int p) { while (phase == p) wait(); return phase; }
    int getPhase() { return phase; }
    int getRegisteredParties() { return size; }
    boolean isTerminated() { return size == 0; }
}
package java.util.concurrent.locks;
interface Lock { void lock(); void unlock(); boolean tryLock(); Condition newCondition(); }
interface ReadWriteLock { Lock readLock(); Lock writeLock(); }
class ReentrantLock implements Lock {
    Thread owner; int n, waiting;
    ReentrantLock() {}
    ReentrantLock(boolean fair) {}
    void take(int k) { Thread me = Thread.currentThread(); synchronized (this) { waiting++; while (owner != null && owner != me) VM.wait(this, 0); waiting--; owner = me; n += k; } }
    public void lock() { take(1); }
    void lockInterruptibly() { Thread me = Thread.currentThread(); synchronized (this) { while (owner != null && owner != me) wait(); owner = me; n++; } }
    void own() { if (owner != Thread.currentThread()) throw new IllegalMonitorStateException(); }
    public void unlock() { own(); synchronized (this) { if (--n == 0) { owner = null; notify(); } } }
    int drop() { synchronized (this) { int k = n; n = 0; owner = null; notify(); return k; } }
    public boolean tryLock() { if (owner != null && owner != Thread.currentThread()) return false; take(1); return true; }
    boolean tryLock(long t, TimeUnit u) {
        Thread me = Thread.currentThread();
        long end = System.nanoTime() + t * u.ns;
        synchronized (this) { while (owner != null && owner != me) { long left = (end - System.nanoTime() + 999999) / 1000000; if (left <= 0) return false; wait(left); } owner = me; n++; return true; }
    }
    boolean isLocked() { return owner != null; }
    boolean isHeldByCurrentThread() { return owner == Thread.currentThread(); }
    int getHoldCount() { return isHeldByCurrentThread() ? n : 0; }
    boolean hasQueuedThreads() { return waiting > 0; }
    int getQueueLength() { return waiting; }
    boolean isFair() { return false; }
    public Condition newCondition() { return new Condition(this); }
    public String toString() { return super.toString() + (owner == null ? "[Unlocked]" : "[Locked by thread " + owner.getName() + "]"); }
}
class Condition {
    ReentrantLock l;
    Condition(ReentrantLock l) { this.l = l; }
    void await() { await(0, TimeUnit.MILLISECONDS); }
    boolean await(long t, TimeUnit u) {
        l.own();
        long end = t == 0 ? Long.MAX_VALUE : System.nanoTime() + t * u.ns;
        int k = 0;
        try { synchronized (this) { k = l.drop(); wait(u.toMillis(t)); } } finally { l.take(k); }
        return System.nanoTime() < end;
    }
    long awaitNanos(long n) { long end = System.nanoTime() + n; await(Math.max(n / 1000000, 1), TimeUnit.MILLISECONDS); return end - System.nanoTime(); }
    void awaitUninterruptibly() { await(); }
    void signal() { l.own(); synchronized (this) { notify(); } }
    void signalAll() { l.own(); synchronized (this) { notifyAll(); } }
}
class ReadLock extends ReentrantLock {
    ReentrantReadWriteLock p; int readers;
    ReadLock(ReentrantReadWriteLock p) { this.p = p; }
    public void lock() { synchronized (p) { while (p.w.owner != null && p.w.owner != Thread.currentThread()) p.wait(); readers++; } }
    public void unlock() { synchronized (p) { if (readers == 0) throw new IllegalMonitorStateException("attempt to unlock read lock, not locked by current thread"); readers--; p.notifyAll(); } }
    public boolean tryLock() { if (p.w.owner != null && p.w.owner != Thread.currentThread()) return false; readers++; return true; }
}
class WriteLock extends ReentrantLock {
    ReentrantReadWriteLock p;
    WriteLock(ReentrantReadWriteLock p) { this.p = p; }
    public void lock() { Thread me = Thread.currentThread(); synchronized (p) { while (p.r.readers > 0 || owner != null && owner != me) p.wait(); owner = me; n++; } }
    public void unlock() { own(); synchronized (p) { if (--n == 0) { owner = null; p.notifyAll(); } } }
    public boolean tryLock() { if (p.r.readers > 0 || owner != null && owner != Thread.currentThread()) return false; owner = Thread.currentThread(); n++; return true; }
}
class ReentrantReadWriteLock implements ReadWriteLock {
    ReadLock r = new ReadLock(this); WriteLock w = new WriteLock(this);
    ReentrantReadWriteLock() {}
    ReentrantReadWriteLock(boolean fair) {}
    public ReadLock readLock() { return r; }
    public WriteLock writeLock() { return w; }
    int getReadLockCount() { return r.readers; }
    boolean isWriteLocked() { return w.owner != null; }
}
class StampedLock {
    ReentrantReadWriteLock l = new ReentrantReadWriteLock(); long stamp = 256;
    long writeLock() { l.w.lock(); return ++stamp; }
    long readLock() { l.r.lock(); return stamp; }
    void unlockWrite(long s) { l.w.unlock(); stamp++; }
    void unlockRead(long s) { l.r.unlock(); }
    void unlock(long s) { if (l.w.owner != null) unlockWrite(s); else unlockRead(s); }
    long tryOptimisticRead() { return l.w.owner == null ? stamp : 0; }
    boolean validate(long s) { return s != 0 && s == stamp && l.w.owner == null; }
}

package java.util;
abstract class TimerTask implements Runnable { boolean off; long at, every; public abstract void run(); boolean cancel() { boolean b = !off; off = true; return b; } }
class Timer {
    ScheduledExecutorService ex; static int made;
    Timer() { this("Timer-" + made++); }
    Timer(boolean daemon) { this("Timer-" + made++, daemon); }
    Timer(String name) { this(name, false); }
    Timer(String name, boolean daemon) { ex = new ScheduledExecutorService(1, r -> new Thread(r, name)); ex.day = daemon; }
    void schedule(TimerTask t, long ms) { ex.schedule((Runnable) () -> { if (!t.off) t.run(); }, ms, TimeUnit.MILLISECONDS); }
    void schedule(TimerTask t, long ms, long every) { ScheduledFuture[] f = new ScheduledFuture[1]; f[0] = ex.scheduleAtFixedRate(() -> { if (t.off) f[0].cancel(false); else t.run(); }, ms, every, TimeUnit.MILLISECONDS); }
    void scheduleAtFixedRate(TimerTask t, long ms, long every) { schedule(t, ms, every); }
    void cancel() { ex.queue.clear(); ex.shutdown(); }
    int purge() { return 0; }
}

package java.time;
class DateTimeException extends RuntimeException {}
package java.time.format;
class DateTimeParseException extends DateTimeException {
    String text; int at;
    DateTimeParseException(String m, Object t, int at) { super(m); text = "" + t; this.at = at; }
    String getParsedString() { return text; }
    int getErrorIndex() { return at; }
}
package java.time.temporal;
class UnsupportedTemporalTypeException extends DateTimeException {}
package java.time.zone;
class ZoneRulesException extends DateTimeException {}
package java.time;
interface TemporalAdjuster { Object adjustInto(Object t); }
interface TemporalAmount {}
interface TemporalUnit {}
interface TemporalField {}
abstract class Temporal implements Comparable {                                                               // what all dates and times can do
    LocalDate date() { return null; }
    LocalTime time() { return null; }
    abstract Object move(LocalDate d, LocalTime t);
    String format(DateTimeFormatter f) { return f.format(this); }
    int get(ChronoField f) { return (int) f.of(this); }
    long getLong(ChronoField f) { return f.of(this); }
    boolean isSupported(Object f) { return f instanceof ChronoUnit u ? u.kind == 0 ? time() != null : date() != null : ((ChronoField) f).fits(this); }
    Object with(Object a) { return a instanceof LocalDate d ? move(d, time()) : a instanceof LocalTime t ? move(date(), t) : ((TemporalAdjuster) a).adjustInto(this); }
    Object with(ChronoField f, long v) { return f.set(this, v); }
    Object plus(long n, ChronoUnit u) { return u.add(this, n); }
    Object minus(long n, ChronoUnit u) { return u.add(this, -n); }
    Object plus(Object a) { return a instanceof Period p ? move(date().plusMonths(p.toTotalMonths()).plusDays(p.days), time()) : add((Duration) a, 1); }
    Object minus(Object a) { return a instanceof Period p ? move(date().plusMonths(-p.toTotalMonths()).plusDays(-p.days), time()) : add((Duration) a, -1); }
    private Object add(Duration d, int sign) { if (time() == null) throw ChronoUnit.SECONDS.no(); return ChronoUnit.NANOS.add(this, sign * d.ns); }
    long until(Object o, ChronoUnit u) { return u.between(this, o); }
    Object truncatedTo(ChronoUnit u) { return move(date(), LocalTime.ofNanoOfDay(u.kind == 1 ? 0 : time().ns / u.ns * u.ns)); }
}
class Duration implements Comparable, TemporalAmount {
    long ns;
    static Duration of(long n) { Duration d = new Duration(); d.ns = n; return d; }
    static Duration of(long n, ChronoUnit u) { return of(n * u.size()); }
    static Duration ofNanos(long n) { return of(n); }
    static Duration ofMillis(long n) { return of(n * 1000000); }
    static Duration ofSeconds(long n) { return of(n * 1000000000); }
    static Duration ofSeconds(long n, long f) { return of(n * 1000000000 + f); }
    static Duration ofMinutes(long n) { return ofSeconds(n * 60); }
    static Duration ofHours(long n) { return ofSeconds(n * 3600); }
    static Duration ofDays(long n) { return ofSeconds(n * 86400); }
    static Duration between(Object a, Object b) { return of(ChronoUnit.nanos(b) - ChronoUnit.nanos(a)); }
    static Duration parse(Object s) {
        Matcher m = Pattern.compile("([-+]?)P(?:([-+]?\\d+)D)?(T(?:([-+]?\\d+)H)?(?:([-+]?\\d+)M)?(?:([-+]?\\d+)(?:[.,](\\d{0,9}))?S)?)?", Pattern.CASE_INSENSITIVE).matcher("" + s);
        if (!m.matches() || "T".equals(m.group(3))) throw new DateTimeParseException("Text cannot be parsed to a Duration", s, 0);
        long r = 0; String f = m.group(7);
        if (m.group(2) != null) r += Long.parseLong(m.group(2)) * 86400;
        if (m.group(4) != null) r += Long.parseLong(m.group(4)) * 3600;
        if (m.group(5) != null) r += Long.parseLong(m.group(5)) * 60;
        if (m.group(6) != null) r += Long.parseLong(m.group(6));
        r *= 1000000000;
        if (f != null && !f.isEmpty()) { long x = Long.parseLong((f + "000000000").substring(0, 9)); r += m.group(6).startsWith("-") ? -x : x; }
        return of(m.group(1).equals("-") ? -r : r);
    }
    static Duration ZERO = of(0);
    long toNanos() { return ns; }
    long toMillis() { return Math.floorDiv(ns, 1000000L); }
    long toSeconds() { return Math.floorDiv(ns, 1000000000L); }
    long getSeconds() { return toSeconds(); }
    int getNano() { return (int) Math.floorMod(ns, 1000000000L); }
    long toMinutes() { return toSeconds() / 60; }
    long toHours() { return toSeconds() / 3600; }
    long toDays() { return toSeconds() / 86400; }
    long toDaysPart() { return toDays(); }
    int toHoursPart() { return (int) (toHours() % 24); }
    int toMinutesPart() { return (int) (toMinutes() % 60); }
    int toSecondsPart() { return (int) (toSeconds() % 60); }
    int toMillisPart() { return getNano() / 1000000; }
    int toNanosPart() { return getNano(); }
    Duration plus(Duration d) { return of(ns + d.ns); }
    Duration plus(long n, ChronoUnit u) { return of(ns + n * u.size()); }
    Duration minus(Duration d) { return of(ns - d.ns); }
    Duration multipliedBy(long n) { return of(ns * n); }
    Duration dividedBy(long n) { return of(ns / n); }
    long dividedBy(Duration d) { return ns / d.ns; }
    Duration negated() { return of(-ns); }
    Duration abs() { return of(Math.abs(ns)); }
    Duration truncatedTo(ChronoUnit u) { return of(ns / u.size() * u.size()); }
    Duration plusNanos(long n) { return of(ns + n); }
    Duration plusMillis(long n) { return of(ns + n * 1000000); }
    Duration plusSeconds(long n) { return of(ns + n * 1000000000); }
    Duration plusMinutes(long n) { return plusSeconds(n * 60); }
    Duration plusHours(long n) { return plusSeconds(n * 3600); }
    Duration plusDays(long n) { return plusSeconds(n * 86400); }
    Duration minusMillis(long n) { return plusMillis(-n); }
    Duration minusSeconds(long n) { return plusSeconds(-n); }
    Duration minusMinutes(long n) { return plusMinutes(-n); }
    Duration minusHours(long n) { return plusHours(-n); }
    boolean isZero() { return ns == 0; }
    boolean isNegative() { return ns < 0; }
    boolean isPositive() { return ns > 0; }
    public int compareTo(Object d) { return Long.compare(ns, ((Duration) d).ns); }
    public boolean equals(Object d) { return d instanceof Duration e && e.ns == ns; }
    public int hashCode() { return (int) (getSeconds() ^ getSeconds() >>> 32) + 51 * getNano(); }
    public String toString() {
        if (ns == 0) return "PT0S";
        long t = ns / 1000000000, h = t / 3600, m = t % 3600 / 60, s = t % 60, f = Math.abs(ns % 1000000000);
        StringBuilder b = new StringBuilder("PT");
        if (h != 0) b.append(h).append('H');
        if (m != 0) b.append(m).append('M');
        if (s == 0 && f == 0) return b.toString();
        if (s == 0 && ns < 0) b.append('-');
        b.append(s);
        if (f != 0) b.append(LocalTime.fraction(f));
        return b.append('S').toString();
    }
}
class Instant extends Temporal {
    long ns;
    static Instant EPOCH = ofEpochNano(0);
    static Instant now() { return ofEpochNano(VM.now()); }
    static Instant ofEpochNano(long n) { Instant i = new Instant(); i.ns = n; return i; }
    static Instant ofEpochMilli(long n) { return ofEpochNano(n * 1000000); }
    static Instant ofEpochSecond(long n) { return ofEpochNano(n * 1000000000); }
    static Instant ofEpochSecond(long n, long f) { return ofEpochNano(n * 1000000000 + f); }
    static Instant parse(Object s) { return ZonedDateTime.parse(s).toInstant(); }
    LocalDate date() { return LocalDate.ofEpochDay(Math.floorDiv(ns, 86400000000000L)); }
    LocalTime time() { return LocalTime.ofNanoOfDay(ns); }
    Object move(LocalDate d, LocalTime t) { return ofEpochNano(d.toEpochDay() * 86400000000000L + t.ns); }
    long toEpochMilli() { return Math.floorDiv(ns, 1000000L); }
    long getEpochSecond() { return Math.floorDiv(ns, 1000000000L); }
    int getNano() { return (int) Math.floorMod(ns, 1000000000L); }
    Instant plusNanos(long n) { return ofEpochNano(ns + n); }
    Instant plusMillis(long n) { return ofEpochNano(ns + n * 1000000); }
    Instant plusSeconds(long n) { return ofEpochNano(ns + n * 1000000000); }
    Instant minusMillis(long n) { return plusMillis(-n); }
    Instant minusSeconds(long n) { return plusSeconds(-n); }
    ZonedDateTime atZone(ZoneId z) { return ZonedDateTime.ofInstant(this, z); }
    OffsetDateTime atOffset(ZoneId z) { return OffsetDateTime.ofInstant(this, z); }
    boolean isBefore(Instant o) { return ns < o.ns; }
    boolean isAfter(Instant o) { return ns > o.ns; }
    public int compareTo(Object o) { return Long.compare(ns, ((Instant) o).ns); }
    public boolean equals(Object o) { return o instanceof Instant e && e.ns == ns; }
    public int hashCode() { return Long.hashCode(getEpochSecond()) + 51 * getNano(); }
    public String toString() { LocalTime t = time(); return date() + "T" + t + (t.getSecond() == 0 && t.getNano() == 0 ? ":00Z" : "Z"); }
}
enum TextStyle { FULL, FULL_STANDALONE, SHORT, SHORT_STANDALONE, NARROW, NARROW_STANDALONE }
enum FormatStyle { FULL, LONG, MEDIUM, SHORT }
enum DayOfWeek {
    MONDAY, TUESDAY, WEDNESDAY, THURSDAY, FRIDAY, SATURDAY, SUNDAY;
    int getValue() { return ordinal() + 1; }
    DayOfWeek plus(long n) { return values()[(int) Math.floorMod(ordinal() + n, 7L)]; }
    DayOfWeek minus(long n) { return plus(-n); }
    static DayOfWeek of(int n) { if (n < 1 || n > 7) throw new DateTimeException("Invalid value for DayOfWeek: " + n); return values()[n - 1]; }
    static DayOfWeek from(Object t) { return ((Temporal) t).date().getDayOfWeek(); }
    String getDisplayName(TextStyle s, Object l) { return DateTimeFormatter.name(name(), s.ordinal() < 2 ? 4 : s.ordinal() < 4 ? 3 : 5); }
}
enum Month {
    JANUARY, FEBRUARY, MARCH, APRIL, MAY, JUNE, JULY, AUGUST, SEPTEMBER, OCTOBER, NOVEMBER, DECEMBER;
    int getValue() { return ordinal() + 1; }
    static Month of(int n) { if (n < 1 || n > 12) throw new DateTimeException("Invalid value for MonthOfYear: " + n); return values()[n - 1]; }
    static Month from(Object t) { return ((Temporal) t).date().getMonth(); }
    int length(boolean leap) { return this == FEBRUARY ? leap ? 29 : 28 : this == APRIL || this == JUNE || this == SEPTEMBER || this == NOVEMBER ? 30 : 31; }
    int maxLength() { return length(true); }
    int minLength() { return length(false); }
    Month plus(long n) { return values()[(int) Math.floorMod(ordinal() + n, 12L)]; }
    Month minus(long n) { return plus(-n); }
    String getDisplayName(TextStyle s, Object l) { return DateTimeFormatter.name(name(), s.ordinal() < 2 ? 4 : s.ordinal() < 4 ? 3 : 5); }
}
class Period implements TemporalAmount {
    int years, months, days;
    static Period of(int y, int m, int d) { Period p = new Period(); p.years = y; p.months = m; p.days = d; return p; }
    static Period ofDays(int d) { return of(0, 0, d); }
    static Period ofWeeks(int d) { return of(0, 0, 7 * d); }
    static Period ofMonths(int m) { return of(0, m, 0); }
    static Period ofYears(int y) { return of(y, 0, 0); }
    static Period between(LocalDate a, LocalDate b) { return a.until(b); }
    static Period parse(Object s) {
        Matcher m = Pattern.compile("P(?:([-+]?\\d+)Y)?(?:([-+]?\\d+)M)?(?:([-+]?\\d+)W)?(?:([-+]?\\d+)D)?").matcher("" + s);
        if (!m.matches() || ("" + s).length() < 3) throw new DateTimeParseException("Text cannot be parsed to a Period", s, 0);
        int[] v = new int[5];
        for (int i = 1; i < 5; i++) if (m.group(i) != null) v[i] = Integer.parseInt(m.group(i));
        return of(v[1], v[2], v[3] * 7 + v[4]);
    }
    static Period ZERO = of(0, 0, 0);
    int getYears() { return years; }
    int getMonths() { return months; }
    int getDays() { return days; }
    long toTotalMonths() { return years * 12L + months; }
    Period plus(Period p) { return of(years + p.years, months + p.months, days + p.days); }
    Period minus(Period p) { return of(years - p.years, months - p.months, days - p.days); }
    Period plusDays(long n) { return of(years, months, (int) (days + n)); }
    Period plusMonths(long n) { return of(years, (int) (months + n), days); }
    Period plusYears(long n) { return of((int) (years + n), months, days); }
    Period multipliedBy(int n) { return of(years * n, months * n, days * n); }
    Period negated() { return multipliedBy(-1); }
    Period normalized() { long t = toTotalMonths(); return of((int) (t / 12), (int) (t % 12), days); }
    boolean isZero() { return years == 0 && months == 0 && days == 0; }
    boolean isNegative() { return years < 0 || months < 0 || days < 0; }
    public boolean equals(Object o) { return o instanceof Period p && p.years == years && p.months == months && p.days == days; }
    public int hashCode() { return years + Integer.rotateLeft(months, 8) + Integer.rotateLeft(days, 16); }
    public String toString() { return isZero() ? "P0D" : "P" + (years != 0 ? years + "Y" : "") + (months != 0 ? months + "M" : "") + (days != 0 ? days + "D" : ""); }
}
class LocalDate extends Temporal {
    int year, month, day;
    static LocalDate of(int y, Object m, int d) {
        int n = m instanceof Month x ? x.getValue() : (Integer) m;
        if (n < 1 || n > 12) throw new DateTimeException("Invalid value for MonthOfYear (valid values 1 - 12): " + n);
        if (d < 1 || d > 31) throw new DateTimeException("Invalid value for DayOfMonth (valid values 1 - 28/31): " + d);
        if (d > 28 && d > Month.of(n).length(leap(y))) throw new DateTimeException(d == 29 ? "Invalid date 'February 29' as '" + y + "' is not a leap year" : "Invalid date '" + Month.of(n) + " " + d + "'");
        return make(y, n, d);
    }
    private static LocalDate make(int y, int m, int d) { LocalDate r = new LocalDate(); r.year = y; r.month = m; r.day = d; return r; }
    static LocalDate EPOCH = make(1970, 1, 1), MIN = make(-999999999, 1, 1), MAX = make(999999999, 12, 31);
    static LocalDate ofYearDay(int y, int n) { if (n < 1 || n > (leap(y) ? 366 : 365)) throw new DateTimeException(n == 366 ? "Invalid date 'DayOfYear 366' as '" + y + "' is not a leap year" : "Invalid value for DayOfYear (valid values 1 - 365/366): " + n); return make(y, 1, 1).plusDays(n - 1); }
    static LocalDate now() { return ofEpochDay(Math.floorDiv(VM.localNanos(), 86400000000000L)); }
    static LocalDate now(Object z) { return ZonedDateTime.now(z).date; }
    static LocalDate parse(Object s) { return parse(s, DateTimeFormatter.ISO_LOCAL_DATE); }
    static LocalDate parse(Object s, DateTimeFormatter f) { return (LocalDate) f.read(s, 1); }
    static LocalDate from(Object t) { return ((Temporal) t).date(); }
    static boolean leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
    static LocalDate ofInstant(Instant i, ZoneId z) { return ZonedDateTime.ofInstant(i, z).date; }
    static LocalDate ofEpochDay(long n) {
        long z = n + 719468, era = Math.floorDiv(z, 146097L), doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        int d = (int) (doy - (153 * mp + 2) / 5 + 1), m = (int) (mp < 10 ? mp + 3 : mp - 9);
        return make((int) (yoe + era * 400 + (m <= 2 ? 1 : 0)), m, d);
    }
    long toEpochDay() {
        long y = month <= 2 ? year - 1 : year, era = Math.floorDiv(y, 400L), yoe = y - era * 400, doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
        return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    }
    LocalDate date() { return this; }
    Object move(LocalDate d, LocalTime t) { return d; }
    int getYear() { return year; }
    int getMonthValue() { return month; }
    Month getMonth() { return Month.of(month); }
    int getDayOfMonth() { return day; }
    DayOfWeek getDayOfWeek() { return DayOfWeek.values()[(int) Math.floorMod(toEpochDay() + 3, 7L)]; }
    int getDayOfYear() { return (int) (toEpochDay() - make(year, 1, 1).toEpochDay()) + 1; }
    int lengthOfMonth() { return Month.of(month).length(isLeapYear()); }
    int lengthOfYear() { return isLeapYear() ? 366 : 365; }
    boolean isLeapYear() { return leap(year); }
    LocalDate plusDays(long n) { return n == 0 ? this : ofEpochDay(toEpochDay() + n); }
    LocalDate plusWeeks(long n) { return plusDays(n * 7); }
    LocalDate plusMonths(long n) { long t = year * 12L + month - 1 + n; int y = (int) Math.floorDiv(t, 12L), m = (int) Math.floorMod(t, 12L) + 1; return make(y, m, Math.min(day, Month.of(m).length(leap(y)))); }
    LocalDate plusYears(long n) { return plusMonths(n * 12); }
    LocalDate minusDays(long n) { return plusDays(-n); }
    LocalDate minusWeeks(long n) { return plusDays(-7 * n); }
    LocalDate minusMonths(long n) { return plusMonths(-n); }
    LocalDate minusYears(long n) { return plusMonths(-12 * n); }
    LocalDate withDayOfMonth(int d) { return of(year, month, d); }
    LocalDate withDayOfYear(int d) { return ofYearDay(year, d); }
    LocalDate withMonth(int m) { of(year, m, 1); return make(year, m, Math.min(day, Month.of(m).length(leap(year)))); }
    LocalDate withYear(int y) { return make(y, month, Math.min(day, Month.of(month).length(leap(y)))); }
    Period until(LocalDate b) {
        long t = b.year * 12L + b.month - (year * 12L + month); int d = b.day - day;
        if (t > 0 && d < 0) { t--; d = (int) (b.toEpochDay() - plusMonths(t).toEpochDay()); } else if (t < 0 && d > 0) { t++; d -= b.lengthOfMonth(); }
        return Period.of((int) (t / 12), (int) (t % 12), d);
    }
    boolean isBefore(LocalDate o) { return compareTo(o) < 0; }
    boolean isAfter(LocalDate o) { return compareTo(o) > 0; }
    boolean isEqual(LocalDate o) { return compareTo(o) == 0; }
    LocalDateTime atStartOfDay() { return LocalDateTime.of(this, LocalTime.MIDNIGHT); }
    ZonedDateTime atStartOfDay(ZoneId z) { return ZonedDateTime.of(atStartOfDay(), z); }
    LocalDateTime atTime(LocalTime t) { return LocalDateTime.of(this, t); }
    LocalDateTime atTime(int h, int m) { return LocalDateTime.of(this, LocalTime.of(h, m)); }
    LocalDateTime atTime(int h, int m, int s) { return LocalDateTime.of(this, LocalTime.of(h, m, s)); }
    Object datesUntil(LocalDate b) { return LongStream.range(toEpochDay(), b.toEpochDay()).mapToObj(n -> ofEpochDay(n)); }
    public int compareTo(Object o) { LocalDate b = ((Temporal) o).date(); return year != b.year ? year - b.year : month != b.month ? month - b.month : day - b.day; }
    public boolean equals(Object o) { return o instanceof LocalDate b && compareTo(b) == 0; }
    public int hashCode() { return (year & 0xFFFFF800) ^ ((year << 11) + (month << 6) + day); }
    public String toString() { return (year > 9999 ? "+" + year : year < 0 ? String.format("-%04d", -(long) year) : String.format("%04d", year)) + String.format("-%02d-%02d", month, day); }
}
class LocalTime extends Temporal {
    long ns;
    static LocalTime ofNanoOfDay(long n) { LocalTime t = new LocalTime(); t.ns = Math.floorMod(n, 86400000000000L); return t; }
    static LocalTime ofSecondOfDay(long n) { return ofNanoOfDay(n * 1000000000); }
    static LocalTime of(int h, int m) { return of(h, m, 0, 0); }
    static LocalTime of(int h, int m, int s) { return of(h, m, s, 0); }
    static LocalTime of(int h, int m, int s, int n) {
        if (h < 0 || h > 23) throw new DateTimeException("Invalid value for HourOfDay (valid values 0 - 23): " + h);
        if (m < 0 || m > 59) throw new DateTimeException("Invalid value for MinuteOfHour (valid values 0 - 59): " + m);
        if (s < 0 || s > 59) throw new DateTimeException("Invalid value for SecondOfMinute (valid values 0 - 59): " + s);
        return ofNanoOfDay((h * 3600L + m * 60 + s) * 1000000000 + n);
    }
    static LocalTime now() { return ofNanoOfDay(VM.localNanos()); }
    static LocalTime now(Object z) { return ZonedDateTime.now(z).time; }
    static LocalTime parse(Object s) { return parse(s, DateTimeFormatter.ISO_LOCAL_TIME); }
    static LocalTime parse(Object s, DateTimeFormatter f) { return (LocalTime) f.read(s, 2); }
    static LocalTime from(Object t) { return ((Temporal) t).time(); }
    static LocalTime MIDNIGHT = of(0, 0), MIN = MIDNIGHT, NOON = of(12, 0), MAX = ofNanoOfDay(-1);
    LocalTime time() { return this; }
    Object move(LocalDate d, LocalTime t) { return t; }
    int getHour() { return (int) (ns / 3600000000000L); }
    int getMinute() { return (int) (ns / 60000000000L % 60); }
    int getSecond() { return (int) (ns / 1000000000 % 60); }
    int getNano() { return (int) (ns % 1000000000); }
    int toSecondOfDay() { return (int) (ns / 1000000000); }
    long toNanoOfDay() { return ns; }
    LocalTime plusHours(long n) { return ofNanoOfDay(ns + n % 24 * 3600000000000L); }
    LocalTime plusMinutes(long n) { return ofNanoOfDay(ns + n % 1440 * 60000000000L); }
    LocalTime plusSeconds(long n) { return ofNanoOfDay(ns + n % 86400 * 1000000000); }
    LocalTime plusNanos(long n) { return ofNanoOfDay(ns + n % 86400000000000L); }
    LocalTime minusHours(long n) { return plusHours(-n); }
    LocalTime minusMinutes(long n) { return plusMinutes(-n); }
    LocalTime minusSeconds(long n) { return plusSeconds(-n); }
    LocalTime withHour(int h) { return of(h, getMinute(), getSecond(), getNano()); }
    LocalTime withMinute(int m) { return of(getHour(), m, getSecond(), getNano()); }
    LocalTime withSecond(int s) { return of(getHour(), getMinute(), s, getNano()); }
    LocalTime withNano(int n) { return of(getHour(), getMinute(), getSecond(), n); }
    LocalDateTime atDate(LocalDate d) { return LocalDateTime.of(d, this); }
    boolean isBefore(LocalTime o) { return ns < o.ns; }
    boolean isAfter(LocalTime o) { return ns > o.ns; }
    public int compareTo(Object o) { return Long.compare(ns, ((LocalTime) o).ns); }
    public boolean equals(Object o) { return o instanceof LocalTime b && ns == b.ns; }
    public int hashCode() { return Long.hashCode(ns); }
    static String fraction(long f) { String t = String.format(".%09d", f); int e = t.length(); while (t.charAt(e - 1) == '0') e--; return t.substring(0, e); }
    public String toString() {
        String s = String.format("%02d:%02d", getHour(), getMinute());
        int n = getNano();
        if (getSecond() == 0 && n == 0) return s;
        s += String.format(":%02d", getSecond());
        return n == 0 ? s : n % 1000000 == 0 ? s + String.format(".%03d", n / 1000000) : n % 1000 == 0 ? s + String.format(".%06d", n / 1000) : s + String.format(".%09d", n);
    }
}
abstract class DateAndTime extends Temporal {
    LocalDate date; LocalTime time;
    LocalDate date() { return date; }
    LocalTime time() { return time; }
    LocalDate toLocalDate() { return date; }
    LocalTime toLocalTime() { return time; }
    int getYear() { return date.year; }
    int getMonthValue() { return date.month; }
    Month getMonth() { return date.getMonth(); }
    int getDayOfMonth() { return date.day; }
    int getDayOfYear() { return date.getDayOfYear(); }
    DayOfWeek getDayOfWeek() { return date.getDayOfWeek(); }
    int getHour() { return time.getHour(); }
    int getMinute() { return time.getMinute(); }
    int getSecond() { return time.getSecond(); }
    int getNano() { return time.getNano(); }
    Object plusYears(long n) { return move(date.plusYears(n), time); }
    Object plusMonths(long n) { return move(date.plusMonths(n), time); }
    Object plusWeeks(long n) { return move(date.plusWeeks(n), time); }
    Object plusDays(long n) { return move(date.plusDays(n), time); }
    Object shift(long n) { long t = time.ns + n; return move(date.plusDays(Math.floorDiv(t, 86400000000000L)), LocalTime.ofNanoOfDay(t)); }
    Object plusHours(long n) { return move(date.plusDays(n / 24), time).shift(n % 24 * 3600000000000L); }
    Object plusMinutes(long n) { return move(date.plusDays(n / 1440), time).shift(n % 1440 * 60000000000L); }
    Object plusSeconds(long n) { return move(date.plusDays(n / 86400), time).shift(n % 86400 * 1000000000); }
    Object plusNanos(long n) { return shift(n); }
    Object minusYears(long n) { return plusYears(-n); }
    Object minusMonths(long n) { return plusMonths(-n); }
    Object minusWeeks(long n) { return plusWeeks(-n); }
    Object minusDays(long n) { return plusDays(-n); }
    Object minusHours(long n) { return plusHours(-n); }
    Object minusMinutes(long n) { return plusMinutes(-n); }
    Object minusSeconds(long n) { return plusSeconds(-n); }
    Object withYear(int n) { return move(date.withYear(n), time); }
    Object withMonth(int n) { return move(date.withMonth(n), time); }
    Object withDayOfMonth(int n) { return move(date.withDayOfMonth(n), time); }
    Object withDayOfYear(int n) { return move(date.withDayOfYear(n), time); }
    Object withHour(int n) { return move(date, time.withHour(n)); }
    Object withMinute(int n) { return move(date, time.withMinute(n)); }
    Object withSecond(int n) { return move(date, time.withSecond(n)); }
    Object withNano(int n) { return move(date, time.withNano(n)); }
    boolean isBefore(Object o) { return compareTo(o) < 0; }
    boolean isAfter(Object o) { return compareTo(o) > 0; }
    boolean isEqual(Object o) { return compareTo(o) == 0; }
}
class LocalDateTime extends DateAndTime {
    static LocalDateTime of(LocalDate d, LocalTime t) { LocalDateTime r = new LocalDateTime(); r.date = d; r.time = t; return r; }
    static LocalDateTime of(int y, Object m, int d, int h, int min) { return of(LocalDate.of(y, m, d), LocalTime.of(h, min)); }
    static LocalDateTime of(int y, Object m, int d, int h, int min, int s) { return of(LocalDate.of(y, m, d), LocalTime.of(h, min, s)); }
    static LocalDateTime of(int y, Object m, int d, int h, int min, int s, int n) { return of(LocalDate.of(y, m, d), LocalTime.of(h, min, s, n)); }
    static LocalDateTime now() { long n = VM.localNanos(); return of(LocalDate.ofEpochDay(Math.floorDiv(n, 86400000000000L)), LocalTime.ofNanoOfDay(n)); }
    static LocalDateTime now(Object z) { return ZonedDateTime.now(z).toLocalDateTime(); }
    static LocalDateTime parse(Object s) { return parse(s, DateTimeFormatter.ISO_LOCAL_DATE_TIME); }
    static LocalDateTime parse(Object s, DateTimeFormatter f) { return (LocalDateTime) f.read(s, 3); }
    static LocalDateTime ofInstant(Instant i, ZoneId z) { return ZonedDateTime.ofInstant(i, z).toLocalDateTime(); }
    static LocalDateTime ofEpochSecond(long s, int n, ZoneId z) { return ofInstant(Instant.ofEpochSecond(s, n), z); }
    static LocalDateTime MIN = of(LocalDate.MIN, LocalTime.MIN), MAX = of(LocalDate.MAX, LocalTime.MAX);
    Object move(LocalDate d, LocalTime t) { return of(d, t); }
    ZonedDateTime atZone(ZoneId z) { return ZonedDateTime.of(this, z); }
    OffsetDateTime atOffset(ZoneId z) { return OffsetDateTime.of(this, z); }
    long toEpochSecond(ZoneId z) { return date.toEpochDay() * 86400 + time.toSecondOfDay() - z.offset(0); }
    Instant toInstant(ZoneId z) { return Instant.ofEpochSecond(toEpochSecond(z), time.getNano()); }
    public int compareTo(Object o) { LocalDateTime b = (LocalDateTime) o; int c = date.compareTo(b.date); return c != 0 ? c : time.compareTo(b.time); }
    public boolean equals(Object o) { return o instanceof LocalDateTime b && compareTo(b) == 0; }
    public int hashCode() { return date.hashCode() ^ time.hashCode(); }
    public String toString() { return date + "T" + time; }
}
class ZoneId {
    String id; int fixed;                                                                                     // seconds east of Greenwich; Integer.MIN_VALUE: by the rules of a place
    static ZoneId make(String id, int fixed) { ZoneId z = new ZoneOffset(); z.id = id; z.fixed = fixed; return z; }
    static ZoneId systemDefault() { long d = Math.round((VM.localNanos() - VM.now()) / 1e9); return make(d == 0 ? "GMT" : "GMT" + ZoneOffset.text((int) d), (int) d); }
    static ZoneId of(String s) {
        if (s.equals("Z")) return ZoneOffset.UTC;
        if (s.equals("UTC") || s.equals("GMT") || s.equals("UT")) return make(s, 0);
        if (s.startsWith("+") || s.startsWith("-")) return ZoneOffset.of(s);
        for (String p : new String[] { "UTC", "GMT", "UT" }) if (s.startsWith(p + "+") || s.startsWith(p + "-")) { int n = ZoneOffset.of(s.substring(p.length())).fixed; return make(p + ZoneOffset.text(n), n); }
        if (!s.matches("[A-Za-z][A-Za-z0-9~/._+-]+")) throw new DateTimeException("Invalid ID for region-based ZoneId, invalid format: " + s);
        if (VM.zone(s, 0) < -100000) throw new ZoneRulesException("Unknown time-zone ID: " + s);
        return make(s, Integer.MIN_VALUE);
    }
    int offset(long epochSecond) { return fixed != Integer.MIN_VALUE ? fixed : VM.zone(id, epochSecond); }
    String getId() { return id; }
    ZoneId normalized() { return fixed == Integer.MIN_VALUE ? this : ZoneOffset.ofTotalSeconds(fixed); }
    public boolean equals(Object o) { return o instanceof ZoneId z && z.id.equals(id); }
    public int hashCode() { return id.hashCode(); }
    public String toString() { return id; }
}
class ZoneOffset extends ZoneId implements Comparable {
    static ZoneOffset UTC = ofTotalSeconds(0);
    static String text(int n) { int a = Math.abs(n); return (n < 0 ? "-" : "+") + String.format("%02d:%02d", a / 3600, a / 60 % 60) + (a % 60 != 0 ? String.format(":%02d", a % 60) : ""); }
    static ZoneOffset ofTotalSeconds(int n) { if (Math.abs(n) > 64800) throw new DateTimeException("Zone offset not in valid range: -18:00 to +18:00"); return (ZoneOffset) ZoneId.make(n == 0 ? "Z" : text(n), n); }
    static ZoneOffset ofHours(int h) { return ofTotalSeconds(h * 3600); }
    static ZoneOffset ofHoursMinutes(int h, int m) { return ofTotalSeconds(h * 3600 + m * 60); }
    static ZoneOffset of(String s) {
        if (s.equals("Z")) return UTC;
        Matcher m = Pattern.compile("([+-])(\\d\\d?)(?::?(\\d\\d))?(?::?(\\d\\d))?").matcher(s);
        if (!m.matches()) throw new DateTimeException("Invalid ID for ZoneOffset, invalid format: " + s);
        int n = Integer.parseInt(m.group(2)) * 3600 + (m.group(3) == null ? 0 : Integer.parseInt(m.group(3)) * 60) + (m.group(4) == null ? 0 : Integer.parseInt(m.group(4)));
        return ofTotalSeconds(m.group(1).equals("-") ? -n : n);
    }
    int getTotalSeconds() { return fixed; }
    public int compareTo(Object o) { return ((ZoneOffset) o).fixed - fixed; }
}
class ZonedDateTime extends DateAndTime {
    ZoneId zone; int off;
    static ZonedDateTime of(LocalDateTime t, ZoneId z) { return of(t.date, t.time, z); }
    static ZonedDateTime of(LocalDate d, LocalTime t, ZoneId z) {
        long s = d.toEpochDay() * 86400 + t.toSecondOfDay();
        int o = z.offset(s - z.offset(s)), p = z.offset(s - 86400);                                         // in the hour that comes twice the first one counts
        if (z.offset(s - p) == p) o = p;
        else if (z.offset(s - o) != o) { t = LocalTime.ofNanoOfDay(t.ns + (z.offset(s) - p) * 1000000000L); o = z.offset(s); }  // the hour that is left out
        return put(new ZonedDateTime(), d, t, z, o);
    }
    static ZonedDateTime put(ZonedDateTime r, LocalDate d, LocalTime t, ZoneId z, int o) { r.date = d; r.time = t; r.zone = z; r.off = o; return r; }
    static ZonedDateTime of(int y, Object m, int d, int h, int min, int s, int n, ZoneId z) { return of(LocalDate.of(y, m, d), LocalTime.of(h, min, s, n), z); }
    static ZonedDateTime ofInstant(Instant i, ZoneId z) { int o = z.offset(i.getEpochSecond()); Instant l = i.plusSeconds(o); return put(new ZonedDateTime(), l.date(), l.time(), z, o); }
    static ZonedDateTime now() { return now(ZoneId.systemDefault()); }
    static ZonedDateTime now(Object z) { return ofInstant(z instanceof Clock c ? c.instant() : Instant.now(), z instanceof Clock c ? c.zone : (ZoneId) z); }
    static ZonedDateTime parse(Object s) { return (ZonedDateTime) DateTimeFormatter.ISO_ZONED_DATE_TIME.read(s, 4); }
    static ZonedDateTime parse(Object s, DateTimeFormatter f) { return (ZonedDateTime) f.read(s, 4); }
    Object move(LocalDate d, LocalTime t) { return of(d, t, zone); }
    Object shift(long n) { return ofInstant(toInstant().plusNanos(n), zone); }
    ZoneId getZone() { return zone; }
    ZoneOffset getOffset() { return ZoneOffset.ofTotalSeconds(off); }
    LocalDateTime toLocalDateTime() { return LocalDateTime.of(date, time); }
    long toEpochSecond() { return date.toEpochDay() * 86400 + time.toSecondOfDay() - off; }
    Instant toInstant() { return Instant.ofEpochSecond(toEpochSecond(), time.getNano()); }
    OffsetDateTime toOffsetDateTime() { return OffsetDateTime.of(toLocalDateTime(), getOffset()); }
    ZonedDateTime withZoneSameInstant(ZoneId z) { return ofInstant(toInstant(), z); }
    ZonedDateTime withZoneSameLocal(ZoneId z) { return of(date, time, z); }
    public int compareTo(Object o) { return toInstant().compareTo(((ZonedDateTime) o).toInstant()); }
    public boolean equals(Object o) { return o instanceof ZonedDateTime b && date.equals(b.date) && time.equals(b.time) && zone.equals(b.zone); }
    public int hashCode() { return date.hashCode() ^ time.hashCode() ^ zone.hashCode(); }
    public String toString() { String o = getOffset().id; return date + "T" + time + o + (zone.id.equals(o) ? "" : "[" + zone + "]"); }
}
class OffsetDateTime extends ZonedDateTime {
    static OffsetDateTime of(LocalDateTime t, ZoneId z) { return (OffsetDateTime) put(new OffsetDateTime(), t.date, t.time, z, z.offset(0)); }
    static OffsetDateTime of(int y, int m, int d, int h, int min, int s, int n, ZoneId z) { return of(LocalDateTime.of(y, m, d, h, min, s, n), z); }
    static OffsetDateTime ofInstant(Instant i, ZoneId z) { ZonedDateTime t = ZonedDateTime.ofInstant(i, z); return of(t.toLocalDateTime(), t.getOffset()); }
    static OffsetDateTime now() { return ofInstant(Instant.now(), ZoneId.systemDefault()); }
    static OffsetDateTime now(ZoneId z) { return ofInstant(Instant.now(), z); }
    static OffsetDateTime parse(Object s) { return ZonedDateTime.parse(s).toOffsetDateTime(); }
    Object move(LocalDate d, LocalTime t) { return of(LocalDateTime.of(d, t), zone); }
    OffsetDateTime withOffsetSameInstant(ZoneId z) { return ofInstant(toInstant(), z); }
}
class Clock {
    ZoneId zone; Instant at;
    static Clock of(ZoneId z, Instant at) { Clock c = new Clock(); c.zone = z; c.at = at; return c; }
    static Clock systemUTC() { return of(ZoneOffset.UTC, null); }
    static Clock systemDefaultZone() { return of(ZoneId.systemDefault(), null); }
    static Clock system(ZoneId z) { return of(z, null); }
    static Clock fixed(Instant i, ZoneId z) { return of(z, i); }
    Instant instant() { return at == null ? Instant.now() : at; }
    long millis() { return instant().toEpochMilli(); }
    ZoneId getZone() { return zone; }
}
class Year implements Comparable {
    int year;
    static Year of(int y) { Year r = new Year(); r.year = y; return r; }
    static Year now() { return of(LocalDate.now().year); }
    static Year parse(Object s) { return of(Integer.parseInt("" + s)); }
    static boolean isLeap(long y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
    boolean isLeap() { return isLeap(year); }
    int getValue() { return year; }
    int length() { return isLeap() ? 366 : 365; }
    LocalDate atDay(int d) { return LocalDate.ofYearDay(year, d); }
    YearMonth atMonth(int m) { return YearMonth.of(year, m); }
    Year plusYears(long n) { return of((int) (year + n)); }
    Year minusYears(long n) { return of((int) (year - n)); }
    boolean isBefore(Year o) { return year < o.year; }
    boolean isAfter(Year o) { return year > o.year; }
    public int compareTo(Object o) { return year - ((Year) o).year; }
    public boolean equals(Object o) { return o instanceof Year y && y.year == year; }
    public int hashCode() { return year; }
    public String toString() { return "" + year; }
}
class YearMonth implements Comparable {
    LocalDate d;
    static YearMonth from(Object t) { YearMonth r = new YearMonth(); r.d = ((Temporal) t).date().withDayOfMonth(1); return r; }
    static YearMonth of(int y, Object m) { return from(LocalDate.of(y, m, 1)); }
    static YearMonth now() { return from(LocalDate.now()); }
    static YearMonth parse(Object s) { return parse(s, DateTimeFormatter.ofPattern("uuuu-MM")); }
    static YearMonth parse(Object s, DateTimeFormatter f) { return from(f.read(s, 5)); }
    int getYear() { return d.year; }
    int getMonthValue() { return d.month; }
    Month getMonth() { return d.getMonth(); }
    int lengthOfMonth() { return d.lengthOfMonth(); }
    int lengthOfYear() { return d.lengthOfYear(); }
    boolean isLeapYear() { return d.isLeapYear(); }
    LocalDate atDay(int n) { return d.withDayOfMonth(n); }
    LocalDate atEndOfMonth() { return d.withDayOfMonth(lengthOfMonth()); }
    YearMonth plusMonths(long n) { return from(d.plusMonths(n)); }
    YearMonth minusMonths(long n) { return from(d.plusMonths(-n)); }
    YearMonth plusYears(long n) { return from(d.plusYears(n)); }
    YearMonth minusYears(long n) { return from(d.plusYears(-n)); }
    String format(DateTimeFormatter f) { return f.format(d); }
    boolean isBefore(YearMonth o) { return d.isBefore(o.d); }
    boolean isAfter(YearMonth o) { return d.isAfter(o.d); }
    public int compareTo(Object o) { return d.compareTo(((YearMonth) o).d); }
    public boolean equals(Object o) { return o instanceof YearMonth y && d.equals(y.d); }
    public int hashCode() { return d.year ^ d.month << 27; }
    public String toString() { return d.toString().substring(0, d.toString().length() - 3); }
}
class MonthDay implements Comparable {
    int month, day;
    static MonthDay of(Object m, int d) { LocalDate x = LocalDate.of(2000, m, d); MonthDay r = new MonthDay(); r.month = x.month; r.day = d; return r; }
    static MonthDay from(Object t) { LocalDate x = ((Temporal) t).date(); return of(x.month, x.day); }
    static MonthDay now() { return from(LocalDate.now()); }
    int getMonthValue() { return month; }
    Month getMonth() { return Month.of(month); }
    int getDayOfMonth() { return day; }
    LocalDate atYear(int y) { return LocalDate.of(y, month, Math.min(day, Month.of(month).length(LocalDate.leap(y)))); }
    boolean isBefore(MonthDay o) { return compareTo(o) < 0; }
    boolean isAfter(MonthDay o) { return compareTo(o) > 0; }
    public int compareTo(Object o) { MonthDay b = (MonthDay) o; return month != b.month ? month - b.month : day - b.day; }
    public boolean equals(Object o) { return o instanceof MonthDay b && compareTo(b) == 0; }
    public int hashCode() { return (month << 6) + day; }
    public String toString() { return String.format("--%02d-%02d", month, day); }
}
class DateTimeFormatter {
    static final char FRACTION = 1;                                                                            // as much of the fraction of a second as there is
    static final int NONE = Integer.MIN_VALUE;
    String p; boolean strict;
    static DateTimeFormatter iso(String p) { DateTimeFormatter f = new DateTimeFormatter(); f.p = p; f.strict = true; return f; }
    static DateTimeFormatter ofPattern(String p, Object locale) { return ofPattern(p); }
    static DateTimeFormatter ofPattern(String p) {
        DateTimeFormatter f = new DateTimeFormatter();
        for (int i = 0, n; i < p.length(); i += n) {
            char c = p.charAt(i);
            n = 1;
            if (c == '\'') { int e = p.indexOf('\'', i + 1); if (e < 0) throw new IllegalArgumentException("Pattern ends with an incomplete string literal: " + p); n = e + 1 - i; continue; }
            if (c == '{' || c == '}' || c == '#') throw new IllegalArgumentException("Pattern includes reserved character: '" + c + "'");
            if (!(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z')) continue;
            while (i + n < p.length() && p.charAt(i + n) == c) n++;
            if ("GuyDMLdQqYwWEecFaBhKkHmsSAnNVvzOXxZ".indexOf(c) < 0) throw new IllegalArgumentException("Unknown pattern letter: " + c);
            if (n > ("dhHkKms".indexOf(c) >= 0 ? 2 : "MLEecQq".indexOf(c) >= 0 ? 5 : c == 'a' ? 1 : 19)) throw new IllegalArgumentException("Too many pattern letters: " + c);
        }
        f.p = p;
        return f;
    }
    static DateTimeFormatter ofLocalizedDate(FormatStyle s) { return iso(switch (s) { case FULL -> "EEEE, MMMM d, uuuu"; case LONG -> "MMMM d, uuuu"; case MEDIUM -> "MMM d, uuuu"; default -> "M/d/uu"; }); }
    static DateTimeFormatter ofLocalizedTime(FormatStyle s) { return iso(s == FormatStyle.SHORT ? "h:mm\u202fa" : "h:mm:ss\u202fa"); }
    static DateTimeFormatter ofLocalizedDateTime(FormatStyle s) { return iso(ofLocalizedDate(s).p + ", " + ofLocalizedTime(s).p); }
    static DateTimeFormatter ISO_LOCAL_DATE = iso("uuuu-MM-dd"), ISO_DATE = iso("uuuu-MM-dd[XXX]"), ISO_LOCAL_TIME = iso("HH:mm[:ss\1]"), ISO_TIME = ISO_LOCAL_TIME, ISO_LOCAL_DATE_TIME = iso("uuuu-MM-dd'T'HH:mm[:ss\1]"),
        ISO_DATE_TIME = iso("uuuu-MM-dd'T'HH:mm[:ss\1][XXX['['VV']']]"), ISO_ZONED_DATE_TIME = iso("uuuu-MM-dd'T'HH:mm[:ss\1]XXX['['VV']']"), ISO_OFFSET_DATE_TIME = iso("uuuu-MM-dd'T'HH:mm[:ss\1]XXX"),
        ISO_INSTANT = iso("uuuu-MM-dd'T'HH:mm:ss\1'Z'"), BASIC_ISO_DATE = iso("uuuuMMdd"), ISO_ORDINAL_DATE = iso("uuuu-DDD"), ISO_WEEK_DATE = iso("YYYY-'W'ww-e");
    DateTimeFormatter withLocale(Object l) { return this; }
    DateTimeFormatter withZone(ZoneId z) { DateTimeFormatter f = iso(p); f.zone = z; f.strict = strict; return f; }
    ZoneId zone;
    private static long need(Object x, ChronoField f) { return f.of((Temporal) x); }
    static String num(long v, int n) { String s = "" + Math.abs(v); while (s.length() < n) s = "0" + s; return v < 0 ? "-" + s : s; }
    static String name(String s, int n) { s = s.charAt(0) + s.substring(1).toLowerCase(); return n <= 3 ? s.substring(0, 3) : n == 5 ? s.substring(0, 1) : s; }
    static int[] week(LocalDate d) { LocalDate t = d.plusDays(4 - d.getDayOfWeek().getValue()); return new int[] { t.year, (t.getDayOfYear() - 1) / 7 + 1 }; }
    static String offset(int o, int n, char c) {
        if (o == 0 && c == 'X') return "Z";
        int a = Math.abs(o); String s = (o < 0 ? "-" : "+") + num(a / 3600, 2), m = num(a / 60 % 60, 2);
        return n == 1 ? s + (m.equals("00") ? "" : m) : n % 2 == 0 ? s + m : s + ":" + m;
    }
    public String toString() { return p; }
    String format(Object o) {
        if (o instanceof YearMonth m) o = m.d;
        if (o instanceof Instant i) { if (this != ISO_INSTANT) { if (zone == null) throw new UnsupportedTemporalTypeException("Unsupported field: YearOfEra"); o = i.atZone(zone); } }
        StringBuilder b = new StringBuilder();
        int mark = -1;
        for (int i = 0; i < p.length();) {
            char c = p.charAt(i);
            int n = 1;
            if (c == '[') { mark = b.length(); i++; continue; }
            if (c == ']') { i++; continue; }
            if (c == '\'') { int e = p.indexOf('\'', i + 1); b.append(e == i + 1 ? "'" : p.substring(i + 1, e)); i = e + 1; continue; }
            while (i + n < p.length() && p.charAt(i + n) == c) n++;
            i += n;
            try { b.append(part(o, c, n)); } catch (DateTimeException e) {
                if (mark < 0) throw e;
                b.setLength(mark);                                                                          // a part in brackets is left out
                while (i < p.length() && p.charAt(i) != ']') i++;
            }
        }
        return b.toString();
    }
    private Object part(Object o, char c, int n) {
        switch (c) {
            case 'y': case 'u': { long y = need(o, c == 'y' ? ChronoField.YEAR_OF_ERA : ChronoField.YEAR); return n == 2 ? num(y % 100, 2) : num(y, n); }
            case 'Y': return num(week(((Temporal) o).date())[0], n);
            case 'w': return num(week(((Temporal) o).date())[1], n);
            case 'M': case 'L': { long m = need(o, ChronoField.MONTH_OF_YEAR); return n >= 3 ? name(Month.of((int) m).name(), n) : num(m, n); }
            case 'd': return num(need(o, ChronoField.DAY_OF_MONTH), n);
            case 'D': return num(need(o, ChronoField.DAY_OF_YEAR), n);
            case 'E': return name(DayOfWeek.of((int) need(o, ChronoField.DAY_OF_WEEK)).name(), n);
            case 'e': case 'c': { long d = need(o, ChronoField.DAY_OF_WEEK); return n >= 3 ? name(DayOfWeek.of((int) d).name(), n) : num(strict ? d : d % 7 + 1, n); }
            case 'Q': case 'q': { long q = (need(o, ChronoField.MONTH_OF_YEAR) + 2) / 3; return n < 3 ? num(q, n) : n == 3 ? "Q" + q : new String[] { "1st", "2nd", "3rd", "4th" }[(int) q - 1] + " quarter"; }
            case 'G': return need(o, ChronoField.YEAR) > 0 ? "AD" : "BC";
            case 'H': return num(need(o, ChronoField.HOUR_OF_DAY), n);
            case 'k': return num((need(o, ChronoField.HOUR_OF_DAY) + 23) % 24 + 1, n);
            case 'K': return num(need(o, ChronoField.HOUR_OF_AMPM), n);
            case 'h': return num(need(o, ChronoField.CLOCK_HOUR_OF_AMPM), n);
            case 'm': return num(need(o, ChronoField.MINUTE_OF_HOUR), n);
            case 's': return num(need(o, ChronoField.SECOND_OF_MINUTE), n);
            case 'S': return String.format("%09d", need(o, ChronoField.NANO_OF_SECOND)).substring(0, n);
            case 'n': return num(need(o, ChronoField.NANO_OF_SECOND), n);
            case FRACTION: { long f = need(o, ChronoField.NANO_OF_SECOND); return f == 0 ? "" : LocalTime.fraction(f); }
            case 'a': return need(o, ChronoField.AMPM_OF_DAY) == 0 ? "AM" : "PM";
            case 'X': case 'x': case 'Z': { if (!(o instanceof ZonedDateTime z)) throw new UnsupportedTemporalTypeException("Unsupported field: OffsetSeconds"); return offset(z.off, c == 'Z' ? n < 4 ? 2 : 3 : n, c); }
            case 'V': case 'z': case 'O': {
                if (!(o instanceof ZonedDateTime z)) throw new DateTimeException("Unable to extract ZoneId from temporal " + o);
                if (z instanceof OffsetDateTime && c == 'V') throw new DateTimeException("no zone");
                return c == 'V' ? z.zone.id : c == 'O' ? z.off == 0 ? "GMT" : "GMT" + ZoneOffset.text(z.off) : VM.zoneName(z.zone.id, z.toEpochSecond());
            }
        }
        return n == 1 ? c : ("" + c).repeat(n);
    }
    // ---- reading: every field goes into v ----
    static final String KEYS = "uMdHhamsSDEV";
    Object read(Object text, int kind) {                                                                     // 1: date, 2: time, 3: both, 4: with zone, 5: year and month
        String t = text.toString();
        int[] v = new int[KEYS.length()]; ZoneId[] z = { zone, null };
        Arrays.fill(v, NONE);
        int e = scan(t, 0, 0, v, z);
        if (e < 0) throw new DateTimeParseException("Text '" + t + "' could not be parsed at index " + ~e, t, ~e);
        if (e < t.length()) throw new DateTimeParseException("Text '" + t + "' could not be parsed, unparsed text found at index " + e, t, e);
        try {
            LocalDate d = null; LocalTime l = null;
            int y = v[0], m = v[1], day = v[2], h = v[3];
            if (kind == 5 && day == NONE) day = 1;
            if (m != NONE) if (m < 1 || m > 12) throw new DateTimeException("Invalid value for MonthOfYear (valid values 1 - 12): " + m);
            if (day != NONE) if (day < 1 || day > 31) throw new DateTimeException("Invalid value for DayOfMonth (valid values 1 - 28/31): " + day);
            if (y != NONE && m != NONE && day != NONE) d = LocalDate.of(y, m, strict ? day : Math.min(day, Month.of(m).length(LocalDate.leap(y))));
            else if (y != NONE && v[9] != NONE) d = LocalDate.ofYearDay(y, v[9]);
            if (d != null && v[10] != NONE && d.getDayOfWeek().getValue() != v[10]) throw new DateTimeException("Conflict found: Field DayOfWeek " + d.getDayOfWeek().getValue() + " differs from DayOfWeek " + v[10] + " derived from " + d);
            if (v[4] != NONE) { if (v[4] < 1 || v[4] > 12) throw new DateTimeException("Invalid value for ClockHourOfAmPm (valid values 1 - 12): " + v[4]); if (v[5] != NONE) h = v[4] % 12 + 12 * v[5]; }
            if (h != NONE) l = h == 24 && !strict && v[6] <= 0 ? LocalTime.MIDNIGHT : LocalTime.of(h, v[6] == NONE ? 0 : v[6], v[7] == NONE ? 0 : v[7], v[8] == NONE ? 0 : v[8]);
            String what = kind == 1 ? "LocalDate" : kind == 2 ? "LocalTime" : kind == 3 ? "LocalDateTime" : kind == 4 ? "ZonedDateTime" : "YearMonth";
            if (kind != 2 && d == null || kind > 1 && kind < 5 && l == null || kind == 4 && z[0] == null && z[1] == null)
                throw new DateTimeException("Unable to obtain " + what + " from TemporalAccessor: " + (d == null && l == null ? "{},ISO" : "{},ISO resolved to " + (d == null ? "" + l : l == null ? "" + d : d + "T" + l)) + " of type java.time.format.Parsed");
            return kind == 1 || kind == 5 ? d : kind == 2 ? l : kind == 3 ? LocalDateTime.of(d, l) : ZonedDateTime.of(d, l, z[1] != null ? z[1] : z[0]);
        } catch (DateTimeException x) { throw new DateTimeParseException("Text '" + t + "' could not be parsed: " + x.getMessage(), t, 0); }
    }
    static int close(String p, int i) { for (int d = 0; ; i++) { char c = p.charAt(i); if (c == '\'') i = p.indexOf('\'', i + 1); else if (c == '[') d++; else if (c == ']' && --d == 0) return i; } }
    private int scan(String t, int at, int i, int[] v, ZoneId[] z) {                                            // the new place in t, or ~place of the error
        while (i < p.length()) {
            char c = p.charAt(i);
            int n = 1;
            if (c == ']') return at;
            if (c == '[') {
                int[] w = v.clone();
                int e = scan(t, at, i + 1, w, z);
                if (e >= 0) { at = e; System.arraycopy(w, 0, v, 0, v.length); }
                i = close(p, i) + 1;
                continue;
            }
            if (c == '\'') {
                int e = p.indexOf('\'', i + 1); String s = e == i + 1 ? "'" : p.substring(i + 1, e);
                if (!t.startsWith(s, at)) return ~at;
                at += s.length(); i = e + 1;
                continue;
            }
            while (i + n < p.length() && p.charAt(i + n) == c) n++;
            i += n;
            int k = KEYS.indexOf(c == 'y' ? 'u' : c == 'L' ? 'M' : c == 'k' ? 'H' : c);
            if (c == FRACTION) {
                if (at >= t.length() || t.charAt(at) != '.') continue;
                int e = ++at;
                while (e < t.length() && e - at < 9 && Character.isDigit(t.charAt(e))) e++;
                v[8] = Integer.parseInt((t.substring(at, e) + "000000000").substring(0, 9)); at = e;
                continue;
            }
            if (c == 'X' || c == 'x' || c == 'Z' || c == 'V' || c == 'z') {
                int e = at;
                if (c == 'V' || c == 'z') while (e < t.length() && (Character.isLetterOrDigit(t.charAt(e)) || "/_+-:".indexOf(t.charAt(e)) >= 0)) e++;
                else if (e < t.length() && t.charAt(e) == 'Z') e++;
                else while (e < t.length() && (e == at ? "+-".indexOf(t.charAt(e)) >= 0 : Character.isDigit(t.charAt(e)) || t.charAt(e) == ':')) e++;
                if (e == at) return ~at;
                try { z[c == 'V' || c == 'z' ? 1 : 0] = ZoneId.of(t.substring(at, e)); } catch (DateTimeException x) { return ~at; }
                at = e;
                continue;
            }
            if (k < 0) { if (Character.isLetter(c)) return ~at; for (; n > 0; n--) { if (at >= t.length() || t.charAt(at) != c) return ~at; at++; } continue; }
            if (c == 'a') { String s = t.substring(at, Math.min(at + 2, t.length())); if (!s.equals("AM") && !s.equals("PM")) return ~at; v[k] = s.equals("PM") ? 1 : 0; at += 2; continue; }
            if (c == 'E' || k == 1 && n >= 3) {
                int found = 0, len = c == 'E' ? 7 : 12;
                for (int q = 1; q <= len && found == 0; q++) { String s = name(c == 'E' ? DayOfWeek.of(q).name() : Month.of(q).name(), n); if (t.startsWith(s, at)) { found = q; at += s.length(); } }
                if (found == 0) return ~at;
                v[k] = found;
                continue;
            }
            boolean more = i < p.length() && "uyMdHhmsSDk".indexOf(p.charAt(i)) >= 0;                              // no space between two numbers
            int max = c == 'S' || more ? n : c == 'u' || c == 'y' ? n == 2 ? 2 : 9 : n == 1 ? 9 : n, e = at;
            boolean minus = false;
            if ((c == 'u' || c == 'y') && at < t.length() && (t.charAt(at) == '-' || t.charAt(at) == '+')) { minus = t.charAt(at) == '-'; at++; e++; }
            while (e < t.length() && e - at < max && Character.isDigit(t.charAt(e))) e++;
            if (e - at < n) return ~at;
            int x = Integer.parseInt(t.substring(at, e));
            if (c == 'S') x = Integer.parseInt((t.substring(at, e) + "000000000").substring(0, 9));
            if ((c == 'u' || c == 'y') && n == 2) x += 2000;
            v[k] = minus ? -x : x; at = e;
        }
        return at;
    }
}
class ChronoField implements TemporalField {
    String name; int k;
    static ChronoField make(String name, int k) { ChronoField f = new ChronoField(); f.name = name; f.k = k; return f; }
    static ChronoField YEAR = make("Year", 1), YEAR_OF_ERA = make("YearOfEra", 2), MONTH_OF_YEAR = make("MonthOfYear", 3), DAY_OF_MONTH = make("DayOfMonth", 4), DAY_OF_YEAR = make("DayOfYear", 5), DAY_OF_WEEK = make("DayOfWeek", 6), EPOCH_DAY = make("EpochDay", 7),
        HOUR_OF_DAY = make("HourOfDay", 11), MINUTE_OF_HOUR = make("MinuteOfHour", 12), SECOND_OF_MINUTE = make("SecondOfMinute", 13), NANO_OF_SECOND = make("NanoOfSecond", 14), MILLI_OF_SECOND = make("MilliOfSecond", 15), SECOND_OF_DAY = make("SecondOfDay", 16),
        WEEK = make("WeekOfWeekBasedYear", 8), QUARTER = make("QuarterOfYear", 9), MINUTE_OF_DAY = make("MinuteOfDay", 17), NANO_OF_DAY = make("NanoOfDay", 18), AMPM_OF_DAY = make("AmPmOfDay", 19), HOUR_OF_AMPM = make("HourOfAmPm", 20), CLOCK_HOUR_OF_AMPM = make("ClockHourOfAmPm", 21);
    boolean fits(Temporal t) { return k < 10 ? t.date() != null : t.time() != null; }
    long of(Temporal x) {
        if (!fits(x)) throw new UnsupportedTemporalTypeException("Unsupported field: " + name);
        LocalDate d = x.date(); LocalTime t = x.time();
        return switch (k) { case 1, 2 -> d.year; case 3 -> d.month; case 4 -> d.day; case 5 -> d.getDayOfYear(); case 6 -> d.getDayOfWeek().getValue(); case 7 -> d.toEpochDay(); case 8 -> DateTimeFormatter.week(d)[1]; case 9 -> (d.month + 2) / 3; case 11 -> t.getHour(); case 12 -> t.getMinute(); case 13 -> t.getSecond(); case 14 -> t.getNano();
            case 15 -> t.getNano() / 1000000; case 16 -> t.toSecondOfDay(); case 17 -> t.toSecondOfDay() / 60; case 18 -> t.ns; case 19 -> t.getHour() / 12; case 20 -> t.getHour() % 12; default -> (t.getHour() + 11) % 12 + 1; };
    }
    Object set(Temporal x, long v) {
        if (!fits(x)) throw new UnsupportedTemporalTypeException("Unsupported field: " + name);
        LocalDate d = x.date(); LocalTime t = x.time(); int n = (int) v;
        switch (k) { case 1, 2 -> d = d.withYear(n); case 3 -> d = d.withMonth(n); case 4 -> d = d.withDayOfMonth(n); case 5 -> d = d.withDayOfYear(n); case 6 -> d = d.plusDays(n - d.getDayOfWeek().getValue()); case 7 -> d = LocalDate.ofEpochDay(v); case 11 -> t = t.withHour(n); case 12 -> t = t.withMinute(n); case 13 -> t = t.withSecond(n); case 14 -> t = t.withNano(n);
            case 15 -> t = t.withNano(n * 1000000); case 16 -> t = LocalTime.ofSecondOfDay(v); case 18 -> t = LocalTime.ofNanoOfDay(v); default -> throw new UnsupportedTemporalTypeException("Unsupported field: " + name); }
        return x.move(d, t);
    }
    public String toString() { return name; }
}
class IsoFields { static ChronoField WEEK_OF_WEEK_BASED_YEAR = ChronoField.WEEK, QUARTER_OF_YEAR = ChronoField.QUARTER; }
class WeekFields { static WeekFields ISO = new WeekFields(); static WeekFields of(Object l) { return ISO; } ChronoField weekOfWeekBasedYear() { return ChronoField.WEEK; } ChronoField dayOfWeek() { return ChronoField.DAY_OF_WEEK; } DayOfWeek getFirstDayOfWeek() { return DayOfWeek.MONDAY; } }
class ChronoUnit implements TemporalUnit {
    long ns; int kind; String name;                                                                             // kind 0: so many nanoseconds, 1: days, 2: months
    static ChronoUnit of(String name, int k, long n) { ChronoUnit u = new ChronoUnit(); u.name = name; u.kind = k; u.ns = n; return u; }
    static ChronoUnit NANOS = of("Nanos", 0, 1), MICROS = of("Micros", 0, 1000), MILLIS = of("Millis", 0, 1000000), SECONDS = of("Seconds", 0, 1000000000), MINUTES = of("Minutes", 0, 60000000000L), HOURS = of("Hours", 0, 3600000000000L), HALF_DAYS = of("HalfDays", 0, 43200000000000L),
        DAYS = of("Days", 1, 1), WEEKS = of("Weeks", 1, 7), MONTHS = of("Months", 2, 1), YEARS = of("Years", 2, 12), DECADES = of("Decades", 2, 120), CENTURIES = of("Centuries", 2, 1200);
    long size() { if (kind == 2) throw new UnsupportedTemporalTypeException("Unit must not have an estimated duration"); return kind == 1 ? ns * 86400000000000L : ns; }
    Duration getDuration() { return Duration.of(kind == 2 ? ns * 2629746000000000L : size()); }
    UnsupportedTemporalTypeException no() { return new UnsupportedTemporalTypeException("Unsupported unit: " + name); }
    static long nanos(Object o) {
        Temporal t = (Temporal) o;
        if (t.time() == null) throw SECONDS.no();
        return t instanceof ZonedDateTime z ? z.toInstant().ns : t.date() == null ? t.time().ns : t.date().toEpochDay() * 86400000000000L + t.time().ns;
    }
    Object add(Temporal t, long n) {
        LocalDate d = t.date(); LocalTime l = t.time();
        if (kind == 0 && l == null || kind > 0 && d == null) throw no();
        if (kind > 0) return t.move(kind == 1 ? d.plusDays(n * ns) : d.plusMonths(n * ns), l);
        if (d == null) return LocalTime.ofNanoOfDay(l.ns + n % (86400000000000L / Math.min(ns, 86400000000000L)) * ns);
        if (t instanceof Instant i) return Instant.ofEpochNano(i.ns + n * ns);
        long per = 86400000000000L / ns;
        return ((DateAndTime) t.move(d.plusDays(n / per), l)).shift(n % per * ns);
    }
    long between(Object a, Object b) {
        Temporal s = (Temporal) a, e = (Temporal) b;
        if (kind == 0) { if (s.time() == null || e.time() == null) throw no(); if (s.date() != null && !(s instanceof ZonedDateTime)) { long days = e.date().toEpochDay() - s.date().toEpochDay(), r = e.time().ns - s.time().ns; if (days > 0 && r < 0) { days--; r += 86400000000000L; } else if (days < 0 && r > 0) { days++; r -= 86400000000000L; } return days * (86400000000000L / ns) + r / ns; } return (nanos(e) - nanos(s)) / ns; }
        LocalDate x = s.date(), y = e.date();
        if (x == null || y == null) throw no();
        if (s.time() != null && e.time() != null) { long r = e.time().ns - s.time().ns; if (y.isAfter(x) && r < 0) y = y.plusDays(-1); else if (y.isBefore(x) && r > 0) y = y.plusDays(1); }
        return kind == 1 ? (y.toEpochDay() - x.toEpochDay()) / ns : x.until(y).toTotalMonths() / ns;
    }
    public String toString() { return name; }
}
class TemporalAdjusters {
    private static TemporalAdjuster by(Function f) { return x -> { Temporal t = (Temporal) x; return t.move((LocalDate) f.apply(t.date()), t.time()); }; }
    static TemporalAdjuster firstDayOfMonth() { return by(d -> d.withDayOfMonth(1)); }
    static TemporalAdjuster lastDayOfMonth() { return by(d -> d.withDayOfMonth(d.lengthOfMonth())); }
    static TemporalAdjuster firstDayOfNextMonth() { return by(d -> d.withDayOfMonth(1).plusMonths(1)); }
    static TemporalAdjuster firstDayOfYear() { return by(d -> d.withDayOfYear(1)); }
    static TemporalAdjuster lastDayOfYear() { return by(d -> d.withDayOfYear(d.lengthOfYear())); }
    static TemporalAdjuster firstDayOfNextYear() { return by(d -> d.withDayOfYear(1).plusYears(1)); }
    static TemporalAdjuster next(DayOfWeek w) { return by(d -> d.plusDays(Math.floorMod(w.ordinal() - d.getDayOfWeek().ordinal() - 1, 7) + 1)); }
    static TemporalAdjuster nextOrSame(DayOfWeek w) { return by(d -> d.plusDays(Math.floorMod(w.ordinal() - d.getDayOfWeek().ordinal(), 7))); }
    static TemporalAdjuster previous(DayOfWeek w) { return by(d -> d.minusDays(Math.floorMod(d.getDayOfWeek().ordinal() - w.ordinal() - 1, 7) + 1)); }
    static TemporalAdjuster previousOrSame(DayOfWeek w) { return by(d -> d.minusDays(Math.floorMod(d.getDayOfWeek().ordinal() - w.ordinal(), 7))); }
    static TemporalAdjuster firstInMonth(DayOfWeek w) { return dayOfWeekInMonth(1, w); }
    static TemporalAdjuster lastInMonth(DayOfWeek w) { return by(d -> { LocalDate e = d.withDayOfMonth(d.lengthOfMonth()); return e.minusDays(Math.floorMod(e.getDayOfWeek().ordinal() - w.ordinal(), 7)); }); }
    static TemporalAdjuster dayOfWeekInMonth(int n, DayOfWeek w) { return by(d -> { LocalDate f = d.withDayOfMonth(1); return f.plusDays(Math.floorMod(w.ordinal() - f.getDayOfWeek().ordinal(), 7) + 7L * (n - 1)); }); }
    static TemporalAdjuster ofDateAdjuster(Function f) { return by(f); }
}

package java.util;
class BitSet implements Cloneable {
    long[] w = new long[1];
    BitSet() {}
    BitSet(int n) { if (n < 0) throw new NegativeArraySizeException("nbits < 0: " + n); w = new long[(n + 63) / 64 + 1]; }
    private void room(int i) { if (i / 64 >= w.length) w = Arrays.copyOf(w, Math.max(w.length * 2, i / 64 + 1)); }
    private static int good(int i, String n) { if (i < 0) throw new IndexOutOfBoundsException(n + " < 0: " + i); return i; }
    boolean get(int i) { good(i, "bitIndex"); return i / 64 < w.length && (w[i / 64] >>> i & 1) != 0; }
    BitSet get(int a, int b) { BitSet r = new BitSet(); for (int i = nextSetBit(a); i >= 0 && i < b; i = nextSetBit(i + 1)) r.set(i - a); return r; }
    void set(int i) { room(good(i, "bitIndex")); w[i / 64] |= 1L << i; }
    void set(int i, boolean v) { if (v) set(i); else clear(i); }
    void set(int a, int b) { good(a, "fromIndex"); if (a > b) throw new IndexOutOfBoundsException("fromIndex: " + a + " > toIndex: " + b); for (int i = a; i < b; i++) { if ((i & 63) == 0 && b - i >= 64) { room(i); w[i / 64] = -1L; i += 63; } else set(i); } }
    void set(int a, int b, boolean v) { if (v) set(a, b); else clear(a, b); }
    void clear() { w = new long[w.length]; }
    void clear(int i) { if (good(i, "bitIndex") / 64 < w.length) w[i / 64] &= ~(1L << i); }
    void clear(int a, int b) { for (int i = a, n = Math.min(b, w.length * 64); i < n; i++) clear(i); }
    void flip(int i) { room(good(i, "bitIndex")); w[i / 64] ^= 1L << i; }
    void flip(int a, int b) { for (int i = a; i < b; i++) flip(i); }
    int nextSetBit(int i) {
        good(i, "fromIndex");
        int k = i / 64;
        if (k >= w.length) return -1;
        long x = w[k] & -1L << i;
        while (x == 0) { if (++k == w.length) return -1; x = w[k]; }
        return k * 64 + Long.numberOfTrailingZeros(x);
    }
    int nextClearBit(int i) { good(i, "fromIndex"); while (i / 64 < w.length && (w[i / 64] >>> i & 1) != 0) i++; return i; }
    int previousSetBit(int i) { while (i >= 0 && !get(i)) i--; return i; }
    int previousClearBit(int i) { while (i >= 0 && get(i)) i--; return i; }
    int cardinality() { int n = 0; for (long x : w) n += Long.bitCount(x); return n; }
    int length() { for (int k = w.length - 1; k >= 0; k--) if (w[k] != 0) return k * 64 + 64 - Long.numberOfLeadingZeros(w[k]); return 0; }
    int size() { return Math.max(64, (length() + 63) / 64 * 64); }
    boolean isEmpty() { return length() == 0; }
    boolean intersects(BitSet o) { for (int k = 0; k < Math.min(w.length, o.w.length); k++) if ((w[k] & o.w[k]) != 0) return true; return false; }
    void and(BitSet o) { for (int k = 0; k < w.length; k++) w[k] &= k < o.w.length ? o.w[k] : 0; }
    void or(BitSet o) { room(o.w.length * 64 - 1); for (int k = 0; k < o.w.length; k++) w[k] |= o.w[k]; }
    void xor(BitSet o) { room(o.w.length * 64 - 1); for (int k = 0; k < o.w.length; k++) w[k] ^= o.w[k]; }
    void andNot(BitSet o) { for (int k = 0; k < Math.min(w.length, o.w.length); k++) w[k] &= ~o.w[k]; }
    Object stream() { return IntStream.iterate(nextSetBit(0), i -> i >= 0, i -> nextSetBit(i + 1)); }
    long[] toLongArray() { return Arrays.copyOf(w, (length() + 63) / 64); }
    public Object clone() { BitSet r = new BitSet(); r.w = w.clone(); return r; }
    public boolean equals(Object o) { return o instanceof BitSet b && Arrays.equals(toLongArray(), b.toLongArray()); }
    public int hashCode() { long h = 1234; for (int k = w.length; --k >= 0;) h ^= w[k] * (k + 1); return (int) (h >> 32 ^ h); }
    public String toString() { StringBuilder b = new StringBuilder("{"); for (int i = nextSetBit(0); i >= 0; i = nextSetBit(i + 1)) b.append(b.length() > 1 ? ", " : "").append(i); return b.append("}").toString(); }
}
class StringTokenizer {
    String s, d; boolean give; int at;
    StringTokenizer(String s) { this(s, " \t\n\r\f", false); }
    StringTokenizer(String s, String d) { this(s, d, false); }
    StringTokenizer(String s, String d, boolean give) { this.s = Objects.requireNonNull(s); this.d = d; this.give = give; }
    private int skip(int i) { while (!give && i < s.length() && d.indexOf(s.charAt(i)) >= 0) i++; return i; }
    private int stop(int i) { int b = i; while (i < s.length() && d.indexOf(s.charAt(i)) < 0) i++; return give && i == b && i < s.length() ? i + 1 : i; }
    boolean hasMoreTokens() { return skip(at) < s.length(); }
    boolean hasMoreElements() { return hasMoreTokens(); }
    String nextToken() { int a = skip(at); if (a >= s.length()) throw new NoSuchElementException(); at = stop(a); return s.substring(a, at); }
    String nextToken(String d) { this.d = d; return nextToken(); }
    Object nextElement() { return nextToken(); }
    int countTokens() { int n = 0; for (int i = skip(at); i < s.length(); i = skip(stop(i))) n++; return n; }
}
class Base64 {
    static final String STD = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", URL = STD.replace("+/", "-_");
    static class Encoder {
        String set; boolean pad;
        Encoder(String set, boolean pad) { this.set = set; this.pad = pad; }
        Encoder withoutPadding() { return new Encoder(set, false); }
        String encodeToString(byte[] b) {
            StringBuilder r = new StringBuilder();
            for (int i = 0; i < b.length; i += 3) {
                int n = Math.min(3, b.length - i), v = (b[i] & 255) << 16 | (n > 1 ? (b[i + 1] & 255) << 8 : 0) | (n > 2 ? b[i + 2] & 255 : 0);
                for (int k = 0; k < 4; k++) if (k <= n) r.append(set.charAt(v >> 18 - 6 * k & 63)); else if (pad) r.append('=');
            }
            return r.toString();
        }
        byte[] encode(byte[] b) { return encodeToString(b).getBytes(); }
    }
    static class Decoder {
        String set; boolean lax;
        Decoder(String set, boolean lax) { this.set = set; this.lax = lax; }
        byte[] decode(Object o) {
            String s = o instanceof String t ? t : new String((byte[]) o);
            byte[] r = new byte[s.length() * 3 / 4 + 3];
            int n = 0, bits = 0, have = 0, left = s.length();
            while (left > 0 && s.charAt(left - 1) == '=') left--;
            for (int i = 0; i < left; i++) {
                int v = set.indexOf(s.charAt(i));
                if (v < 0) { if (lax) continue; throw new IllegalArgumentException("Illegal base64 character " + Integer.toString(s.charAt(i), 16)); }
                bits = bits << 6 | v; have += 6;
                if (have >= 8) { have -= 8; r[n++] = (byte) (bits >> have); }
            }
            if (have == 6) throw new IllegalArgumentException("Last unit does not have enough valid bits");
            return Arrays.copyOf(r, n);
        }
    }
    static Encoder getEncoder() { return new Encoder(STD, true); }
    static Encoder getUrlEncoder() { return new Encoder(URL, true); }
    static Encoder getMimeEncoder() { return new Encoder(STD, true); }
    static Decoder getDecoder() { return new Decoder(STD, false); }
    static Decoder getUrlDecoder() { return new Decoder(URL, false); }
    static Decoder getMimeDecoder() { return new Decoder(STD, true); }
}
class HexFormat {
    static HexFormat of() { return new HexFormat(); }
    String formatHex(byte[] b) { StringBuilder r = new StringBuilder(); for (byte x : b) r.append(Character.forDigit(x >> 4 & 15, 16)).append(Character.forDigit(x & 15, 16)); return r.toString(); }
    byte[] parseHex(String s) { byte[] r = new byte[s.length() / 2]; for (int i = 0; i < r.length; i++) r[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16); return r; }
}

package java.math;
enum RoundingMode { UP, DOWN, CEILING, FLOOR, HALF_UP, HALF_DOWN, HALF_EVEN, UNNECESSARY }
class MathContext {
    static final MathContext UNLIMITED = new MathContext(0, RoundingMode.HALF_UP), DECIMAL32 = new MathContext(7, RoundingMode.HALF_EVEN), DECIMAL64 = new MathContext(16, RoundingMode.HALF_EVEN), DECIMAL128 = new MathContext(34, RoundingMode.HALF_EVEN);
    int prec; RoundingMode mode;
    MathContext(int p) { this(p, RoundingMode.HALF_UP); }
    MathContext(int p, RoundingMode m) { if (p < 0) throw new IllegalArgumentException("Digits < 0"); prec = p; mode = m; }
    int getPrecision() { return prec; }
    RoundingMode getRoundingMode() { return mode; }
    public String toString() { return "precision=" + prec + " roundingMode=" + mode; }
}
class BigDecimal extends Number implements Comparable {
    BigInteger v; int scale;
    static final BigDecimal ZERO = new BigDecimal(BigInteger.ZERO, 0), ONE = new BigDecimal(BigInteger.ONE, 0), TWO = new BigDecimal(BigInteger.TWO, 0), TEN = new BigDecimal(BigInteger.TEN, 0);
    BigDecimal(BigInteger v, int scale) { this.v = v; this.scale = scale; }
    BigDecimal(BigInteger v) { this.v = v; }
    BigDecimal(int x) { v = BigInteger.valueOf(x); }
    BigDecimal(long x) { v = BigInteger.valueOf(x); }
    BigDecimal(double d) {
        if (Double.isNaN(d) || Double.isInfinite(d)) throw new NumberFormatException("Infinite or NaN");
        long b = Double.doubleToLongBits(d), m = b & (1L << 52) - 1;
        int e = (int) (b >> 52 & 2047);
        if (e == 0) e = 1; else m |= 1L << 52;
        e -= 1075;
        v = BigInteger.ZERO;
        if (m == 0) return;
        while ((m & 1) == 0) { m >>= 1; e++; }
        v = BigInteger.valueOf(d < 0 ? -m : m);
        if (e < 0) { v = v.multiply(BigInteger.valueOf(5).pow(-e)); scale = -e; } else v = v.multiply(BigInteger.TWO.pow(e));
    }
    BigDecimal(String s) {
        int e = Math.max(s.indexOf('e'), s.indexOf('E')), dot;
        String t = e < 0 ? s : s.substring(0, e);
        if ((dot = t.indexOf('.')) >= 0) { scale = t.length() - dot - 1; t = t.substring(0, dot) + t.substring(dot + 1); }
        try {
            if (t.indexOf('.') >= 0) throw new NumberFormatException();
            v = new BigInteger(t);
            if (e >= 0) scale -= Integer.parseInt(s.substring(e + 1));
        } catch (NumberFormatException x) { throw t.isEmpty() ? new NumberFormatException(s.isEmpty() ? "Index 0 out of bounds for length 0" : null) : new NumberFormatException(bad(s)); }
    }
    BigDecimal(String s, MathContext c) { this(s); BigDecimal r = round(c); v = r.v; scale = r.scale; }
    BigDecimal(double d, MathContext c) { this(d); BigDecimal r = round(c); v = r.v; scale = r.scale; }
    private static String bad(String s) { for (int i = 0; i < s.length(); i++) { char c = s.charAt(i); if (!Character.isDigit(c) && c != '.' && !(i == 0 && (c == '-' || c == '+'))) return "Character " + c + " is neither a decimal digit number, decimal point, nor \"e\" notation exponential mark."; } return null; }
    static BigDecimal valueOf(long x) { return new BigDecimal(BigInteger.valueOf(x), 0); }
    static BigDecimal valueOf(long x, int scale) { return new BigDecimal(BigInteger.valueOf(x), scale); }
    static BigDecimal valueOf(double d) { return new BigDecimal(Double.toString(d)); }
    private static BigInteger ten(int n) { return BigInteger.TEN.pow(n); }
    private BigInteger at(int s) { return s <= scale ? v : v.multiply(ten(s - scale)); }
    private static BigInteger div(BigInteger a, BigInteger b, RoundingMode m) {
        BigInteger[] r = a.divideAndRemainder(b);
        if (r[1].signum() == 0) return r[0];
        int sign = a.signum() * b.signum(), half = r[1].abs().multiply(BigInteger.TWO).compareTo(b.abs());
        boolean up = switch (m) {
            case UP -> true;
            case DOWN -> false;
            case CEILING -> sign > 0;
            case FLOOR -> sign < 0;
            case HALF_UP -> half >= 0;
            case HALF_DOWN -> half > 0;
            case HALF_EVEN -> half > 0 || half == 0 && r[0].testBit(0);
            case UNNECESSARY -> throw new ArithmeticException("Rounding necessary");
        };
        return up ? r[0].add(BigInteger.valueOf(sign)) : r[0];
    }
    BigDecimal add(BigDecimal o) { int s = Math.max(scale, o.scale); return new BigDecimal(at(s).add(o.at(s)), s); }
    BigDecimal add(BigDecimal o, MathContext c) { return add(o).round(c); }
    BigDecimal subtract(BigDecimal o) { int s = Math.max(scale, o.scale); return new BigDecimal(at(s).subtract(o.at(s)), s); }
    BigDecimal subtract(BigDecimal o, MathContext c) { return subtract(o).round(c); }
    BigDecimal multiply(BigDecimal o) { return new BigDecimal(v.multiply(o.v), scale + o.scale); }
    BigDecimal multiply(BigDecimal o, MathContext c) { return multiply(o).round(c); }
    private void zero(BigDecimal o) { if (o.signum() == 0) throw new ArithmeticException(signum() == 0 ? "Division undefined" : "Division by zero"); }
    BigDecimal divide(BigDecimal o, int s, RoundingMode m) {
        if (o.signum() == 0) throw new ArithmeticException(signum() == 0 ? "/ by zero" : "/ by zero");
        int k = s + o.scale - scale;
        return new BigDecimal(k >= 0 ? div(v.multiply(ten(k)), o.v, m) : div(v, o.v.multiply(ten(-k)), m), s);
    }
    BigDecimal divide(BigDecimal o, RoundingMode m) { return divide(o, scale, m); }
    BigDecimal divide(BigDecimal o) {
        zero(o);
        int want = scale - o.scale;
        if (signum() == 0) return new BigDecimal(BigInteger.ZERO, want);
        BigInteger d = o.v.abs().divide(v.gcd(o.v));
        int two = 0, five = 0;
        BigInteger[] r;
        while (!d.testBit(0)) { d = d.shiftRight(1); two++; }
        while ((r = d.divideAndRemainder(BigInteger.valueOf(5)))[1].signum() == 0) { d = r[0]; five++; }
        if (!d.equals(BigInteger.ONE)) throw new ArithmeticException("Non-terminating decimal expansion; no exact representable decimal result.");
        int k = Math.max(two, five);
        return new BigDecimal(v.multiply(ten(k)).divide(o.v), want + k).strip(want);
    }
    BigDecimal divide(BigDecimal o, MathContext c) {
        if (c.prec == 0) return divide(o);
        zero(o);
        int want = scale - o.scale;
        if (signum() == 0) return new BigDecimal(BigInteger.ZERO, want);
        int k = c.prec + o.precision() - precision() + 3;
        BigInteger[] r = (k > 0 ? v.multiply(ten(k)) : v).divideAndRemainder(k > 0 ? o.v : o.v.multiply(ten(-k)));
        if (r[1].signum() == 0) return new BigDecimal(r[0], want + k).round(c).strip(want);
        return new BigDecimal(r[0].multiply(BigInteger.TEN).add(BigInteger.valueOf(signum() * o.signum())), want + k + 1).round(c);
    }
    BigDecimal divideToIntegralValue(BigDecimal o) { zero(o); int s = Math.max(scale, o.scale); return new BigDecimal(at(s).divide(o.at(s)), 0).pad(scale - o.scale); }
    private BigDecimal pad(int s) { return s > scale ? setScale(s) : strip(s); }
    BigDecimal remainder(BigDecimal o) { zero(o); int s = Math.max(scale, o.scale); return new BigDecimal(at(s).remainder(o.at(s)), s); }
    BigDecimal[] divideAndRemainder(BigDecimal o) { return new BigDecimal[] { divideToIntegralValue(o), remainder(o) }; }
    BigDecimal pow(int n) { if (n < 0 || n > 999999999) throw new ArithmeticException("Invalid operation"); return new BigDecimal(v.pow(n), scale * n); }
    BigDecimal pow(int n, MathContext c) { return pow(n).round(c); }
    BigDecimal sqrt(MathContext c) {
        if (signum() < 0) throw new ArithmeticException("Attempted square root of negative BigDecimal");
        if (signum() == 0) return new BigDecimal(BigInteger.ZERO, scale / 2);
        int k = Math.max(0, 2 * (c.prec + 2) - precision() + 2);
        if ((scale + k & 1) != 0) k++;
        BigInteger x = v.multiply(ten(k)), r = x.sqrt();
        BigDecimal d = new BigDecimal(r, (scale + k) / 2);
        if (r.multiply(r).equals(x)) return d.strip(scale / 2).round(c);
        return new BigDecimal(r.multiply(BigInteger.TEN).add(BigInteger.ONE), (scale + k) / 2 + 1).round(c);
    }
    private BigDecimal strip(long to) {
        BigInteger x = v; int s = scale; BigInteger[] r;
        while (s > to && x.signum() != 0 && (r = x.divideAndRemainder(BigInteger.TEN))[1].signum() == 0) { x = r[0]; s--; }
        return new BigDecimal(x, s);
    }
    BigDecimal stripTrailingZeros() { return signum() == 0 ? ZERO : strip(-2147483647L); }
    BigDecimal round(MathContext c) {
        int d = precision() - c.prec;
        if (c.prec == 0 || d <= 0) return this;
        BigDecimal r = new BigDecimal(div(v, ten(d), c.mode), scale - d);
        return r.precision() > c.prec ? r.round(c) : r;
    }
    BigDecimal setScale(int s) { return setScale(s, RoundingMode.UNNECESSARY); }
    BigDecimal setScale(int s, RoundingMode m) { return s >= scale ? new BigDecimal(at(s), s) : new BigDecimal(div(v, ten(scale - s), m), s); }
    BigDecimal negate() { return new BigDecimal(v.negate(), scale); }
    BigDecimal abs() { return signum() < 0 ? negate() : this; }
    BigDecimal plus() { return this; }
    BigDecimal movePointLeft(int n) { BigDecimal r = new BigDecimal(v, scale + n); return r.scale < 0 ? r.setScale(0) : r; }
    BigDecimal movePointRight(int n) { return movePointLeft(-n); }
    BigDecimal scaleByPowerOfTen(int n) { return new BigDecimal(v, scale - n); }
    BigDecimal max(BigDecimal o) { return compareTo(o) >= 0 ? this : o; }
    BigDecimal min(BigDecimal o) { return compareTo(o) <= 0 ? this : o; }
    BigDecimal ulp() { return new BigDecimal(BigInteger.ONE, scale); }
    int signum() { return v.signum(); }
    int scale() { return scale; }
    int precision() { return signum() == 0 ? 1 : v.abs().toString().length(); }
    BigInteger unscaledValue() { return v; }
    BigInteger toBigInteger() { return setScale(0, RoundingMode.DOWN).v; }
    BigInteger toBigIntegerExact() { return setScale(0).v; }
    int intValue() { return toBigInteger().intValue(); }
    long longValue() { return toBigInteger().longValue(); }
    int intValueExact() { return toBigIntegerExact().intValueExact(); }
    long longValueExact() { return toBigIntegerExact().longValueExact(); }
    double doubleValue() { return Double.parseDouble(toString()); }
    float floatValue() { return Float.parseFloat(toString()); }
    public int compareTo(BigDecimal o) { int s = Math.max(scale, o.scale); return at(s).compareTo(o.at(s)); }
    public boolean equals(Object o) { return o instanceof BigDecimal d && scale == d.scale && v.equals(d.v); }
    public int hashCode() { return 31 * v.hashCode() + scale; }
    String toPlainString() {
        String s = v.abs().toString(), m = signum() < 0 ? "-" : "";
        if (scale <= 0) return signum() == 0 ? "0" : m + s + "0".repeat(-scale);
        if (s.length() <= scale) s = "0".repeat(scale - s.length() + 1) + s;
        return m + s.substring(0, s.length() - scale) + "." + s.substring(s.length() - scale);
    }
    public String toString() {
        if (scale == 0) return v.toString();
        String s = v.abs().toString();
        long e = -(long) scale + s.length() - 1;
        if (scale > 0 && e >= -6) return toPlainString();
        return (signum() < 0 ? "-" : "") + s.charAt(0) + (s.length() > 1 ? "." + s.substring(1) : "") + (e == 0 ? "" : e > 0 ? "E+" + e : "E" + e);
    }
    String toEngineeringString() { return toString(); }
    String fixed(int n, boolean group) { String s = setScale(n, RoundingMode.HALF_UP).toPlainString(); if (group) { StringBuilder b = new StringBuilder(s); int e = n > 0 ? s.length() - n - 1 : s.length(); for (int i = e - 3; i > (s.charAt(0) == '-' ? 1 : 0); i -= 3) b.insert(i, ','); s = b.toString(); } return s; }
}

package java.text;
class ParseException extends Exception { int at; ParseException(String m, int at) { super(m); this.at = at; } int getErrorOffset() { return at; } }
class NumberFormat {
    String pre = "", post = "", negpre = "-", negpost = ""; int least = 1, few = 0, most = 3, group = 0, times = 1; RoundingMode mode = RoundingMode.HALF_EVEN; int exp = 0;
    static NumberFormat getInstance() { NumberFormat f = new DecimalFormat("#,##0.###"); return f; }
    static NumberFormat getInstance(Object l) { return getInstance(); }
    static NumberFormat getNumberInstance() { return getInstance(); }
    static NumberFormat getNumberInstance(Object l) { return getInstance(); }
    static NumberFormat getIntegerInstance() { return new DecimalFormat("#,##0"); }
    static NumberFormat getIntegerInstance(Object l) { return getIntegerInstance(); }
    static NumberFormat getPercentInstance() { return new DecimalFormat("#,##0%"); }
    static NumberFormat getPercentInstance(Object l) { return getPercentInstance(); }
    static NumberFormat getCurrencyInstance() { return new DecimalFormat("$#,##0.00"); }
    static NumberFormat getCurrencyInstance(Object l) { return getCurrencyInstance(); }
    void setMaximumFractionDigits(int n) { most = n; if (few > n) few = n; }
    void setMinimumFractionDigits(int n) { few = n; if (most < n) most = n; }
    void setMinimumIntegerDigits(int n) { least = n; }
    void setMaximumIntegerDigits(int n) {}
    void setGroupingUsed(boolean b) { group = b ? 3 : 0; }
    void setRoundingMode(RoundingMode m) { mode = m; }
    int getMaximumFractionDigits() { return most; }
    int getMinimumFractionDigits() { return few; }
    String format(Object o) {
        if (o instanceof Double d && (d.isNaN() || d.isInfinite())) return d.isNaN() ? "NaN" : (d < 0 ? negpre : "") + pre + "\u221e" + post;
        BigDecimal b = o instanceof BigDecimal x ? x : o instanceof BigInteger i ? new BigDecimal(i) : o instanceof Double d ? new BigDecimal(d * times) : o instanceof Float f ? new BigDecimal((double) f * times) : new BigDecimal(((Number) o).longValue());
        boolean neg = b.signum() < 0 || o instanceof Double z && z == 0 && 1 / z < 0;
        b = b.abs();
        if (times != 1 && !(o instanceof Double || o instanceof Float)) b = b.multiply(new BigDecimal(times));
        String tail = "";
        if (exp > 0) {
            int e = b.signum() == 0 ? 0 : b.precision() - b.scale() - least;
            b = b.movePointLeft(e).setScale(most, mode);
            if (b.precision() - b.scale() > least && b.signum() != 0) { b = b.movePointLeft(1).setScale(most, mode); e++; }
            String t = "" + Math.abs(e);
            tail = (e < 0 ? "E-" : "E") + "0".repeat(Math.max(0, exp - t.length())) + t;
        } else b = b.setScale(most, mode);
        String s = b.toPlainString(), f = "";
        int dot = s.indexOf('.');
        if (dot >= 0) { f = s.substring(dot + 1); s = s.substring(0, dot); }
        int n = f.length();
        while (n > few && f.charAt(n - 1) == '0') n--;
        f = f.substring(0, n);
        if (least == 0 && s.equals("0") && n > 0) s = "";
        while (s.length() < least) s = "0" + s;
        StringBuilder r = new StringBuilder(s);
        if (group > 0) for (int i = s.length() - group; i > 0; i -= group) r.insert(i, ',');
        if (n > 0) r.append('.').append(f);
        return (neg ? negpre + pre : pre) + r + tail + (neg && !negpost.isEmpty() ? negpost : post);
    }
    Number parse(String s) throws ParseException {
        String t = s.replace(",", "").trim();
        if (!pre.isEmpty() && t.startsWith(pre)) t = t.substring(pre.length());
        int n = 0;
        while (n < t.length() && (Character.isDigit(t.charAt(n)) || t.charAt(n) == '.' || n == 0 && t.charAt(0) == '-')) n++;
        if (n == 0) throw new ParseException("Unparseable number: \"" + s + "\"", 0);
        double d = Double.parseDouble(t.substring(0, n)) / times;
        if (d == (long) d) return (long) d;
        return d;
    }
}
class DecimalFormat extends NumberFormat {
    String pattern;
    DecimalFormat() { this("#,##0.###"); }
    DecimalFormat(String p) { applyPattern(p); }
    DecimalFormat(String p, Object symbols) { applyPattern(p); }
    void applyPattern(String p) {
        pattern = p;
        StringBuilder a = new StringBuilder(), b = new StringBuilder();
        int semi = p.indexOf(';'), comma = -1;
        String neg = semi < 0 ? null : p.substring(semi + 1);
        if (semi >= 0) p = p.substring(0, semi);
        boolean seen = false, frac = false, quote = false, end = false;
        least = few = most = 0; times = 1; exp = 0; int whole = 0;
        for (int i = 0; i < p.length(); i++) {
            char c = p.charAt(i);
            if (c == '\'') { if (i + 1 < p.length() && p.charAt(i + 1) == c) { (seen ? b : a).append(c); i++; } else quote = !quote; continue; }
            if (!quote && !end && (c == '#' || c == '0' || c == ',' || c == '.')) {
                seen = true;
                if (c == '.') frac = true;
                else if (c == ',') comma = whole;
                else if (frac) { most++; if (c == '0') few = most; }
                else { whole++; if (c == '0') least++; }
                continue;
            }
            if (!quote && seen && !end && c == 'E' && i + 1 < p.length() && p.charAt(i + 1) == '0') { while (i + 1 < p.length() && p.charAt(i + 1) == '0') { exp++; i++; } end = true; continue; }
            if (seen) end = true;
            if (!quote && c == '%') times = 100;
            if (!quote && c == '\u2030') times = 1000;
            (seen ? b : a).append(!quote && c == '\u00a4' ? '$' : c);
        }
        if (frac && least == 0 && few == 0) { if (whole > 0) least = 1; else few = 1; }
        group = comma < 0 ? 0 : whole - comma; pre = a.toString(); post = b.toString();
        if (neg != null) {
            int i = 0, j = neg.length();
            while (i < j && "#0,.".indexOf(neg.charAt(i)) < 0) i++;
            while (j > i && "#0,.".indexOf(neg.charAt(j - 1)) < 0) j--;
            negpre = neg.substring(0, i); negpost = neg.substring(j); if (!pre.isEmpty() && negpre.endsWith(pre)) negpre = negpre.substring(0, negpre.length() - pre.length());
        }
    }
    String toPattern() { return pattern; }
}
class DecimalFormatSymbols { DecimalFormatSymbols() {} DecimalFormatSymbols(Object l) {} static DecimalFormatSymbols getInstance() { return new DecimalFormatSymbols(); } static DecimalFormatSymbols getInstance(Object l) { return new DecimalFormatSymbols(); } void setDecimalSeparator(char c) {} void setGroupingSeparator(char c) {} }
