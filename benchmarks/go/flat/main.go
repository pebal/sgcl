// The flat map's cases in Go (benchmarks/containers/flat.cpp): Go has no
// flat map, and a sorted map is written there as two sorted slices, the
// keys searched with slices.BinarySearch and an insertion made with
// slices.Insert. n random int64 keys (some equal) with int64 values, drawn
// from the same 64-bit LCG as the C++ side: build (the pairs sorted
// stably by key, the duplicates dropped, split into the two slices), find
// (n lookups of random keys), iterate (the sum of the values), insert
// (keys inserted one at a time into empty slices). One line, ns per
// element of each case; the best of three rounds.
//
//	flat [n=100000] [inserts=20000]
package main

import (
	"cmp"
	"fmt"
	"os"
	"slices"
	"strconv"
	"time"
)

type flat struct {
	keys []int64
	vals []int64
}

type pair struct {
	k, v int64
}

func build(keys []int64) flat {
	pairs := make([]pair, len(keys))
	for i, k := range keys {
		pairs[i] = pair{k, k}
	}
	slices.SortStableFunc(pairs, func(a, b pair) int { return cmp.Compare(a.k, b.k) })
	m := flat{make([]int64, 0, len(pairs)), make([]int64, 0, len(pairs))}
	for _, p := range pairs {
		if n := len(m.keys); n > 0 && m.keys[n-1] == p.k {
			continue
		}
		m.keys = append(m.keys, p.k)
		m.vals = append(m.vals, p.v)
	}
	return m
}

func (m *flat) find(k int64) int64 {
	if i, ok := slices.BinarySearch(m.keys, k); ok {
		return m.vals[i]
	}
	return 0
}

func (m *flat) insert(k, v int64) {
	i, ok := slices.BinarySearch(m.keys, k)
	if ok {
		return
	}
	m.keys = slices.Insert(m.keys, i, k)
	m.vals = slices.Insert(m.vals, i, v)
}

var sink int64

func main() {
	n := 100000
	inserts := 20000
	if len(os.Args) > 1 {
		n, _ = strconv.Atoi(os.Args[1])
	}
	if len(os.Args) > 2 {
		inserts, _ = strconv.Atoi(os.Args[2])
	}
	s := uint64(88172645463325252)
	next := func() int64 {
		s = s*6364136223846793005 + 1442695040888963407
		return int64((s >> 33) % uint64(2*n))
	}
	keys := make([]int64, n)
	for i := range keys {
		keys[i] = next()
	}
	probe := make([]int64, n)
	for i := range probe {
		probe[i] = next()
	}
	ins := make([]int64, inserts)
	for i := range ins {
		ins[i] = next()
	}
	best := [4]float64{1e9, 1e9, 1e9, 1e9}
	for rep := 0; rep < 3; rep++ {
		var t [4]float64
		t0 := time.Now()
		m := build(keys)
		t[0] = time.Since(t0).Seconds() / float64(n)
		t0 = time.Now()
		for _, k := range probe {
			sink += m.find(k)
		}
		t[1] = time.Since(t0).Seconds() / float64(n)
		t0 = time.Now()
		for r := 0; r < 10; r++ {
			for _, v := range m.vals {
				sink += v
			}
		}
		t[2] = time.Since(t0).Seconds() / float64(10*len(m.vals))
		t0 = time.Now()
		var f flat
		for _, k := range ins {
			f.insert(k, k)
		}
		sink += int64(len(f.keys))
		t[3] = time.Since(t0).Seconds() / float64(inserts)
		for i := range best {
			best[i] = min(best[i], t[i])
		}
	}
	fmt.Printf("flat go n=%d build=%.2f find=%.2f iterate=%.3f insert=%.2f ns/op=%.2f\n", n, best[0]*1e9, best[1]*1e9, best[2]*1e9, best[3]*1e9, best[1]*1e9)
	if sink == 42 {
		os.Exit(1)
	}
}
