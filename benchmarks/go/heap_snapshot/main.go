// The heap snapshot's case in Go (benchmarks/core/heap_snapshot.cpp): Go
// has no snapshot for Chrome DevTools; its nearest is
// runtime/debug.WriteHeapDump, every object of the heap with its pointers
// in Go's own binary format, written to a file. The same tree of n nodes
// (two pointers and a number each), held while the dump is written; the
// best of three dumps. One line: ns per dump, ns per object, the bytes.
//
//	heap_snapshot [n=1000000]
package main

import (
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"strconv"
	"time"
)

type tree struct {
	left, right *tree
	value       int64
}

func grow(n int, next *int64) *tree {
	if n == 0 {
		return nil
	}
	t := &tree{value: *next}
	*next++
	left := (n - 1) / 2
	t.left = grow(left, next)
	t.right = grow(n-1-left, next)
	return t
}

func main() {
	n := 1000000
	if len(os.Args) > 1 {
		n, _ = strconv.Atoi(os.Args[1])
	}
	var next int64
	t := grow(n, &next)
	path := filepath.Join(os.TempDir(), fmt.Sprintf("sgcl_bench_heap_dump_%d", os.Getpid()))
	best := time.Duration(1 << 62)
	var bytes int64
	for round := 0; round < 3; round++ {
		start := time.Now()
		f, err := os.Create(path)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		debug.WriteHeapDump(f.Fd())
		f.Close()
		if d := time.Since(start); d < best {
			best = d
		}
		if st, err := os.Stat(path); err == nil {
			bytes = st.Size()
		}
	}
	os.Remove(path)
	runtime.KeepAlive(t)
	fmt.Printf("heap_snapshot op=dump objects=%d ns/op=%d ns/object=%.1f bytes=%d\n", n, best.Nanoseconds(), float64(best.Nanoseconds())/float64(n), bytes)
}
