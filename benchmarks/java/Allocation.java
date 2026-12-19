// Allocation throughput, the shape of benchmarks/core/allocation.cpp, in
// one of two modes:
// - loop (slots 0, the default): each thread allocates n objects of `size`
//   bytes of payload keeping only the newest (stored into a slot of its
//   own, so the allocation is real);
// - slots (slots S > 0): each thread makes an array of S empty slots before
//   the timer starts (published in a static field, so it and the objects
//   stored into it escape), the threads start together, and every round
//   fills the slots in index order with new objects and then nulls them in
//   index order, until the thread has allocated n objects; the last round
//   may fill only part of the array.
//   java Allocation [threads=1] [size=32] [n=20000000] [slots=0]
// Prints ns per allocation (the slowest thread's time / n in loop mode, the
// wall time from the common start to the last join / n in slot mode), the
// same for the fill loops alone (the slowest thread's summed fill time / n;
// the whole time in loop mode) and the process CPU time.
import java.util.concurrent.CountDownLatch;

public final class Allocation {
    static final class Obj8 { long a; }
    static final class Obj32 { long a, b, c, d; }
    static final class Obj256 { long a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23, a24, a25, a26, a27, a28, a29, a30, a31; }

    static final Object[] sinks = new Object[256 * 16];   // one slot per thread, 128 bytes apart

    static void runSlots(int threads, int size, long n, int slots) throws Exception {
        Thread[] ws = new Thread[threads];
        long[] fill = new long[threads];
        var ready = new CountDownLatch(threads);
        var start = new CountDownLatch(1);
        for (int t = 0; t < threads; ++t) {
            final int id = t;
            ws[t] = new Thread(() -> {
                Object[] s = new Object[slots];
                sinks[id * 16] = s;
                ready.countDown();
                try { start.await(); } catch (InterruptedException e) { throw new RuntimeException(e); }
                long f = 0;
                for (long done = 0; done < n;) {
                    int k = (int) Math.min(slots, n - done);
                    long f0 = System.nanoTime();
                    switch (size) {
                        case 8: for (int i = 0; i < k; ++i) { var o = new Obj8(); o.a = i; s[i] = o; } break;
                        case 256: for (int i = 0; i < k; ++i) { var o = new Obj256(); o.a0 = i; s[i] = o; } break;
                        default: for (int i = 0; i < k; ++i) { var o = new Obj32(); o.a = i; s[i] = o; } break;
                    }
                    f += System.nanoTime() - f0;
                    for (int i = 0; i < k; ++i) { s[i] = null; }
                    done += k;
                }
                fill[id] = f;
            });
            ws[t].start();
        }
        ready.await();
        long t0 = System.nanoTime();
        start.countDown();
        long most = 0;
        for (int t = 0; t < threads; ++t) { ws[t].join(); most = Math.max(most, fill[t]); }
        double ns = (double) (System.nanoTime() - t0) / n;
        System.out.printf("java mode=slots slots=%d threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs%n", slots, threads, size, ns, (double) most / n, Common.cpuSeconds());
    }

    public static void main(String[] args) throws Exception {
        int threads = args.length > 0 ? Integer.parseInt(args[0]) : 1;
        int size = args.length > 1 ? Integer.parseInt(args[1]) : 32;
        long n = args.length > 2 ? Long.parseLong(args[2]) : 20_000_000L;
        int slots = args.length > 3 ? Integer.parseInt(args[3]) : 0;
        if (slots > 0) {
            runSlots(threads, size, n, slots);
            return;
        }
        Thread[] ws = new Thread[threads];
        long[] nanos = new long[threads];
        for (int t = 0; t < threads; ++t) {
            final int id = t;
            ws[t] = new Thread(() -> {
                long t0 = System.nanoTime();
                int slot = id * 16;
                switch (size) {
                    case 8: for (long i = 0; i < n; ++i) { var o = new Obj8(); o.a = i; sinks[slot] = o; } break;
                    case 256: for (long i = 0; i < n; ++i) { var o = new Obj256(); o.a0 = i; sinks[slot] = o; } break;
                    default: for (long i = 0; i < n; ++i) { var o = new Obj32(); o.a = i; sinks[slot] = o; } break;
                }
                nanos[id] = System.nanoTime() - t0;
            });
            ws[t].start();
        }
        long max = 0;
        for (int t = 0; t < threads; ++t) { ws[t].join(); max = Math.max(max, nanos[t]); }
        double ns = (double) max / n;
        System.out.printf("java mode=loop slots=0 threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs%n", threads, size, ns, ns, Common.cpuSeconds());
    }
}
