// Same shape as benchmarks/core/weak_map.cpp: the cost of a map keyed by
// objects it does not keep alive. Go's library has no weak map; the program
// builds the same work from a map keyed by weak.Pointer and runtime.AddCleanup
// (Go 1.24 and later): each inserted object gets a cleanup that hands its key
// to the map's owner through a list under a mutex (cleanups run on Go's own
// goroutine), and every call that changes the map first erases the entries
// of at most 8 keys of that list (the bound of sgcl's map); an erasure stops
// the object's cleanup (runtime.Cleanup.Stop), which sgcl cannot do.
//   weak_map <op> [n=1000000] [rounds=5]
//   insert, find, erase_insert, churn, bytes, cycle, purge, sweep: as in
//   benchmarks/core/weak_map.cpp (cycle: runtime.GC, which has no young
//   cycle: young_ns=0; bytes: runtime.MemStats.HeapAlloc after collections)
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

type entry struct {
	value   int64
	cleanup runtime.Cleanup
}

const purgeBound = 8

type weakMap struct {
	m     map[weak.Pointer[node]]entry
	mu    sync.Mutex
	dead  []weak.Pointer[node]
	deadN atomic.Int64
}

func newWeakMap() *weakMap {
	return &weakMap{m: make(map[weak.Pointer[node]]entry)}
}

func (w *weakMap) died(k weak.Pointer[node]) {
	w.mu.Lock()
	w.dead = append(w.dead, k)
	w.mu.Unlock()
	w.deadN.Add(1)
}

// at most `bound` dead keys taken, their entries erased
func (w *weakMap) purge(bound int) int {
	if w.deadN.Load() == 0 {
		return 0
	}
	w.mu.Lock()
	take := len(w.dead)
	if bound > 0 && take > bound {
		take = bound
	}
	keys := w.dead[len(w.dead)-take:]
	w.dead = w.dead[:len(w.dead)-take]
	w.mu.Unlock()
	w.deadN.Add(int64(-take))
	erased := 0
	for _, k := range keys {
		if _, ok := w.m[k]; ok {
			delete(w.m, k)
			erased++
		}
	}
	return erased
}

func (w *weakMap) set(p *node, v int64) {
	w.purge(purgeBound)
	k := weak.Make(p)
	if e, ok := w.m[k]; ok {
		e.value = v
		w.m[k] = e
		return
	}
	c := runtime.AddCleanup(p, w.died, k)
	w.m[k] = entry{value: v, cleanup: c}
}

func (w *weakMap) find(p *node) (int64, bool) {
	e, ok := w.m[weak.Make(p)]
	return e.value, ok
}

func (w *weakMap) erase(p *node) {
	k := weak.Make(p)
	if e, ok := w.m[k]; ok {
		e.cleanup.Stop()
		delete(w.m, k)
	}
	w.purge(purgeBound)
}

func fill(n int) []*node {
	o := make([]*node, n)
	for i := range o {
		o[i] = &node{value: int64(i)}
	}
	return o
}

