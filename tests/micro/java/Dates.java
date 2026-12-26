import java.time.*;
import java.time.format.*;
import java.time.temporal.ChronoUnit;
import java.util.*;

public class Dates {
    enum Level { LOW(1), MID(5), HIGH(10); final int w; Level(int w) { this.w = w; } Level next() { return values()[(ordinal() + 1) % values().length]; } static Level of(int w) { for (Level l : values()) if (l.w >= w) return l; throw new IllegalArgumentException("no level " + w); } }
    public static void main(String[] args) {
        LocalDate d = LocalDate.of(2024, 2, 28); System.out.println(d.plusDays(2) + " " + d.isLeapYear() + " " + d.getDayOfWeek() + " " + d.getDayOfYear() + " " + d.lengthOfMonth() + " " + d.getMonth() + " " + d.getMonthValue());
        System.out.println(d.plusMonths(1).minusYears(1) + " " + d.withDayOfMonth(1) + " " + d.isBefore(LocalDate.of(2024, 3, 1)) + " " + d.compareTo(LocalDate.of(2024, 3, 1)) + " " + d.equals(LocalDate.parse("2024-02-28")) + " " + LocalDate.of(2023, 1, 31).plusMonths(1));
        LocalDate e = LocalDate.of(2025, Month.DECEMBER, 24); System.out.println(ChronoUnit.DAYS.between(d, e) + " " + Period.between(d, e) + " " + d.until(e, ChronoUnit.WEEKS) + " " + Period.between(d, e).getYears());
        LocalTime t = LocalTime.of(23, 15, 30); System.out.println(t.plusMinutes(50) + " " + t.getHour() + " " + t.toSecondOfDay() + " " + LocalTime.of(8, 0) + " " + LocalTime.MIDNIGHT + " " + t.isAfter(LocalTime.NOON));
        LocalDateTime dt = LocalDateTime.of(2024, 12, 31, 23, 59, 59); System.out.println(dt + " " + dt.plusSeconds(1) + " " + dt.toLocalDate() + " " + dt.toLocalTime() + " " + LocalDateTime.parse("2024-01-02T03:04:05").getMinute());
        DateTimeFormatter f = DateTimeFormatter.ofPattern("dd/MM/yyyy HH:mm:ss"); System.out.println(dt.format(f) + " | " + f.format(dt) + " | " + LocalDateTime.parse("01/02/2023 10:20:30", f) + " | " + d.format(DateTimeFormatter.ofPattern("EEE, d MMM yyyy")) + " | " + d.format(DateTimeFormatter.ofPattern("EEEE MMMM dd, yy")) + " | " + dt.format(DateTimeFormatter.ofPattern("hh:mm a")) + " | " + d.format(DateTimeFormatter.ISO_DATE));
        Duration du = Duration.ofMinutes(135); System.out.println(du + " " + du.toHours() + " " + du.toMinutesPart() + " " + Duration.between(LocalTime.of(9, 0), LocalTime.of(17, 30)) + " " + Duration.ofSeconds(3661).plusMillis(5) + " " + Duration.ofDays(2).toHours() + " " + Duration.ZERO);
        try { LocalDate.of(2023, 2, 29); } catch (DateTimeException x) { System.out.println(x.getMessage()); } try { LocalDate.parse("2023/01/01"); } catch (DateTimeParseException x) { System.out.println(x.getMessage()); } try { LocalDate.of(2023, 13, 1); } catch (DateTimeException x) { System.out.println(x.getMessage()); }
        System.out.println(DayOfWeek.MONDAY.plus(3) + " " + Month.of(2) + " " + Month.JANUARY.minus(1) + " " + Year.isLeap(1900) + " " + YearMonth.of(2024, 2).lengthOfMonth() + " " + DayOfWeek.SUNDAY.getValue());
        System.out.println(Instant.ofEpochSecond(0) + " " + Instant.ofEpochMilli(1700000000123L) + " " + LocalDate.ofEpochDay(20000) + " " + LocalDate.of(1970, 1, 10).toEpochDay());
        List<LocalDate> l = new ArrayList<>(List.of(e, d, LocalDate.EPOCH)); Collections.sort(l); System.out.println(l + " " + l.stream().max(Comparator.naturalOrder()).get()); Map<LocalDate, String> m = new HashMap<>(); m.put(LocalDate.of(2024, 2, 28), "x"); System.out.println(m.get(d));
        System.out.println(Level.MID.next() + " " + Level.HIGH.next() + " " + Level.of(3) + " " + Level.valueOf("LOW").w + " " + Level.HIGH.compareTo(Level.LOW) + " " + EnumSet.range(Level.LOW, Level.MID) + " " + EnumSet.complementOf(EnumSet.of(Level.MID))); try { Level.valueOf("NONE"); } catch (IllegalArgumentException x) { System.out.println(x.getMessage()); } EnumMap<Level, Integer> em = new EnumMap<>(Level.class); em.put(Level.HIGH, 1); em.put(Level.LOW, 2); System.out.println(em);
        System.out.println(String.format("%5d|%-5d|%05d|%,d|%+d|%x|%X|%o|%e|%.3f|%10.2f|%-10s|%S|%c|%b|%%|%n", 42, 42, 42, 1234567, 5, 255, 255, 8, 12345.678, 3.14159, 2.5, "hi", "up", 'c', true).trim()); System.out.println(String.format("%s %s %2$s %1$s", "a", "b") + String.format("%08.3f|%(d|% d|%#x|%h", 3.14159, -5, 5, 255, "hi")); System.out.println(String.join(", ", new TreeSet<>(Arrays.asList("z", "y", "x"))) + " " + "%d%%".formatted(50));
        Object[] objs = { 1, 2L, 3.0f, 4.0, 'c', "s", true, null, new int[0].length, d }; for (Object o : objs) System.out.print(switch (o) { case null -> "null"; case Integer i when i > 0 -> "int>0"; case Integer i -> "int"; case Long g -> "long"; case Float g -> "float"; case Double g -> "double"; case Character c -> "char"; case String s -> "str"; case Boolean b -> "bool"; default -> o.getClass().getSimpleName(); } + " "); System.out.println();
    }
}
