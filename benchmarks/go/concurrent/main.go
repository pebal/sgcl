// The Go counterpart of benchmarks/concurrent.cpp: the same three
// lock-free structures on Go's collector, written as SGCL's are, with
// atomic.Pointer for every link. Go's library has none of them (a channel
// is a lock and a buffer), so they are the algorithms themselves: the
// Michael–Scott queue, the Treiber stack, and the skip list of Herlihy
// and Shavit with marker nodes for the deletions; the collector takes
// care of ABA and of the memory. An element is an item of one int64.
//   concurrent <queue|stack> [threads=4] [mode=mixed] [n=200000]
//   concurrent <map|umap|set> [threads=4] [keys=200000] [n=200000]
//   concurrent cow [threads=16] [n=2000000]
//   concurrent chan [threads=4] [capacity=64] [n=200000]
//   concurrent bcast [subscribers=1] [capacity=1024] [n=1000000]
//   concurrent pqueue [threads=4] [mode=mixed] [n=200000] [prefill=0]
//   concurrent intern [threads=4] [distinct=1000] [n=1000000] [length=0]
//   concurrent counter [threads=8] [n=10000000]   (every goroutine adds 1 n times to one atomic.Int64: Go has no striped counter)
//   concurrent uiter [threads=4] [keys=100000] [calls=1000] [drain=20000]   (sync.Map after its elements are deleted: the first element, emptiness, churn, iteration, the drain, Clear, a wave)
//   concurrent <wmap_churn|wset_churn> [threads=4] [window=1024] [n=1000000]   (the weak containers' churn of benchmarks/concurrent/concurrent.cpp: Go's library has no weak map; sync.Map keyed by weak.Pointer, each object's cleanup deleting its entry, an erasure stopping it)
// pqueue is container/heap under a sync.Mutex (Go's library has no
// concurrent priority queue): every thread pushes a pseudo-random
// priority and pops the least, n times. intern is unique.Make on strings
// drawn from a pool of `distinct`, n per thread, the handle's value read.
// umap is sync.Map, the concurrent map of Go's library (a hash map with
// reads from a snapshot and writes under a lock, its keys boxed in any);
// set the skip list holding keys alone. cow is Go's idiom for a value
// read by many and replaced whole: an atomic.Pointer to an array of 64
// int64, the readers loading and summing it n times each, one writer
// copying, changing an element and swapping it in as fast as it can.
// chan is Go's channel of *item with the given capacity (0: unbuffered)
// between threads / 2 producers of n items each and threads / 2
// consumers.
// bcast is Go's stand-in for a broadcast, which its library has none of:
// a channel of the capacity per subscriber, the sender sending every
// value to each of them in turn, a goroutine per subscriber receiving.
package main

import (
	"container/heap"
	"fmt"
	"math/bits"
	"math/rand/v2"
	"os"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"sync"
	"unique"
	"sync/atomic"
	"syscall"
	"time"
	"weak"
)

type item struct {
	value int64
}

// Michael–Scott: the head addresses a dummy whose item was taken; the
// head and the tail a cache line apart.
type qnode struct {
	next atomic.Pointer[qnode]
	item *item
}

type queue struct {
	head atomic.Pointer[qnode]
	_    [120]byte
	tail atomic.Pointer[qnode]
}

func newQueue() *queue {
	d := &qnode{}
	q := &queue{}
	q.head.Store(d)
	q.tail.Store(d)
	return q
}

func (q *queue) push(v int64) {
	n := &qnode{item: &item{value: v}}
	for {
		t := q.tail.Load()
		next := t.next.Load()
		if next != nil {
			q.tail.CompareAndSwap(t, next)
			continue
		}
		if t.next.CompareAndSwap(nil, n) {
			q.tail.CompareAndSwap(t, n)
			return
		}
	}
}

func (q *queue) pop() int64 {
	for {
		h := q.head.Load()
		next := h.next.Load()
		if next == nil {
			return -1
		}
		t := q.tail.Load()
		if h == t {
			q.tail.CompareAndSwap(t, next)
			continue
		}
		if q.head.CompareAndSwap(h, next) {
			v := next.item.value
			next.item = nil
			return v
		}
	}
}

