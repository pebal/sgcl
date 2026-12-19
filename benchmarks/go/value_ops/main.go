// Same shape as benchmarks/core/value_ops.cpp's sorted and records cases:
// the entries of a map in the order of their keys, as Go's own encoders
// walk a map (encoding/json sorts a map's keys): the keys gathered, sorted,
// and each value read by its key.
//
//	value_ops [op=sorted] [n=1000] [count] [writers=cores]
//
// ops: sorted (a map[string]int64 of n entries, keys "k" and seven digits),
// records (a map[string]Record, each record's integer read): nanoseconds per
// walk; concurrent (a sync.Map of about n int64 keys that as many goroutines
// as the machine has cores (or the fourth argument says) change all the while, a Store or a Delete of a key
// in [0, 2n) each step, walked by Range): nanoseconds per element of n.
package main

import (
	"fmt"
	"os"
	"runtime"
	"slices"
	"strconv"
	"sync"
	"sync/atomic"
	"time"
)

type Record struct {
	ID    int64
	Name  string
	Parts []int64
}

func keyOf(i int) string {
	return fmt.Sprintf("k%07d", (i*7919)%10000000)
}

var sink int64

func walk[V any](m map[string]V, value func(V) int64) int64 {
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	slices.Sort(keys)
	var sum int64
	for _, k := range keys {
		sum += value(m[k]) + int64(len(k))
	}
	return sum
}

func main() {
	op := "sorted"
	n := 1000
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	if n < 1 {
		fmt.Fprintln(os.Stderr, "usage: value_ops <sorted|records|concurrent> [n >= 1] [count]")
		os.Exit(2)
	}
	count := 20000000 / (n * 20)
	if count < 1 {
		count = 1
	}
	if len(os.Args) > 3 {
		count, _ = strconv.Atoi(os.Args[3])
	}
	var run func()
	switch op {
	case "sorted":
		m := make(map[string]int64, n)
		for i := 0; i < n; i++ {
			m[keyOf(i)] = int64(i)
		}
		if len(m) != n {
			fmt.Fprintln(os.Stderr, "value_ops: the keys are not distinct")
			os.Exit(1)
		}
		run = func() { sink = walk(m, func(v int64) int64 { return v }) }
	case "records":
		m := make(map[string]Record, n)
		for i := 0; i < n; i++ {
			m[keyOf(i)] = Record{ID: int64(i), Name: "name", Parts: []int64{1, 2, 3}}
		}
		run = func() { sink = walk(m, func(v Record) int64 { return v.ID }) }
	case "concurrent":
		var m sync.Map
		for i := 0; i < n; i++ {
			m.Store(int64(2*i), struct{}{})
		}
		var stop atomic.Bool
		var wg sync.WaitGroup
		writers := runtime.NumCPU()
		if len(os.Args) > 4 {
			writers, _ = strconv.Atoi(os.Args[4])
		}
		for t := 0; t < writers; t++ {
			wg.Add(1)
			go func(t int) {
				defer wg.Done()
				x := uint64(0x9e3779b97f4a7c15) * uint64(t+1)
				for !stop.Load() {
					x ^= x << 13
					x ^= x >> 7
					x ^= x << 17
					k := int64(x % uint64(2*n))
					if x&1024 != 0 {
						m.Store(k, struct{}{})
					} else {
						m.Delete(k)
					}
				}
			}(t)
		}
		defer func() { stop.Store(true); wg.Wait() }()
		run = func() {
			var sum int64
			m.Range(func(k, _ any) bool { sum += k.(int64) + 1; return true })
			sink = sum
		}
	default:
		fmt.Fprintln(os.Stderr, "usage: value_ops <sorted|records|concurrent> [n] [count]")
		os.Exit(2)
	}
	run()
	t0 := time.Now()
	for r := 0; r < count; r++ {
		run()
	}
	ns := float64(time.Since(t0).Nanoseconds()) / float64(count)
	if op == "concurrent" {
		ns /= float64(n)
	}
	fmt.Printf("go op=%s n=%d ns/op=%.2f\n", op, n, ns)
}
