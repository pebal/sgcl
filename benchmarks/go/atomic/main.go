// Same shape as benchmarks/core/atomic.cpp: the operations of an atomic
// pointer that store a value, sync/atomic's Pointer[T] (Store, Swap,
// CompareAndSwap; Go's write barrier while a cycle marks). The word lies in
// a heap object; the values are 8 objects taken in turn; no allocation in
// the loop but in the two cases of a new object.
//   atomic <op> [threads=1] [n=100000000]
//   store      p.Store(v)
//   exchange   p.Swap(v), the old value dropped
//   cas_ok     p.CompareAndSwap(x, y) then (y, x): each succeeds
//   cas_fail   p.CompareAndSwap(e, v) against another value: each fails
//   assign     h.plain = v, a field (control)
//   load       p.Load() (control)
//   store_new  p.Store(&node{v: i}): a new object stored
//   plain_new  h.plain = &node{v: i}: a new object into a field (control)
//   mixed      every goroutine at 64 words shared by all: a Store, a Swap and a
//              CompareAndSwap from the value swapped out, n / 3 rounds, with the
//              main goroutine running runtime.GC() one after another until the
//              workers end
// sgcl's ref_store and handle_store have no twin: Go has no atomic view of a
// plain field, and its atomic of a string is the Pointer of an object.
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

type node struct {
	v int64
}

type holder struct {
	word  atomic.Pointer[node]
	plain *node
	words [64]atomic.Pointer[node]
}

const targets = 8

var sink int64

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

//go:noinline
func run(op string, n int64, h *holder, t int64) int64 {
	var objs [targets]*node
	for i := range objs {
		objs[i] = &node{v: int64(i)}
	}
	var sum int64
	switch op {
	case "store":
		for i := int64(0); i < n; i++ {
			h.word.Store(objs[i%targets])
		}
	case "exchange":
		for i := int64(0); i < n; i++ {
			h.word.Swap(objs[i%targets])
		}
	case "cas_ok":
		h.word.Store(objs[0])
		for i := int64(0); i < n; i += 2 {
			if h.word.CompareAndSwap(objs[0], objs[1]) {
				sum++
			}
			if h.word.CompareAndSwap(objs[1], objs[0]) {
				sum++
			}
		}
	case "cas_fail":
		h.word.Store(objs[0])
		for i := int64(0); i < n; i++ {
			if !h.word.CompareAndSwap(objs[1+i%(targets-1)], objs[i%targets]) {
				sum++
			}
		}
	case "assign":
		for i := int64(0); i < n; i++ {
			h.plain = objs[i%targets]
		}
	case "store_new":
		for i := int64(0); i < n; i++ {
			h.word.Store(&node{v: i})
		}
	case "plain_new":
		for i := int64(0); i < n; i++ {
			h.plain = &node{v: i}
		}
	case "load":
		for i := int64(0); i < n; i++ {
			if h.word.Load() != nil {
				sum++
			}
		}
	default: // mixed
		for i := int64(0); i < n; i += 3 {
			w := &h.words[(i+t*7)%64]
			w.Store(objs[i%targets])
			old := w.Swap(objs[(i+1)%targets])
			if w.CompareAndSwap(old, objs[(i+2)%targets]) {
				sum++
			}
		}
	}
	return sum
}

func main() {
	op := "store"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	switch op {
	case "store", "exchange", "cas_ok", "cas_fail", "assign", "load", "store_new", "plain_new", "mixed":
	default:
		fmt.Fprintln(os.Stderr, "usage: atomic <store|exchange|cas_ok|cas_fail|assign|load|store_new|plain_new|mixed> [threads] [n]")
		os.Exit(2)
	}
	threads, n := 1, int64(100000000)
	if len(os.Args) > 2 {
		threads, _ = strconv.Atoi(os.Args[2])
	}
	if len(os.Args) > 3 {
		n, _ = strconv.ParseInt(os.Args[3], 10, 64)
	}
	if threads < 1 || n < 3 {
		fmt.Fprintln(os.Stderr, "atomic: threads >= 1 and n >= 3")
		os.Exit(2)
	}
	h := &holder{}
	h.word.Store(&node{})
	sink += run(op, n/100, h, 0) // the warm-up: the measured path, a hundredth of the run
	var wg sync.WaitGroup
	var running atomic.Int64
	running.Store(int64(threads))
	collections := 0
	cpu0 := cpuSeconds()
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int64) {
			defer wg.Done()
			atomic.AddInt64(&sink, run(op, n, h, t))
			running.Add(-1)
		}(int64(t))
	}
	if op == "mixed" {
		for running.Load() > 0 {
			runtime.GC()
			collections++
		}
	}
	wg.Wait()
	s := time.Since(t0).Seconds()
	fmt.Printf("go op=%s threads=%d n=%d ns/op=%.3f cpu=%.2fs collections=%d\n", op, threads, n, s*1e9/float64(n), cpuSeconds()-cpu0, collections)
}
