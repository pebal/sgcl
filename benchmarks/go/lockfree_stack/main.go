// Same shape as benchmarks/lockfree_stack.cpp: a Treiber stack shared by
// every goroutine, the head an atomic.Pointer, the collector taking care
// of ABA. mixed: every goroutine pushes a node and pops one, n times over;
// pairs: half push n each, the other half pop n each. The head runs at 8
// line offsets in turn, n / 8 per goroutine at each, as the C++ program's
// (benchmarks/line_spread.h, DESIGN 810); ns/op is the median over the
// offsets, slow the mean of the slowest two.
//   lockfree_stack [threads=4] [mode=mixed] [n=1000000]
package main

import (
	"fmt"
	"os"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

type node struct {
	next  *node
	value int64
}

// One head per line of 128 bytes; an array of 64 of them is 8 KB, an
// object of its own size class, which Go's allocator places at the start
// of a page of 8 KB (after its 8-byte header): slot k lies at line k of a 4 KB-aligned block, as the
// C++ program's offsets do
type slot struct {
	head atomic.Pointer[node]
	_    [120]byte
}

const spreadLines = 8

// The backoff of sgcl/core/detail/backoff.h: a spin that doubles after every
// lost exchange, up to backoffMax pauses: an isb on arm64 (isb_arm64.s,
// the pause of the C++ variants), the loop alone elsewhere
const backoffMax = 4096

func backoff(pauses *int) {
	for i := 0; i < *pauses; i++ {
		isb()
	}
	if *pauses < backoffMax {
		*pauses *= 2
	}
}

func push(head *atomic.Pointer[node], v int64) {
	n := &node{value: v}
	pauses := 1
	for {
		h := head.Load()
		n.next = h
		if head.CompareAndSwap(h, n) {
			return
		}
		backoff(&pauses)
	}
}

func pop(head *atomic.Pointer[node]) int64 {
	pauses := 1
	for {
		h := head.Load()
		if h == nil {
			return -1
		}
		if head.CompareAndSwap(h, h.next) {
			return h.value
		}
		backoff(&pauses)
	}
}

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func main() {
	threads, mode, n := 4, "mixed", int64(1000000)
	if len(os.Args) > 1 {
		threads, _ = strconv.Atoi(os.Args[1])
	}
	if len(os.Args) > 2 {
		mode = os.Args[2]
	}
	if len(os.Args) > 3 {
		n, _ = strconv.ParseInt(os.Args[3], 10, 64)
	}
	pairs := mode == "pairs"
	runtime.GOMAXPROCS(runtime.NumCPU())
	heads := new([64]slot)
	per := n / spreadLines
	if per < 1 {
		per = 1
	}
	starts := make([]time.Time, threads)
	ends := make([]time.Time, threads)
	ops := float64(per) * float64(threads)
	if !pairs {
		ops *= 2
	}
	var ns []float64
	wall := 0.0
	for k := 0; k <= spreadLines; k++ { // k == 0: the warm-up, at the first offset
		line := 0
		if k > 0 {
			line = k - 1
		}
		head := &heads[line].head
		var wg sync.WaitGroup
		for t := 0; t < threads; t++ {
			wg.Add(1)
			go func(t int) {
				defer wg.Done()
				starts[t] = time.Now()
				var sum int64
				if !pairs {
					for i := int64(0); i < per; i++ {
						push(head, i)
						sum += pop(head)
					}
				} else if t%2 == 0 {
					for i := int64(0); i < per; i++ {
						push(head, i)
					}
				} else {
					for i := int64(0); i < per; {
						v := pop(head)
						if v >= 0 {
							sum += v
							i++
						} else {
							runtime.Gosched()
						}
					}
				}
				if sum == -1 {
					fmt.Print("?")
				}
				ends[t] = time.Now()
			}(t)
		}
		wg.Wait()
		head.Store(nil)
		first, last := starts[0], ends[0]
		for t := 1; t < threads; t++ {
			if starts[t].Before(first) {
				first = starts[t]
			}
			if ends[t].After(last) {
				last = ends[t]
			}
		}
		if k > 0 {
			s := last.Sub(first).Seconds()
			wall += s
			ns = append(ns, s*1e9/ops)
		}
	}
	median, slow, perLine := spread(ns)
	fmt.Printf("threads=%d mode=%s lines=%d ns/op=%.1f slow=%.1f per_line=%s ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, mode, spreadLines, median, slow, perLine, 1e9/median, wall, cpuSeconds())
}

// The median of the offsets' figures, the mean of the slowest quarter and
// every figure in order
func spread(ns []float64) (float64, float64, string) {
	parts := make([]string, len(ns))
	for i, v := range ns {
		parts[i] = fmt.Sprintf("%.1f", v)
	}
	sorted := append([]float64(nil), ns...)
	sort.Float64s(sorted)
	m := len(sorted)
	median := (sorted[(m-1)/2] + sorted[m/2]) / 2
	slow := 0.0
	for i := m - m/4; i < m; i++ {
		slow += sorted[i]
	}
	return median, slow / float64(m/4), strings.Join(parts, ",")
}
