// Same shape as benchmarks/weak_ptr.cpp: the cost of a weak pointer
// (weak.Pointer, Go 1.24 and later).
//   weak_ptr [threads=1] [op=lock|copy|make|expired|churn|make_old|lock_old|
//     collect_live|collect_dying|collect_dying4|collect_small|lock_one|lock_line|
//     collect_locked|collect_locked4|find|find_large] [interval=100]
//   lock: a weak pointer to a live object dereferenced (Value)
//   expired: a weak pointer to a collected object dereferenced: the nil answer
//   copy: a weak pointer copied into a local, then tested
//   make: a weak pointer made from a strong one (weak.Make), then tested
//   churn: a new object and a weak pointer to it, each replacing the last
//   make_old: a weak pointer made to each of 262 144 objects made before two
//     collections (runtime.GC) and not touched since, then tested; new
//     objects and collections between the rounds, outside the time
//   lock_old: the first Value after collections: rounds of 262 144 objects
//     with a weak pointer each, two collections, then each dereferenced once
//   collect_live, collect_dying, collect_dying4, collect_small: one
//     runtime.GC (threads=1; the mean of 8) with 10^6 weak pointers to 10^6
//     live objects, to 10^6 objects that die in it, four each to 250 000
//     that die, and 1000 to live objects; ns/op is per collection
//   lock_one, lock_line: every goroutine dereferences one weak pointer
//     (lock_one) or one of its own (lock_line) while another runs
//     collections back to back; cycles= the collections completed meanwhile
//   collect_locked, collect_locked4: one runtime.GC (the mean of 8 after a
//     warm-up) while `threads` goroutines dereference, in a loop, random
//     ones of 80 000 or 320 000 weak pointers whose objects nothing else
//     holds, `interval` loop steps after each (100 by default); the
//     dereferences start 2 ms before
//     the collection and pause after it, while the objects that died in it
//     are replaced; ns/op per collection, died= the objects a collection
//     found unreachable, the mean
//   find, find_large: a lookup in a map keyed by weak.Pointer of 1000 or
//     100 000 live keys, each key in turn, the key made by weak.Make
//     (threads=1; sgcl: a weak_map's find)
// Prints nanoseconds per operation (make_old, lock_old: the slowest
// goroutine's summed rounds).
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
	"weak"
)

type node struct {
	v   int64
	pad [120]byte
}

const iters = 20000000

const oldBatch = 1 << 18 // make_old: objects a round

var sink [256]int64

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func expired(w weak.Pointer[node]) int64 {
	if w.Value() == nil {
		return 1
	}
	return 0
}

