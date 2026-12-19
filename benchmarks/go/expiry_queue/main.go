// Same shape as benchmarks/core/expiry_queue.cpp: what a program pays to learn
// which of its objects are gone and to erase what it kept for them
// (runtime.AddCleanup and weak.Pointer keys, Go 1.24 and later).
//   expiry_queue <op> [n=1000000] [rounds=5]
//   watch: runtime.AddCleanup on n live objects; the calls alone, the best
//     round
//   expire: n objects with a cleanup, dropped; runtime.GC (at most three)
//     until every cleanup has run, per object (the cleanups run on Go's own
//     goroutine)
//   map_erase: n keys of a map keyed by weak.Pointer, each object with a
//     cleanup that deletes its key under a mutex (cleanups run on another
//     goroutine); the objects dropped; runtime.GC until the map is empty, per
//     entry: the collection and the erasing together, where SGCL's figure is
//     the drain alone
//   walk: a runtime.GC while n live objects each have a cleanup, per
//     object; collect_live, its control: the same objects, no cleanup
//   collect_weak: n objects each with a weak.Pointer, dropped, one
//     runtime.GC, per object
//   threads: more goroutines than cores (the hardware threads and 8) make n
//     objects in all, each with a cleanup, dropped at once, while one
//     goroutine runs runtime.GC back to back; from the start until every
//     cleanup has run, per object
//   key_tracked: a map keyed by *node, each key looked up in turn, 20 M
//     lookups
//   key_weak: a map keyed by weak.Pointer, each key's own weak pointer
//     looked up; key_weak_other: looked up by a weak pointer made again from
//     the object (weak.Make)
// idle_drain and map_sweep have no Go counterpart: Go has no queue to drain
// and no weak map.
// Prints one line: go op=<op> n=<n> ns/op=<figure> and the case's named
// fields.
package main

import (
	"fmt"
	"os"
	"runtime"
	"strconv"
	"sync"
	"sync/atomic"
	"time"
	"weak"
)

type node struct {
	value int64
	pad   int64
}

func fill(n int) []*node {
	o := make([]*node, n)
	for i := range o {
		o[i] = &node{value: int64(i)}
	}
	return o
}

func watchCase(n, rounds int) float64 {
	best := 1e300
	var calls atomic.Int64
	for r := 0; r <= rounds; r++ {
		o := fill(n)
		t0 := time.Now()
		for i := 0; i < n; i++ {
			runtime.AddCleanup(o[i], func(int) { calls.Add(1) }, i)
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
		}
		runtime.KeepAlive(o)
	}
	return best
}

func expireCase(n, rounds int) (float64, int64, int) {
	best := 1e300
	var bestCalled int64
	bestGC := 0
	for r := 0; r <= rounds; r++ {
		var calls atomic.Int64
		func() {
			o := fill(n)
			for i := 0; i < n; i++ {
				runtime.AddCleanup(o[i], func(int) { calls.Add(1) }, i)
			}
		}()
		gcs := 0
		t0 := time.Now()
		deadline := t0.Add(20 * time.Second)
		for calls.Load() < int64(n) && time.Now().Before(deadline) {
			if gcs < 3 {
				runtime.GC()
				gcs++
			} else {
				time.Sleep(100 * time.Microsecond)
			}
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
			bestCalled = calls.Load()
			bestGC = gcs
		}
	}
	return best, bestCalled, bestGC
}

func walkCase(n, rounds int, watched bool) float64 {
	o := fill(n)
	if watched {
		for i := 0; i < n; i++ {
			runtime.AddCleanup(o[i], func(int) {}, i)
		}
	}
	runtime.GC() // warms up
	best := 1e300
	for r := 0; r < rounds; r++ {
		t0 := time.Now()
		runtime.GC()
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if ns < best {
			best = ns
		}
	}
	runtime.KeepAlive(o)
	return best
}

func collectWeakCase(n, rounds int) (float64, int) {
	best := 1e300
	bestLeft := 0
	for r := 0; r <= rounds; r++ {
		var weaks []weak.Pointer[node]
		func() {
			o := fill(n)
			weaks = make([]weak.Pointer[node], n)
			for i, p := range o {
				weaks[i] = weak.Make(p)
			}
		}()
		t0 := time.Now()
		runtime.GC()
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
			bestLeft = 0
			for _, w := range weaks {
				if w.Value() != nil {
					bestLeft++
				}
			}
		}
	}
	return best, bestLeft
}

func threadsCase(n, rounds int) (float64, int, int64) {
	threads := runtime.NumCPU() + 8
	best := 1e300
	var bestRan int64
	for r := 0; r <= rounds; r++ {
		var ran atomic.Int64
		var done atomic.Bool
		t0 := time.Now()
		var wg sync.WaitGroup
		for t := 0; t < threads; t++ {
			count := n / threads
			if t < n%threads {
				count++
			}
			wg.Add(1)
			go func(count int) {
				defer wg.Done()
				for i := 0; i < count; i++ {
					p := &node{value: int64(i)}
					runtime.AddCleanup(p, func(int) { ran.Add(1) }, i)
				}
			}(count)
		}
		gcDone := make(chan struct{})
		go func() {
			for !done.Load() {
				runtime.GC()
			}
			close(gcDone)
		}()
		wg.Wait()
		deadline := t0.Add(60 * time.Second)
		for ran.Load() < int64(n) && time.Now().Before(deadline) {
			time.Sleep(50 * time.Microsecond)
		}
		done.Store(true)
		<-gcDone
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
			bestRan = ran.Load()
		}
		if ran.Load() != int64(n) {
			return ns, threads, ran.Load()
		}
	}
	return best, threads, bestRan
}