func insertCase(n, rounds int) float64 {
	o := fill(n)
	best := 1e300
	for r := 0; r <= rounds; r++ {
		w := newWeakMap()
		t0 := time.Now()
		for i := 0; i < n; i++ {
			w.set(o[i], int64(i))
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(n)
		if r > 0 && ns < best {
			best = ns
		}
		for i := 0; i < n; i++ { // the cleanups stopped: the next round's objects are the same
			w.erase(o[i])
		}
	}
	runtime.KeepAlive(o)
	return best
}

func findCase(n int) float64 {
	o := fill(n)
	w := newWeakMap()
	for i := 0; i < n; i++ {
		w.set(o[i], int64(i))
	}
	runtime.GC()
	var sum int64
	missed := 0
	for i := 0; i < n; i++ {
		if _, ok := w.find(o[i]); !ok {
			missed++
		}
	}
	const lookups = 20_000_000
	t0 := time.Now()
	for i, k := 0, 0; i < lookups; i++ {
		if v, ok := w.find(o[k]); ok {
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
	if missed > 0 {
		fmt.Fprintf(os.Stderr, "find: %d lookups missed a live key\n", missed)
		os.Exit(1)
	}
	runtime.KeepAlive(sum)
	return ns
}

func eraseInsertCase(n int) float64 {
	o := fill(n)
	w := newWeakMap()
	for i := 0; i < n; i++ {
		w.set(o[i], int64(i))
	}
	for i := 0; i < n; i++ {
		w.erase(o[i])
		w.set(o[i], int64(i))
	}
	const pairs = 10_000_000
	t0 := time.Now()
	for i, k := 0, 0; i < pairs; i++ {
		w.erase(o[k])
		w.set(o[k], int64(i))
		k++
		if k == n {
			k = 0
		}
	}
	ns := float64(time.Since(t0).Nanoseconds()) / pairs
	if len(w.m) != n {
		fmt.Fprintf(os.Stderr, "erase_insert: %d entries of %d\n", len(w.m), n)
		os.Exit(1)
	}
	runtime.KeepAlive(o)
	return ns
}

func churnCase(n int) (float64, int, uint32) {
	const steps = 4_000_000
	window := make([]*node, n)
	w := newWeakMap()
	for i := 0; i < n; i++ {
		window[i] = &node{value: int64(i)}
		w.set(window[i], int64(i))
	}
	held := 0
	var ms runtime.MemStats
	runtime.ReadMemStats(&ms)
	gc0 := ms.NumGC
	t0 := time.Now()
	for step, at := 0, 0; step < steps; step++ {
		object := &node{value: int64(step)}
		w.set(object, int64(step))
		window[at] = object
		at++
		if at == n {
			at = 0
		}
		if step&1023 == 0 && len(w.m) > held {
			held = len(w.m)
		}
	}
	ns := float64(time.Since(t0).Nanoseconds()) / steps
	runtime.ReadMemStats(&ms)
	return ns, held, ms.NumGC - gc0
}

func heapAlloc() uint64 {
	for i := 0; i < 3; i++ {
		runtime.GC()
	}
	var ms runtime.MemStats
	runtime.ReadMemStats(&ms)
	return ms.HeapAlloc
}

func bytesCase(n int) float64 {
	o := fill(n)
	without := heapAlloc()
	w := newWeakMap()
	for i := 0; i < n; i++ {
		w.set(o[i], int64(i))
	}
	with := heapAlloc()
	runtime.KeepAlive(o)
	runtime.KeepAlive(w)
	return (float64(with) - float64(without)) / float64(n)
}

func cycleCase(n, rounds int) float64 {
	o := fill(n)
	w := newWeakMap()
	for i := 0; i < n; i++ {
		w.set(o[i], int64(i))
	}
	runtime.GC()
	best := 1e300
	for r := 0; r < rounds; r++ {
		t0 := time.Now()
		runtime.GC()
		ns := float64(time.Since(t0).Nanoseconds())
		if ns < best {
			best = ns
		}
	}
	runtime.KeepAlive(o)
	runtime.KeepAlive(w)
	return best
}

// n entries whose objects the slice holds until the end, as in sgcl's case
func dropFill(w *weakMap, n int) {
	o := fill(n)
	for i := 0; i < n; i++ {
		w.set(o[i], int64(i))
	}
	runtime.KeepAlive(o)
}

func purgeCase(n int, sweep, few bool) (float64, int, float64, float64) {
	w := newWeakMap()
	held := &node{value: -1}
	w.set(held, -1)
	var live []*node
	if few { // n live entries beside the n / 100 dead ones
		live = fill(n)
		for i := 0; i < n; i++ {
			w.set(live[i], int64(i))
		}
		n /= 100
	}
	dropFill(w, n)
	deadline := time.Now().Add(20 * time.Second)
	for gcs := 0; w.deadN.Load() < int64(n) && time.Now().Before(deadline); gcs++ {
		if gcs < 3 {
			runtime.GC()
		} else {
			time.Sleep(100 * time.Microsecond)
		}
	}
	dead := len(w.m) - 1 - len(live)
	calls := 0
	first, most := 0.0, 0.0
	t0 := time.Now()
	if sweep {
		calls = w.purge(0)
	} else {
		for len(w.m) > 1+len(live) && calls < 4*n+16 {
			c0 := time.Now()
			w.set(held, int64(calls))
			ns := float64(time.Since(c0).Nanoseconds())
			if calls == 0 {
				first = ns
			}
			if ns > most {
				most = ns
			}
			calls++
		}
	}
	ns := float64(time.Since(t0).Nanoseconds()) / float64(max(dead, 1))
	if len(w.m) != 1+len(live) {
		fmt.Fprintf(os.Stderr, "purge: %d entries left\n", len(w.m))
	}
	runtime.KeepAlive(held)
	runtime.KeepAlive(live)
	return ns, calls, first, most
}

func main() {
	op := "insert"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	n, rounds := 1_000_000, 5
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	if len(os.Args) > 3 {
		rounds, _ = strconv.Atoi(os.Args[3])
	}
	usage := "usage: weak_map [insert|find|erase_insert|churn|bytes|cycle|purge|sweep|sweep_few] [n] [rounds]"
	if n < 1 || rounds < 1 {
		fmt.Fprintln(os.Stderr, usage)
		os.Exit(2)
	}
	switch op {
	case "insert":
		fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, insertCase(n, rounds))
	case "find":
		fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, findCase(n))
	case "erase_insert":
		fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, eraseInsertCase(n))
	case "churn":
		ns, held, gcs := churnCase(n)
		fmt.Printf("go op=%s n=%d ns/op=%.2f held=%d cycles=%d\n", op, n, ns, held, gcs)
	case "bytes":
		b := bytesCase(n)
		fmt.Printf("go op=%s n=%d ns/op=%.2f bytes/entry=%.1f\n", op, n, b, b)
	case "cycle":
		fmt.Printf("go op=%s n=%d ns/op=%.0f young_ns=0\n", op, n, cycleCase(n, rounds))
	case "purge", "sweep", "sweep_few":
		ns, calls, first, most := purgeCase(n, op != "purge", op == "sweep_few")
		fmt.Printf("go op=%s n=%d ns/op=%.2f calls=%d first_ns=%.0f most_ns=%.0f\n", op, n, ns, calls, first, most)
	default:
		fmt.Fprintln(os.Stderr, usage)
		os.Exit(2)
	}
}