// Treiber, with the backoff of sgcl/core/detail/backoff.h: a wait that doubles
// after every lost exchange, up to backoffMax pauses: an isb on arm64
// (isb_arm64.s, the pause of the C++ variants), the loop alone elsewhere
const backoffMax = 4096

func backoff(pauses *int) {
	for i := 0; i < *pauses; i++ {
		isb()
	}
	if *pauses < backoffMax {
		*pauses *= 2
	}
}

type snode struct {
	next *snode
	item *item
}

type stack struct {
	head atomic.Pointer[snode]
}

func (s *stack) push(v int64) {
	n := &snode{item: &item{value: v}}
	pauses := 1
	for {
		h := s.head.Load()
		n.next = h
		if s.head.CompareAndSwap(h, n) {
			return
		}
		backoff(&pauses)
	}
}

func (s *stack) pop() int64 {
	pauses := 1
	for {
		h := s.head.Load()
		if h == nil {
			return -1
		}
		if s.head.CompareAndSwap(h, h.next) {
			v := h.item.value
			h.item = nil
			return v
		}
		backoff(&pauses)
	}
}

// The skip list of sgcl/map.h: the bottom link in the node,
// the upper links in a slice made only for a node of height above one
// (a quarter of them), a marker a node of its own linked after the node
// it marks at one level.
const maxHeight = 32

type mnode struct {
	next   atomic.Pointer[mnode]
	up     []atomic.Pointer[mnode]
	key    int64
	val    *item
	height uint8
	marker bool
}

func (n *mnode) link(level int) *atomic.Pointer[mnode] {
	if level == 0 {
		return &n.next
	}
	return &n.up[level-1]
}

func newNode(key int64, val *item, height int) *mnode {
	n := &mnode{key: key, val: val, height: uint8(height)}
	if height > 1 {
		n.up = make([]atomic.Pointer[mnode], height-1)
	}
	return n
}

func newMarker(succ *mnode) *mnode {
	m := &mnode{height: 1, marker: true}
	m.next.Store(succ)
	return m
}

type skiplist struct {
	head *mnode
	top  atomic.Uint32
}

func newSkipList() *skiplist {
	s := &skiplist{head: newNode(0, nil, maxHeight)}
	s.top.Store(1)
	return s
}

func (s *skiplist) randomHeight() int {
	h := 1 + bits.TrailingZeros64(rand.Uint64()|(1<<62))/2
	top := s.top.Load()
	if uint32(h) > top+1 {
		h = int(top + 1)
	}
	for uint32(h) > top && !s.top.CompareAndSwap(top, uint32(h)) {
		top = s.top.Load()
	}
	return h
}

// the wait-free search: the first node of the bottom list whose key is
// not less than key, stepping over erased nodes
func (s *skiplist) search(key int64) *mnode {
	top := int(s.top.Load())
	pred := s.head
	var curr *mnode
	for level := top - 1; level >= 0; level-- {
		curr = pred.link(level).Load()
		for {
			if curr != nil && curr.marker {
				curr = curr.next.Load()
				continue
			}
			if curr == nil {
				break
			}
			succ := curr.link(level).Load()
			if succ != nil && succ.marker {
				curr = succ.next.Load()
				continue
			}
			if !(curr.key < key) {
				break
			}
			pred = curr
			curr = succ
		}
	}
	return curr
}

// the search that unlinks erased nodes on the way; preds and succs of
// every level in use
func (s *skiplist) find(key int64, preds, succs *[maxHeight]*mnode) (bool, int) {
retry:
	top := int(s.top.Load())
	pred := s.head
	var curr *mnode
	for level := top - 1; level >= 0; level-- {
		curr = pred.link(level).Load()
		for {
			if curr != nil && curr.marker {
				goto retry
			}
			if curr == nil {
				break
			}
			succ := curr.link(level).Load()
			if succ != nil && succ.marker {
				after := succ.next.Load()
				if !pred.link(level).CompareAndSwap(curr, after) {
					goto retry
				}
				curr = after
				continue
			}
			if !(curr.key < key) {
				break
			}
			pred = curr
			curr = succ
		}
		preds[level] = pred
		succs[level] = curr
	}
	return curr != nil && !(key < curr.key), top
}