func lookupLoop[K comparable](m map[K]int64, probes []K) (float64, int) {
	n := len(probes)
	var sum int64
	missed := 0
	for _, p := range probes {
		if _, ok := m[p]; !ok {
			missed++
		}
	}
	const lookups = 20000000
	t0 := time.Now()
	k := 0
	for i := 0; i < lookups; i++ {
		if v, ok := m[probes[k]]; ok {
			sum += v
		} else {
			missed++
		}
		k++
		if k == n {
			k = 0
		}
	}
	ns := float64(time.Since(t0).Nanoseconds()) / lookups
	if sum == -1 {
		fmt.Println(sum)
	}
	return ns, missed
}

func keyTrackedCase(n int) (float64, int) {
	o := fill(n)
	m := make(map[*node]int64, n)
	for i, p := range o {
		m[p] = int64(i)
	}
	ns, missed := lookupLoop(m, o)
	runtime.KeepAlive(o)
	return ns, missed
}

func keyWeakCase(n int, other bool) (float64, int) {
	o := fill(n)
	probes := make([]weak.Pointer[node], n)
	m := make(map[weak.Pointer[node]]int64, n)
	for i, p := range o {
		key := weak.Make(p)
		if other {
			probes[i] = weak.Make(p)
		} else {
			probes[i] = key
		}
		m[key] = int64(i)
	}
	ns, missed := lookupLoop(m, probes)
	runtime.KeepAlive(o)
	return ns, missed
}

func mapEraseCase(n, rounds int) (float64, int, int) {
	best := 1e300
	bestLeft := 0
	bestGC := 0
	for r := 0; r <= rounds; r++ {
		var mu sync.Mutex
		m := make(map[weak.Pointer[node]]int64, n)
		func() {
			o := fill(n)
			for i, p := range o {
				w := weak.Make(p)
				mu.Lock()
				m[w] = int64(i)
				mu.Unlock()
				runtime.AddCleanup(p, func(key weak.Pointer[node]) {
					mu.Lock()
					delete(m, key)
					mu.Unlock()
				}, w)
			}
		}()
		size := func() int {
			mu.Lock()
			defer mu.Unlock()
			return len(m)
		}
		gcs := 0
		t0 := time.Now()
		deadline := t0.Add(20 * time.Second)
		for size() > 0 && time.Now().Before(deadline) {
			if gcs < 3 {
				runtime.GC()
				gcs++
			} else {
				time.Sleep(100 * time.Microsecond)
			}
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
			bestLeft = size()
			bestGC = gcs
		}
	}
	return best, bestLeft, bestGC
}

func main() {
	op := "watch"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	n := 1000000
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	rounds := 5
	if len(os.Args) > 3 {
		rounds, _ = strconv.Atoi(os.Args[3])
	}
	if n < 1 || rounds < 1 {
		fmt.Fprintln(os.Stderr, "usage: expiry_queue [watch|expire|map_erase|walk|collect_live|collect_weak|threads|key_tracked|key_weak|key_weak_other] [n] [rounds]")
		os.Exit(2)
	}
	switch op {
	case "watch":
		fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, watchCase(n, rounds))
	case "expire":
		ns, called, gcs := expireCase(n, rounds)
		fmt.Printf("go op=%s n=%d ns/op=%.2f called=%d collections=%d\n", op, n, ns, called, gcs)
		if called != int64(n) {
			fmt.Fprintf(os.Stderr, "expire: %d of %d cleanups ran\n", called, n)
			os.Exit(1)
		}
	case "map_erase":
		ns, left, gcs := mapEraseCase(n, rounds)
		fmt.Printf("go op=%s n=%d ns/op=%.2f left=%d collections=%d\n", op, n, ns, left, gcs)
		if left != 0 {
			fmt.Fprintf(os.Stderr, "map_erase: %d entries left\n", left)
			os.Exit(1)
		}
	case "walk", "collect_live":
		fmt.Printf("go op=%s n=%d ns/op=%.3f\n", op, n, walkCase(n, rounds, op == "walk"))
	case "threads":
		ns, threads, ran := threadsCase(n, rounds)
		fmt.Printf("go op=%s n=%d ns/op=%.2f threads=%d handed=%d\n", op, n, ns, threads, ran)
		if ran != int64(n) {
			fmt.Fprintf(os.Stderr, "threads: %d of %d cleanups ran within the deadline\n", ran, n)
			os.Exit(1)
		}
	case "collect_weak":
		ns, left := collectWeakCase(n, rounds)
		fmt.Printf("go op=%s n=%d ns/op=%.2f left=%d\n", op, n, ns, left)
	case "key_tracked", "key_weak", "key_weak_other":
		var ns float64
		var missed int
		if op == "key_tracked" {
			ns, missed = keyTrackedCase(n)
		} else {
			ns, missed = keyWeakCase(n, op == "key_weak_other")
		}
		fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, ns)
		if missed != 0 {
			fmt.Fprintf(os.Stderr, "%s: %d lookups missed a live key\n", op, missed)
			os.Exit(1)
		}
	default:
		fmt.Fprintf(os.Stderr, "expiry_queue: no Go case %s\n", op)
		os.Exit(2)
	}
}
