// Same shape as benchmarks/containers/node_lifetime.cpp, for Go's map (the
// equivalent of sgcl::map; Go has no list, set or sorted map in its
// standard library that the cases compare with): what an insertion, an
// erase, a clear, a drop and a churn cost on the mutator, and what one
// runtime.GC() right after costs per element.
//   node_lifetime <op> [n=1000000]
// op: insert, erase (by key, shuffled), clear (clear(m): the buckets kept),
// destroy (the map dropped), churn (1000 kept, n times one in, the oldest
// out). Prints op_ns, collect_ns, total_ns per element, wall, CPU and the
// peak RSS.
package main

import (
	"fmt"
	"math/rand"
	"os"
	"runtime"
	"strconv"
	"syscall"
	"time"
)

type val struct {
	v int64
}

func shuffled(n int64, seed int64) []int64 {
	k := make([]int64, n)
	for i := range k {
		k[i] = int64(i)
	}
	r := rand.New(rand.NewSource(seed))
	r.Shuffle(len(k), func(i, j int) { k[i], k[j] = k[j], k[i] })
	return k
}

func collect() time.Duration {
	t0 := time.Now()
	runtime.GC()
	return time.Since(t0)
}

func main() {
	op := "insert"
	n := int64(1000000)
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	runtime.GC()
	start := time.Now()
	var opTime, collectTime time.Duration
	elements := int64(0)
	keys := shuffled(n, 1)
	var keep map[int64]val
	switch op {
	case "insert":
		m := map[int64]val{}
		t0 := time.Now()
		for _, k := range keys {
			m[k] = val{k}
		}
		opTime = time.Since(t0)
		elements = n
		m = nil
		collectTime = collect()
	case "erase":
		m := map[int64]val{}
		for _, k := range keys {
			m[k] = val{k}
		}
		runtime.GC()
		order := shuffled(n, 2)
		t0 := time.Now()
		for _, k := range order {
			delete(m, k)
		}
		opTime = time.Since(t0)
		elements = n
		keep = m
		collectTime = collect()
	case "clear", "destroy":
		reps := 2000000 / n
		if reps < 1 {
			reps = 1
		}
		since := int64(0)
		for r := int64(0); r < reps; r++ {
			m := map[int64]val{}
			for _, k := range keys {
				m[k] = val{k}
			}
			t0 := time.Now()
			if op == "clear" {
				clear(m)
				keep = m
			} else {
				m = nil
				keep = nil
			}
			opTime += time.Since(t0)
			elements += n
			since += n
			if since >= 1000000 || r+1 == reps {
				keep = nil
				collectTime += collect()
				since = 0
			}
		}
	case "churn":
		m := map[int64]val{}
		const window = 1000
		for k := int64(0); k < window; k++ {
			m[k] = val{k}
		}
		t0 := time.Now()
		for k := int64(window); k < window+n; k++ {
			m[k] = val{k}
			delete(m, k-window)
		}
		opTime = time.Since(t0)
		elements = n
		keep = m
		collectTime = collect()
	default:
		fmt.Fprintln(os.Stderr, "unknown op", op)
		os.Exit(2)
	}
	_ = keep
	wall := time.Since(start)
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	cpu := time.Duration(ru.Utime.Nano() + ru.Stime.Nano())
	opNs := float64(opTime.Nanoseconds()) / float64(elements)
	collectNs := float64(collectTime.Nanoseconds()) / float64(elements)
	fmt.Printf("go-map %s n=%d op_ns=%.2f collect_ns=%.2f total_ns=%.2f wall=%.2fs cpu=%.2fs rss=%.1fMB\n", op, n, opNs, collectNs, opNs+collectNs, wall.Seconds(), cpu.Seconds(), float64(ru.Maxrss)/1048576.0)
}