func (s *skiplist) insert(key int64, val *item) bool {
	h := s.randomHeight()
	node := newNode(key, val, h)
	var preds, succs [maxHeight]*mnode
	for {
		found, _ := s.find(key, &preds, &succs)
		if found {
			return false
		}
		for i := 0; i < h; i++ {
			node.link(i).Store(succs[i])
		}
		if preds[0].link(0).CompareAndSwap(succs[0], node) {
			break
		}
	}
	for i := 1; i < h; i++ {
		for {
			if preds[i].link(i).CompareAndSwap(succs[i], node) {
				break
			}
			if found, _ := s.find(key, &preds, &succs); !found || succs[0] != node {
				return true
			}
			old := node.link(i).Load()
			if old != nil && old.marker {
				return true
			}
			if old != succs[i] && !node.link(i).CompareAndSwap(old, succs[i]) {
				return true
			}
		}
	}
	return true
}

func (s *skiplist) get(key int64) *item {
	n := s.search(key)
	if n != nil && !(key < n.key) {
		return n.val
	}
	return nil
}

func (s *skiplist) erase(key int64) bool {
	var preds, succs [maxHeight]*mnode
	found, _ := s.find(key, &preds, &succs)
	if !found {
		return false
	}
	node := succs[0]
	for level := int(node.height) - 1; level >= 1; level-- {
		succ := node.link(level).Load()
		for !(succ != nil && succ.marker) {
			if node.link(level).CompareAndSwap(succ, newMarker(succ)) {
				break
			}
			succ = node.link(level).Load()
		}
	}
	succ := node.next.Load()
	for {
		if succ != nil && succ.marker {
			return false
		}
		if node.next.CompareAndSwap(succ, newMarker(succ)) {
			s.find(key, &preds, &succs)
			return true
		}
		succ = node.next.Load()
	}
}

type values [64]int64

func runCow(threads int, n int64) {
	var v atomic.Pointer[values]
	v.Store(&values{})
	var stop atomic.Bool
	var writes int64
	var writeTime float64
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads-1; t++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			var sum int64
			for i := int64(0); i < n; i++ {
				s := v.Load()
				for _, x := range s {
					sum += x
				}
			}
			if sum == -1 {
				fmt.Print("?")
			}
		}()
	}
	var ww sync.WaitGroup
	ww.Add(1)
	go func() {
		defer ww.Done()
		w0 := time.Now()
		var i int64
		for !stop.Load() {
			for {
				old := v.Load()
				next := *old
				next[i%64] = (next[i%64] + 1) % 100
				if v.CompareAndSwap(old, &next) {
					break
				}
			}
			i++
		}
		writes = i
		writeTime = time.Since(w0).Seconds()
	}()
	wg.Wait()
	stop.Store(true)
	ww.Wait()
	wall := time.Since(t0).Seconds()
	reads := float64(n) * float64(threads-1)
	perWrite := 0.0
	if writes > 0 {
		perWrite = writeTime * 1e9 / float64(writes)
	}
	fmt.Printf("cow threads=%d ns/read=%.1f ns/write=%.1f writes=%d reads/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, wall*1e9/reads, perWrite, writes, reads/wall, wall, cpuSeconds())
}

