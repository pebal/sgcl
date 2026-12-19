// Same shape as benchmarks/core/allocation.cpp:
//
//	allocation [threads=1] [size=32] [n=50000000] [slots=0]
//
// in one of two modes:
//   - loop (slots 0, the default): each goroutine allocates n objects of
//     `size` bytes keeping only the newest (the store into a package variable
//     keeps the object on the heap and goes through Go's barrier);
//   - slots (slots S > 0): each goroutine makes a slice of S nil pointers
//     before the timer starts, the goroutines start together, and every round
//     fills the slots in index order with new objects (stored into the slice,
//     so they escape to the heap) and then nils them in index order, until the
//     goroutine has allocated n objects; the last round may fill only part of
//     the slice.
//
// Prints ns per allocation (wall time / n), the same for the fill loops
// alone (the slowest goroutine's summed fill time / n; the whole time in
// loop mode) and the process CPU time.
package main

import (
	"fmt"
	"os"
	"runtime"
	"strconv"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

type obj8 struct{ b [8]byte }
type obj32 struct{ b [32]byte }
type obj256 struct{ b [256]byte }

// one slot per goroutine, 128 B apart: no false sharing between them
type slot struct {
	p8   *obj8
	p32  *obj32
	p256 *obj256
	pad  [13]uintptr
}

var sinks [256]slot

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

// Slot mode for objects of type T: returns ns per allocation and per
// allocation in the fill loops
func runSlots[T any](threads int, n int64, slots int) (float64, float64) {
	var wg sync.WaitGroup
	var ready atomic.Int64
	var start atomic.Bool
	fill := make([]time.Duration, threads)
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			s := make([]*T, slots)
			ready.Add(1)
			for !start.Load() {
				runtime.Gosched()
			}
			var f time.Duration
			for done := int64(0); done < n; {
				k := min(int64(slots), n-done)
				f0 := time.Now()
				for i := int64(0); i < k; i++ {
					s[i] = new(T)
				}
				f += time.Since(f0)
				for i := int64(0); i < k; i++ {
					s[i] = nil
				}
				done += k
			}
			fill[t] = f
		}(t)
	}
	for ready.Load() < int64(threads) {
		runtime.Gosched()
	}
	t0 := time.Now()
	start.Store(true)
	wg.Wait()
	ns := time.Since(t0).Seconds() * 1e9 / float64(n)
	var most time.Duration
	for _, f := range fill {
		most = max(most, f)
	}
	return ns, most.Seconds() * 1e9 / float64(n)
}

func main() {
	threads, size, n, slots := 1, 32, int64(50000000), 0
	if len(os.Args) > 1 {
		threads, _ = strconv.Atoi(os.Args[1])
	}
	if len(os.Args) > 2 {
		size, _ = strconv.Atoi(os.Args[2])
	}
	if len(os.Args) > 3 {
		n, _ = strconv.ParseInt(os.Args[3], 10, 64)
	}
	if len(os.Args) > 4 {
		slots, _ = strconv.Atoi(os.Args[4])
	}
	if slots > 0 {
		var ns, fillNs float64
		switch size {
		case 8:
			ns, fillNs = runSlots[obj8](threads, n, slots)
		case 256:
			ns, fillNs = runSlots[obj256](threads, n, slots)
		default:
			ns, fillNs = runSlots[obj32](threads, n, slots)
		}
		fmt.Printf("go mode=slots slots=%d threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs\n", slots, threads, size, ns, fillNs, cpuSeconds())
		return
	}
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			s := &sinks[t]
			switch size {
			case 8:
				for i := int64(0); i < n; i++ {
					s.p8 = &obj8{}
				}
			case 256:
				for i := int64(0); i < n; i++ {
					s.p256 = &obj256{}
				}
			default:
				for i := int64(0); i < n; i++ {
					s.p32 = &obj32{}
				}
			}
		}(t)
	}
	wg.Wait()
	ns := time.Since(t0).Seconds() * 1e9 / float64(n)
	fmt.Printf("go mode=loop slots=0 threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs\n", threads, size, ns, ns, cpuSeconds())
}