func main() {
	threads, op := 1, "lock"
	if len(os.Args) > 1 {
		threads, _ = strconv.Atoi(os.Args[1])
	}
	if len(os.Args) > 2 {
		op = os.Args[2]
	}
	interval := 100
	if len(os.Args) > 3 {
		interval, _ = strconv.Atoi(os.Args[3])
	}
	switch op {
	case "lock", "copy", "make", "expired", "churn", "make_old", "lock_old":
	case "collect_live", "collect_dying", "collect_dying4", "collect_small":
		fmt.Printf("go threads=1 op=%s ns/op=%.2f cpu=%.2fs\n", op, collectCase(op), cpuSeconds())
		return
	case "collect_locked", "collect_locked4":
		ns, died := lockedCase(threads, op, interval)
		fmt.Printf("go threads=%d op=%s interval=%d ns/op=%.2f died=%.0f cpu=%.2fs\n", threads, op, interval, ns, died, cpuSeconds())
		return
	case "find", "find_large":
		fmt.Printf("go threads=1 op=%s ns/op=%.2f cpu=%.2fs\n", op, findCase(op), cpuSeconds())
		return
	case "lock_one", "lock_line":
		ns, cycles := contendedCase(threads, op)
		fmt.Printf("go threads=%d op=%s ns/op=%.2f cycles=%d cpu=%.2fs\n", threads, op, ns, cycles, cpuSeconds())
		return
	default:
		fmt.Fprintln(os.Stderr, "usage: weak_ptr [threads] [lock|copy|make|expired|churn|make_old|lock_old|collect_live|collect_dying|collect_dying4|collect_small|lock_one|lock_line|collect_locked|collect_locked4|find|find_large] [interval]")
		os.Exit(2)
	}
	if threads < 1 {
		fmt.Fprintln(os.Stderr, "usage: weak_ptr [threads] [lock|copy|make|expired|churn|make_old|lock_old|collect_live|collect_dying|collect_dying4|collect_small|lock_one|lock_line|collect_locked|collect_locked4|find|find_large] [interval]")
		os.Exit(2)
	}
	var wg sync.WaitGroup
	oldNs := make([]float64, threads)
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			if op == "make_old" {
				var sum int64
				var seconds float64
				done := 0
				objects := make([]*node, oldBatch)
				for ; done+oldBatch <= iters; done += oldBatch {
					for i := range objects {
						objects[i] = &node{v: 1}
					}
					runtime.GC()
					runtime.GC()
					r0 := time.Now()
					for i := range objects {
						made := weak.Make(objects[i])
						sum += expired(made)
					}
					seconds += time.Since(r0).Seconds()
				}
				oldNs[t] = seconds * 1e9 / float64(done)
				sink[t] = sum
				return
			}
			if op == "lock_old" {
				var sum int64
				var seconds float64
				done := 0
				objects := make([]*node, oldBatch)
				weaks := make([]weak.Pointer[node], oldBatch)
				for ; done+oldBatch <= iters; done += oldBatch {
					for i := range objects {
						objects[i] = &node{v: 1}
						weaks[i] = weak.Make(objects[i])
					}
					runtime.GC()
					runtime.GC()
					r0 := time.Now()
					for i := range weaks {
						if p := weaks[i].Value(); p != nil {
							sum += p.v
						}
					}
					seconds += time.Since(r0).Seconds()
				}
				oldNs[t] = seconds * 1e9 / float64(done)
				sink[t] = sum
				return
			}
			strong := &node{v: 1}
			wk := weak.Make(strong)
			if op == "expired" {
				strong = &node{v: 1} // the first node dropped: collected below, the pointer cleared
				for i := 0; i < 10 && wk.Value() != nil; i++ {
					runtime.GC()
				}
				if wk.Value() != nil {
					fmt.Fprintln(os.Stderr, "no object expired: the numbers below are of a live one")
				}
			}
			var sum int64
			switch op {
			case "lock", "expired":
				for i := 0; i < iters; i++ {
					if p := wk.Value(); p != nil {
						sum += p.v
					}
				}
			case "copy":
				for i := 0; i < iters; i++ {
					cp := wk
					sum += expired(cp)
				}
			case "churn":
				for i := 0; i < iters; i++ {
					strong = &node{v: 1}
					wk = weak.Make(strong)
					sum += expired(wk)
				}
			case "make":
				for i := 0; i < iters; i++ {
					made := weak.Make(strong)
					sum += expired(made)
				}
			}
			sink[t] = sum + strong.v
		}(t)
	}
	wg.Wait()
	ns := time.Since(t0).Seconds() * 1e9 / iters
	if op == "make_old" || op == "lock_old" {
		ns = 0
		for _, v := range oldNs {
			ns = max(ns, v)
		}
	}
	fmt.Printf("go threads=%d op=%s ns/op=%.2f cpu=%.2fs\n", threads, op, ns, cpuSeconds())
}

// collect_*: one runtime.GC with weak pointers held, the mean of 8 (a
// warm-up first)
func collectCase(op string) float64 {
	objects, per, keep := 1000000, 1, true
	switch op {
	case "collect_dying":
		keep = false
	case "collect_dying4":
		objects, per, keep = 250000, 4, false
	case "collect_small":
		objects = 1000
	}
	var seconds float64
	expiredCount, total := 0, 0
	for round := 0; round < 9; round++ {
		live := make([]*node, 0, objects)
		weaks := make([]weak.Pointer[node], 0, objects*per)
		for i := 0; i < objects; i++ {
			n := &node{v: 1}
			for k := 0; k < per; k++ {
				weaks = append(weaks, weak.Make(n))
			}
			if keep {
				live = append(live, n)
			}
		}
		t0 := time.Now()
		runtime.GC()
		if round > 0 {
			seconds += time.Since(t0).Seconds()
		}
		expiredCount, total = 0, len(weaks)
		for _, w := range weaks {
			if w.Value() == nil {
				expiredCount++
			}
		}
		runtime.KeepAlive(live)
	}
	if (keep && expiredCount != 0) || (!keep && expiredCount != total) {
		fmt.Fprintf(os.Stderr, "%s: %d of %d weak pointers expired, not what the case claims\n", op, expiredCount, total)
	}
	return seconds * 1e9 / 8
}