func runChan(threads int, capacity int, n int64) {
	ch := make(chan *item, capacity)
	producers, consumers := max(1, threads/2), max(1, threads/2)
	var pw, cw sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < producers; t++ {
		pw.Add(1)
		go func() {
			defer pw.Done()
			for i := int64(0); i < n; i++ {
				ch <- &item{value: i}
			}
		}()
	}
	for t := 0; t < consumers; t++ {
		cw.Add(1)
		go func() {
			defer cw.Done()
			var sum int64
			for it := range ch {
				sum += it.value
			}
			if sum == -1 {
				fmt.Print("?")
			}
		}()
	}
	pw.Wait()
	close(ch)
	cw.Wait()
	wall := time.Since(t0).Seconds()
	ops := float64(n) * float64(producers)
	fmt.Printf("chan threads=%d capacity=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, capacity, wall*1e9/ops, ops/wall, wall, cpuSeconds())
}

func runBcast(subscribers int, capacity int, n int64) {
	chans := make([]chan int64, subscribers)
	var wg sync.WaitGroup
	var got atomic.Int64
	for i := range chans {
		chans[i] = make(chan int64, capacity)
		wg.Add(1)
		go func(c chan int64) {
			defer wg.Done()
			var g int64
			for v := range c {
				if v >= 0 {
					g++
				}
			}
			got.Add(g)
		}(chans[i])
	}
	t0 := time.Now()
	for v := int64(0); v < n; v++ {
		for _, c := range chans {
			c <- v
		}
	}
	for _, c := range chans {
		close(c)
	}
	wg.Wait()
	wall := time.Since(t0).Seconds()
	fmt.Printf("bcast subscribers=%d capacity=%d ns/op=%.1f received=%.0f%% wall=%.2fs cpu=%.2fs\n", subscribers, capacity, wall*1e9/float64(n), 100*float64(got.Load())/(float64(n)*float64(subscribers)), wall, cpuSeconds())
}

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

type container interface {
	push(v int64)
	pop() int64
}

// The priority queue: container/heap of *item under a mutex
type itemHeap []*item

func (h itemHeap) Len() int            { return len(h) }
func (h itemHeap) Less(i, j int) bool  { return h[i].value < h[j].value }
func (h itemHeap) Swap(i, j int)       { h[i], h[j] = h[j], h[i] }
func (h *itemHeap) Push(x any)         { *h = append(*h, x.(*item)) }
func (h *itemHeap) Pop() any {
	old := *h
	n := len(old)
	x := old[n-1]
	old[n-1] = nil
	*h = old[:n-1]
	return x
}

type pqueue struct {
	mu sync.Mutex
	h  itemHeap
}

func priorityOf(v int64) int64 {
	return int64(uint64(v) * 0x9E3779B97F4A7C15 >> 34)
}

func (q *pqueue) push(v int64) {
	it := &item{value: priorityOf(v)}
	q.mu.Lock()
	heap.Push(&q.h, it)
	q.mu.Unlock()
}

func (q *pqueue) pop() int64 {
	q.mu.Lock()
	defer q.mu.Unlock()
	if len(q.h) == 0 {
		return -1
	}
	return heap.Pop(&q.h).(*item).value
}

// intern: unique.Make on the strings of a pool, n per thread; length pads
// every string with 'x' to that many characters (0: as they are)
func runIntern(threads int, distinct int, n int64, length int) {
	pool := make([]string, distinct)
	for i := range pool {
		pool[i] = "key" + strconv.Itoa(i) + "-value"
		if len(pool[i]) < length {
			pool[i] += strings.Repeat("x", length-len(pool[i]))
		}
	}
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			x := uint64(88172645463325252) + uint64(t)
			var sum int
			for i := int64(0); i < n; i++ {
				x ^= x << 13
				x ^= x >> 7
				x ^= x << 17
				h := unique.Make(pool[x%uint64(distinct)])
				sum += len(h.Value())
			}
			if sum == -1 {
				fmt.Print("?")
			}
		}(t)
	}
	wg.Wait()
	wall := time.Since(t0).Seconds()
	ops := float64(n) * float64(threads)
	fmt.Printf("intern threads=%d distinct=%d length=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, distinct, length, wall*1e9/ops, ops/wall, wall, cpuSeconds())
}

// wmap_churn, wset_churn: every goroutine keeps a window of live objects;
// a step makes an object and enters it, looks it up and an older one of the
// window, and lets the window's oldest go: deleted by the object one step
// in four, after a lookup one in four, left to die the other two (its
// cleanup deletes its entry). The entry keeps the cleanup, stopped at an
// erasure, which sgcl's weak containers have no counterpart of; a set's
// entry is the same as a map's (no value of its own in Go's sync.Map)
type wentry struct {
	value   int64
	cleanup runtime.Cleanup
}

