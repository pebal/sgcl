// The other side of benchmarks/time/time.cpp's period cases: java.time's
// Period, Duration, LocalDate and ZonedDateTime, which hold what
// time::period holds (Go's standard library has no period).
//   java Periods <case>
//   period_parse    Period.parse("P1Y2M10D") and Duration.parse("PT2H30M"): the
//                   text "P1Y2M10DT2H30M" of time::period in its two halves
//   period_format   the two toString()s
//   period_between  Period.between of two dates of 4096 drawn pairs
//   period_plus     LocalDate.plus(Period) over 4096 dates
//   period_zoned    ZonedDateTime.plus(Period.of(0, 1, 1)) in Europe/Warsaw over 4096 instants
// Prints "time <case> variant=java-zgc ns/op=..."; two seconds after a warm-up.
import java.time.*;

public final class Periods {
    static long sink;
    static long seed = 1;

    static long splitmix() {
        seed += 0x9e3779b97f4a7c15L;
        long z = seed;
        z = (z ^ (z >>> 30)) * 0xbf58476d1ce4e5b9L;
        z = (z ^ (z >>> 27)) * 0x94d049bb133111ebL;
        return z ^ (z >>> 31);
    }

    interface Op { long run(int i); }

    static double measure(Op f, double seconds) {
        long calls = 0, acc = 0;
        long t0 = System.nanoTime();
        int i = 0;
        double wall;
        do {
            for (int k = 0; k < 1024; ++k) acc += f.run(i++ & 4095);
            calls += 1024;
            wall = (System.nanoTime() - t0) / 1e9;
        } while (wall < seconds);
        sink += acc;
        return wall * 1e9 / calls;
    }

    public static void main(String[] args) {
        String what = args[0];
        LocalDate[] a = new LocalDate[4096], b = new LocalDate[4096];
        ZonedDateTime[] z = new ZonedDateTime[4096];
        ZoneId warsaw = ZoneId.of("Europe/Warsaw");
        for (int k = 0; k < 4096; ++k) {
            long d = Long.remainderUnsigned(splitmix(), 40000) - 20000;
            a[k] = LocalDate.ofEpochDay(d);
            b[k] = LocalDate.ofEpochDay(d + Long.remainderUnsigned(splitmix(), 4000));
            z[k] = Instant.ofEpochSecond(946684800L + Long.remainderUnsigned(splitmix(), 1577836800L)).atZone(warsaw);
        }
        Period p = Period.of(1, 2, 10);
        Duration t = Duration.ofMinutes(150);
        Op f;
        switch (what) {
            case "period_parse": f = i -> Period.parse("P1Y2M10D").getDays() + Duration.parse("PT2H30M").getSeconds(); break;
            case "period_format": f = i -> p.toString().length() + t.toString().length(); break;
            case "period_between": f = i -> Period.between(a[i], b[i]).getDays(); break;
            case "period_plus": f = i -> a[i].plus(p).toEpochDay(); break;
            case "period_zoned": f = i -> z[i].plus(Period.of(0, 1, 1)).toEpochSecond(); break;
            default: System.err.println("unknown case " + what); System.exit(2); return;
        }
        measure(f, 0.5);
        double ns = measure(f, 2.0);
        System.out.printf("time %s variant=java-zgc ns/op=%.2f%n", what, ns);
    }
}