// lock_one, lock_line: the goroutines dereference while another runs
// collections back to back
func contendedCase(threads int, op string) (float64, uint32) {
	n := iters
	count := threads
	if op == "lock_one" {
		count = 1
	}
	objects := make([]*node, count)
	weaks := make([]weak.Pointer[node], count)
	for i := range objects {
		objects[i] = &node{v: 1}
		weaks[i] = weak.Make(objects[i])
	}
	var ms runtime.MemStats
	runtime.ReadMemStats(&ms)
	before := ms.NumGC
	var stop sync.WaitGroup
	quit := make(chan struct{})
	stop.Add(1)
	go func() {
		defer stop.Done()
		for {
			select {
			case <-quit:
				return
			default:
				runtime.GC()
			}
		}
	}()
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			w := weaks[0]
			if op == "lock_line" {
				w = weaks[t]
			}
			var sum int64
			for i := 0; i < n; i++ {
				if p := w.Value(); p != nil {
					sum += p.v
				}
			}
			sink[t%len(sink)] = sum
		}(t)
	}
	wg.Wait()
	ns := time.Since(t0).Seconds() * 1e9 / float64(n)
	close(quit)
	stop.Wait()
	runtime.ReadMemStats(&ms)
	runtime.KeepAlive(objects)
	return ns, ms.NumGC - before
}

// collect_locked, collect_locked4: the objects held by the weak pointers
// alone; the goroutines pause (run down, every one out of its stretch) while
// the dead ones are replaced
func refill(weaks []weak.Pointer[node]) int {
	made := 0
	for i := range weaks {
		if weaks[i].Value() == nil {
			weaks[i] = weak.Make(&node{v: 1})
			made++
		}
	}
	return made
}

func findCase(op string) float64 {
	keys := 1000
	if op == "find_large" {
		keys = 100000
	}
	objects := make([]*node, keys)
	m := make(map[weak.Pointer[node]]int64, keys)
	for i := range objects {
		objects[i] = &node{v: 1}
		m[weak.Make(objects[i])] = int64(i)
	}
	runtime.GC()
	var sum, missed int64
	for i := range objects { // warm-up
		if _, ok := m[weak.Make(objects[i])]; !ok {
			missed++
		}
	}
	t0 := time.Now()
	for i, k := 0, 0; i < iters; i++ {
		if v, ok := m[weak.Make(objects[k])]; ok {
			sum += v
		} else {
			missed++
		}
		k++
		if k == keys {
			k = 0
		}
	}
	ns := time.Since(t0).Seconds() * 1e9 / float64(iters)
	sink[0] = sum
	if missed != 0 {
		fmt.Fprintf(os.Stderr, "%s: %d lookups missed a live key\n", op, missed)
	}
	runtime.KeepAlive(objects)
	return ns
}

func lockedCase(threads int, op string, work int) (float64, float64) {
	objects := 80000
	if op == "collect_locked4" {
		objects = 320000
	}
	weaks := make([]weak.Pointer[node], objects)
	refill(weaks)
	var run, stop atomic.Bool
	var active atomic.Int32
	var wg sync.WaitGroup
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			x := uint64(0x9e3779b97f4a7c15) * uint64(t+1)
			var sum, spin int64
			for !stop.Load() {
				active.Add(1)
				if !run.Load() {
					active.Add(-1)
					runtime.Gosched()
					continue
				}
				for run.Load() {
					for k := 0; k < 64; k++ {
						x ^= x << 13
						x ^= x >> 7
						x ^= x << 17
						if p := weaks[x%uint64(objects)].Value(); p != nil {
							sum += p.v
						}
						for w := 0; w < work; w++ { // the program's work with what it dereferenced
							spin++
						}
					}
				}
				active.Add(-1)
			}
			sink[t%len(sink)] = sum + spin
		}(t)
	}
	var seconds float64
	diedSum := 0
	for round := 0; round < 9; round++ {
		run.Store(true)
		time.Sleep(2 * time.Millisecond)
		t0 := time.Now()
		runtime.GC()
		s := time.Since(t0).Seconds()
		run.Store(false)
		for active.Load() != 0 {
			runtime.Gosched()
		}
		made := refill(weaks)
		if round > 0 {
			seconds += s
			diedSum += made
		}
	}
	stop.Store(true)
	wg.Wait()
	return seconds * 1e9 / 8, float64(diedSum) / 8
}