func runWchurn(what string, threads int, window int64, n int64) {
	var m sync.Map
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			ring := make([]*item, window)
			x := uint64(88172645463325252) + uint64(t)
			var sum int64
			for i := int64(0); i < n; i++ {
				x ^= x << 13
				x ^= x >> 7
				x ^= x << 17
				slot := &ring[i%window]
				if *slot != nil {
					k := weak.Make(*slot)
					switch i & 3 {
					case 0:
						if v, ok := m.LoadAndDelete(k); ok {
							v.(*wentry).cleanup.Stop()
							sum++
						}
					case 1:
						if v, ok := m.Load(k); ok {
							m.Delete(k)
							v.(*wentry).cleanup.Stop()
							sum++
						}
					}
				}
				o := &item{value: i}
				*slot = o
				k := weak.Make(o)
				e := &wentry{value: i}
				e.cleanup = runtime.AddCleanup(o, func(k weak.Pointer[item]) { m.Delete(k) }, k)
				if _, loaded := m.LoadOrStore(k, e); !loaded {
					sum++
				}
				if _, ok := m.Load(weak.Make(o)); ok {
					sum++
				}
				if older := ring[x%uint64(window)]; older != nil {
					if _, ok := m.Load(weak.Make(older)); ok {
						sum++
					}
				}
			}
			if sum == -1 {
				fmt.Print("?")
			}
		}(t)
	}
	wg.Wait()
	wall := time.Since(t0).Seconds()
	ops := float64(n) * float64(threads)
	fmt.Printf("%s threads=%d window=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, threads, window, wall*1e9/ops, ops/wall, wall, cpuSeconds())
}

func runContainer(what string, c container, threads int, mode string, n int64, prefill int64) {
	for i := int64(0); i < prefill; i++ { // a queue already holding elements (the priority queue's long regime)
		c.push(i)
	}
	pairs := mode == "pairs"
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			var sum int64
			if !pairs {
				for i := int64(0); i < n; i++ {
					c.push(i)
					sum += c.pop()
				}
			} else if t%2 == 0 {
				for i := int64(0); i < n; i++ {
					c.push(i)
				}
			} else {
				for i := int64(0); i < n; {
					v := c.pop()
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
		}(t)
	}
	wg.Wait()
	wall := time.Since(t0).Seconds()
	ops := float64(n) * float64(threads)
	if !pairs {
		ops *= 2
	}
	fmt.Printf("%s threads=%d mode=%s prefill=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, threads, mode, prefill, wall*1e9/ops, ops/wall, wall, cpuSeconds())
}

// One stack per line of 128 bytes; an array of 64 of them is 8 KB, an
// object of its own size class, which Go's allocator places at the start
// of a page of 8 KB (after its 8-byte header): stack k lies at line k of a
// 4 KB-aligned block, as the C++ program's offsets do
type stackSlot struct {
	s stack
	_ [120]byte
}

const spreadLines = 8

// stack: the loops of runContainer with the head at 8 line offsets in
// turn, n / 8 per goroutine at each (benchmarks/line_spread.h, DESIGN
// 810); ns/op is the median over the offsets, slow the mean of the
// slowest two
func runStack(threads int, mode string, n int64) {
	pairs := mode == "pairs"
	slots := new([64]stackSlot)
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
		c := &slots[line].s
		var wg sync.WaitGroup
		for t := 0; t < threads; t++ {
			wg.Add(1)
			go func(t int) {
				defer wg.Done()
				starts[t] = time.Now()
				var sum int64
				if !pairs {
					for i := int64(0); i < per; i++ {
						c.push(i)
						sum += c.pop()
					}
				} else if t%2 == 0 {
					for i := int64(0); i < per; i++ {
						c.push(i)
					}
				} else {
					for i := int64(0); i < per; {
						v := c.pop()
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
		c.head.Store(nil)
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
	parts := make([]string, len(ns))
	for i, v := range ns {
		parts[i] = fmt.Sprintf("%.1f", v)
	}
	sort.Float64s(ns)
	median := (ns[(spreadLines-1)/2] + ns[spreadLines/2]) / 2
	slow := 0.0
	for i := spreadLines - spreadLines/4; i < spreadLines; i++ {
		slow += ns[i]
	}
	slow /= spreadLines / 4
	fmt.Printf("stack threads=%d mode=%s prefill=0 lines=%d ns/op=%.1f slow=%.1f per_line=%s ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, mode, spreadLines, median, slow, strings.Join(parts, ","), 1e9/median, wall, cpuSeconds())
}

func phase(threads int, body func(t int)) float64 {
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			body(t)
		}(t)
	}
	wg.Wait()
	return time.Since(t0).Seconds()
}

type keyed interface {
	insert(k int64) bool
	find(k int64) int64
	erase(k int64) bool
}

type skipMap struct{ m *skiplist }

func (s skipMap) insert(k int64) bool { return s.m.insert(k, &item{value: k}) }
func (s skipMap) find(k int64) int64 {
	if it := s.m.get(k); it != nil {
		return it.value
	}
	return -1
}
func (s skipMap) erase(k int64) bool { return s.m.erase(k) }

type skipSet struct{ m *skiplist }

func (s skipSet) insert(k int64) bool { return s.m.insert(k, nil) }
func (s skipSet) find(k int64) int64 {
	if n := s.m.search(k); n != nil && !(k < n.key) {
		return k
	}
	return -1
}
func (s skipSet) erase(k int64) bool { return s.m.erase(k) }

type syncMap struct{ m sync.Map }

func (s *syncMap) insert(k int64) bool {
	_, loaded := s.m.LoadOrStore(k, &item{value: k})
	return !loaded
}
func (s *syncMap) find(k int64) int64 {
	if v, ok := s.m.Load(k); ok {
		return v.(*item).value
	}
	return -1
}
func (s *syncMap) erase(k int64) bool {
	_, loaded := s.m.LoadAndDelete(k)
	return loaded
}

func runMap(what string, m keyed, threads int, keys, n int64) {
	insert := phase(threads, func(t int) {
		for k := int64(t); k < keys; k += int64(threads) {
			m.insert(k)
		}
	})
	find := phase(threads, func(t int) {
		rng := rand.New(rand.NewPCG(1234, uint64(t)))
		var sum int64
		for i := int64(0); i < n; i++ {
			sum += m.find(rng.Int64N(keys))
		}
		if sum == -1 {
			fmt.Print("?")
		}
	})
	mixed := phase(threads, func(t int) {
		rng := rand.New(rand.NewPCG(4321, uint64(t)))
		var sum int64
		for i := int64(0); i < n; i++ {
			r := rng.Uint64()
			k := int64((r >> 8) % uint64(2*keys))
			op := r & 0xFF
			if op < 205 {
				sum += m.find(k)
			} else if op < 230 {
				if m.insert(k) {
					sum++
				}
			} else if m.erase(k) {
				sum++
			}
		}
		if sum == -1 {
			fmt.Print("?")
		}
	})
	ops := float64(n) * float64(threads)
	fmt.Printf("%s threads=%d keys=%d insert=%.1f find=%.1f mixed=%.1f wall=%.2fs cpu=%.2fs\n", what, threads, keys, insert*1e9/float64(keys), find*1e9/ops, mixed*1e9/ops, insert+find+mixed, cpuSeconds())
}

// uiter: the work of bench_concurrent's uiter on sync.Map: the threads
// store `keys` disjoint keys and delete them; one goroutine then asks
// whether the map is empty (Range stopped at the first element; empty_first
// the first call, in microseconds) and for its first element (the same
// Range) `calls` times each, then churns the emptied map `calls` times (a
// store into any bucket, its deletion and the emptiness question); the
// keys go in again and one goroutine ranges over the map; the drain,
// deleting the first element Range gives until there is none, from a map
// of `drain` keys; Clear of the refilled map; and a wave, the threads storing `keys` into a fresh
// map, deleting seven eighths and storing them again, four times (sync.Map
// keeps no bucket array: the reference for the price of the buckets
// following the elements; no erase_max_ms, buckets_before or buckets_after)
func runUiter(threads int, keys, calls, drain int64) {
	var m sync.Map
	fill := func(t int) {
		for k := int64(t); k < keys; k += int64(threads) {
			m.LoadOrStore(k, &item{value: k})
		}
	}
	insert := phase(threads, fill)
	erase := phase(threads, func(t int) {
		for k := int64(t); k < keys; k += int64(threads) {
			m.LoadAndDelete(k)
		}
	})
	empty := func(mp *sync.Map) bool {
		e := true
		mp.Range(func(_, _ any) bool {
			e = false
			return false
		})
		return e
	}
	var sink int64
	t0 := time.Now()
	if empty(&m) {
		sink++
	}
	emptyFirst := time.Since(t0).Seconds()
	t0 = time.Now()
	for i := int64(1); i < calls; i++ {
		if empty(&m) {
			sink++
		}
	}
	emptyRest := time.Since(t0).Seconds()
	t0 = time.Now()
	for i := int64(0); i < calls; i++ {
		var first any
		m.Range(func(k, _ any) bool {
			first = k
			return false
		})
		if first == nil {
			sink++
		}
	}
	begin := time.Since(t0).Seconds()
	t0 = time.Now()
	for i := int64(0); i < calls; i++ {
		k := keys + ((i * 2654435761) & 0xFFFFF)
		m.LoadOrStore(k, &item{value: k})
		m.LoadAndDelete(k)
		if empty(&m) {
			sink++
		}
	}
	churn := time.Since(t0).Seconds()
	phase(threads, fill)
	t0 = time.Now()
	var seen int64
	m.Range(func(_, v any) bool {
		sink += v.(*item).value
		seen++
		return true
	})
	iterate := time.Since(t0).Seconds()
	var d sync.Map
	for k := int64(0); k < drain; k++ {
		d.Store(k, &item{value: k})
	}
	t0 = time.Now()
	var drained int64
	for {
		var first any
		d.Range(func(k, _ any) bool {
			first = k
			return false
		})
		if first == nil {
			break
		}
		d.Delete(first)
		drained++
	}
	drainS := time.Since(t0).Seconds()
	t0 = time.Now()
	m.Clear()
	cleared := time.Since(t0).Seconds()
	var w sync.Map
	keep := keys / 8
	var waveOps int64
	t0 = time.Now()
	for round := 0; round < 4; round++ {
		phase(threads, func(t int) {
			for k := int64(t); k < keys; k += int64(threads) {
				if round == 0 || k >= keep {
					w.LoadOrStore(k, &item{value: k})
				}
			}
		})
		phase(threads, func(t int) {
			for k := keep + int64(t); k < keys; k += int64(threads) {
				w.LoadAndDelete(k)
			}
		})
		if round == 0 {
			waveOps += keys
		} else {
			waveOps += keys - keep
		}
		waveOps += keys - keep
	}
	wave := time.Since(t0).Seconds()
	if sink == -1 || seen != keys || drained != drain {
		fmt.Printf("? seen=%d drained=%d\n", seen, drained)
	}
	emptyPer := 0.0
	if calls > 1 {
		emptyPer = emptyRest * 1e9 / float64(calls-1)
	}
	dn := drain
	if dn == 0 {
		dn = 1
	}
	fmt.Printf("uiter threads=%d keys=%d calls=%d drain=%d insert=%.1f erase=%.1f empty_first=%.1f empty=%.1f begin=%.1f churn=%.1f iterate=%.2f drain_per=%.1f clear=%.1f wave=%.1f wall=%.2fs cpu=%.2fs\n",
		threads, keys, calls, drain, insert*1e9/float64(keys), erase*1e9/float64(keys), emptyFirst*1e6, emptyPer, begin*1e9/float64(calls), churn*1e9/float64(calls),
		iterate*1e9/float64(keys), drainS*1e9/float64(dn), cleared*1e9/float64(keys), wave*1e9/float64(waveOps), insert+erase+emptyFirst+emptyRest+begin+churn+iterate+drainS+cleared+wave, cpuSeconds())
}

func runCounter(threads int, n int64) {
	var c atomic.Int64
	var wg sync.WaitGroup
	var start sync.WaitGroup
	start.Add(1)
	for t := 0; t < threads; t++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			start.Wait()
			for i := int64(0); i < n; i++ {
				c.Add(1)
			}
		}()
	}
	t0 := time.Now()
	start.Done()
	wg.Wait()
	wall := time.Since(t0).Seconds()
	ops := float64(threads) * float64(n)
	wrong := ""
	if c.Load() != int64(ops) {
		wrong = " (count wrong)"
	}
	fmt.Printf("counter go threads=%d ns/op=%.2f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", threads, wall*1e9/ops, ops/wall, wall, cpuSeconds(), wrong)
}

func main() {
	what := "queue"
	threads := 4
	if len(os.Args) > 1 {
		what = os.Args[1]
	}
	if len(os.Args) > 2 {
		threads, _ = strconv.Atoi(os.Args[2])
	}
	runtime.GOMAXPROCS(runtime.NumCPU())
	if what == "chan" {
		capacity, n := 64, int64(200000)
		if len(os.Args) > 3 {
			capacity, _ = strconv.Atoi(os.Args[3])
		}
		if len(os.Args) > 4 {
			n, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		runChan(threads, capacity, n)
		return
	}
	if what == "bcast" {
		subscribers, capacity, n := 1, 1024, int64(1000000)
		if len(os.Args) > 2 {
			subscribers, _ = strconv.Atoi(os.Args[2])
		}
		if len(os.Args) > 3 {
			capacity, _ = strconv.Atoi(os.Args[3])
		}
		if len(os.Args) > 4 {
			n, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		runBcast(subscribers, capacity, n)
		return
	}
	if what == "counter" {
		n := int64(10000000)
		if len(os.Args) <= 2 {
			threads = 8
		}
		if len(os.Args) > 3 {
			n, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		runCounter(threads, n)
		return
	}
	if what == "wmap_churn" || what == "wset_churn" {
		window, n := int64(1024), int64(1000000)
		if len(os.Args) > 3 {
			window, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if len(os.Args) > 4 {
			n, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		if window < 1 || n < 1 {
			fmt.Fprintf(os.Stderr, "concurrent %s: the window and n are at least 1\n", what)
			os.Exit(2)
		}
		runWchurn(what, threads, window, n)
		return
	}
	if what == "intern" {
		distinct, n := 1000, int64(1000000)
		if len(os.Args) > 3 {
			distinct, _ = strconv.Atoi(os.Args[3])
		}
		if len(os.Args) > 4 {
			n, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		length := 0
		if len(os.Args) > 5 {
			length, _ = strconv.Atoi(os.Args[5])
		}
		runIntern(threads, distinct, n, length)
		return
	}
	if what == "cow" {
		n := int64(2000000)
		if len(os.Args) > 3 {
			n, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if len(os.Args) <= 2 {
			threads = 16
		}
		runCow(threads, n)
		return
	}
	if what == "uiter" {
		keys, calls, drain := int64(100000), int64(1000), int64(20000)
		if len(os.Args) > 3 {
			keys, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if len(os.Args) > 4 {
			calls, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		if len(os.Args) > 5 {
			drain, _ = strconv.ParseInt(os.Args[5], 10, 64)
		}
		runUiter(threads, keys, calls, drain)
		return
	}
	if what == "map" || what == "umap" || what == "set" {
		keys, n := int64(200000), int64(200000)
		if len(os.Args) > 3 {
			keys, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if len(os.Args) > 4 {
			n, _ = strconv.ParseInt(os.Args[4], 10, 64)
		}
		var m keyed
		switch what {
		case "map":
			m = skipMap{newSkipList()}
		case "umap":
			m = &syncMap{}
		default:
			m = skipSet{newSkipList()}
		}
		runMap(what, m, threads, keys, n)
		return
	}
	mode, n := "mixed", int64(200000)
	if len(os.Args) > 3 {
		mode = os.Args[3]
	}
	if len(os.Args) > 4 {
		n, _ = strconv.ParseInt(os.Args[4], 10, 64)
	}
	prefill := int64(0)
	if len(os.Args) > 5 {
		prefill, _ = strconv.ParseInt(os.Args[5], 10, 64)
	}
	if what == "stack" {
		runStack(threads, mode, n)
	} else if what == "pqueue" {
		runContainer(what, &pqueue{}, threads, mode, n, prefill)
	} else {
		runContainer(what, newQueue(), threads, mode, n, prefill)
	}
}
