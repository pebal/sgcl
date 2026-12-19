// A delay queue in Go, the delay benchmark's other side (benchmarks/async/delay.cpp
// has the module's): Go's standard library has none, and programs write it by
// hand as here — a container/heap of the elements with their indexes (for
// heap.Fix on a reset and heap.Remove), a time.Timer reset to the earliest
// time when it moves earlier, the elements taken when due. The time is a
// variable the loop advances (the module's side runs on its manual clock),
// the same draw of times. Prints "case=<name> impl=go ns=<per element> n=<n>".
//
//	delay delay_insert_receive [n]   n elements (1 M) at times in one second, the time advanced in 1000
//	                                 steps of a millisecond, each taking every element due
//	delay delay_reset_heavy [n]      n keys (100 k) at times in [1 s, 2 s], each reset 10 times, then
//	                                 drained: per operation
//	delay delay_insert_earlier [n]   n elements (100 k) at times that move earlier each time: every
//	                                 insert resets the timer; per insert
//	delay delay_insert_arm [n]       n rounds (200 k) of a new queue, one element an hour ahead (its
//	                                 timer made) and the close (the timer stopped): per round
//	delay delay_close [n]            n elements (100 k) an hour ahead, then the close: the timer
//	                                 stopped and the elements let go of, per element, 20 rounds
//	delay delay_remove [n]           n elements (100 k) an hour ahead, then each taken back by heap.Remove
//	                                 in the order of insertion: per remove alone, 10 rounds
//	delay delay_string_insert_receive [n]  delay_insert_receive of strings (200 k), one shared value
//	delay delay_string_insert [n]    the inserts of delay_string_insert_receive alone (200 k), an hour ahead
//	delay delay_string_close [n]     delay_close of strings (100 k)
//	delay delay_threads [n]          as many sender goroutines as runtime.NumCPU(), each inserting n
//	                                 strings (20 k) due at once, half as many receivers plus two taking
//	                                 them: the heap under a sync.Mutex, the receivers waiting on a
//	                                 sync.Cond; per element, the wall time of the whole run
package main

import (
	"container/heap"
	"fmt"
	"os"
	"runtime"
	"strconv"
	"sync"
	"time"
)

type item struct {
	when  int64
	seq   uint64
	value uint64
	str   string
	index int
}

type queue struct {
	items   []*item
	seq     uint64
	timer   *time.Timer
	armedAt int64
	now     int64
}

func (q *queue) Len() int { return len(q.items) }
func (q *queue) Less(i, j int) bool {
	a, b := q.items[i], q.items[j]
	if a.when != b.when {
		return a.when < b.when
	}
	return a.seq < b.seq
}
func (q *queue) Swap(i, j int) {
	q.items[i], q.items[j] = q.items[j], q.items[i]
	q.items[i].index = i
	q.items[j].index = j
}
func (q *queue) Push(x any) {
	it := x.(*item)
	it.index = len(q.items)
	q.items = append(q.items, it)
}
func (q *queue) Pop() any {
	old := q.items
	n := len(old)
	it := old[n-1]
	old[n-1] = nil
	q.items = old[:n-1]
	it.index = -1
	return it
}

// the one timer, reset when the earliest time moves earlier and is not due
func (q *queue) arm() {
	if len(q.items) == 0 {
		return
	}
	first := q.items[0].when
	if first <= q.now || first >= q.armedAt {
		return
	}
	d := time.Duration(first - q.now)
	if q.timer == nil {
		q.timer = time.NewTimer(d + time.Hour) // never fires within the run: the work of the reset is what is measured
	} else {
		q.timer.Reset(d + time.Hour)
	}
	q.armedAt = first
}

func (q *queue) insert(v uint64, when int64) *item {
	q.seq++
	it := &item{when: when, seq: q.seq, value: v}
	heap.Push(q, it)
	q.arm()
	return it
}

func (q *queue) reset(it *item, when int64) bool {
	if it.index < 0 {
		return false
	}
	q.seq++
	it.when = when
	it.seq = q.seq
	heap.Fix(q, it.index)
	q.arm()
	return true
}

func (q *queue) tryReceive() (uint64, bool) {
	if len(q.items) == 0 || q.items[0].when > q.now {
		return 0, false
	}
	it := heap.Pop(q).(*item)
	if q.armedAt <= q.now {
		q.armedAt = 1<<63 - 1 // the armed timer's time passed: it fired, the next is armed anew
	}
	q.arm()
	return it.value, true
}

func (q *queue) insertString(v string, when int64) *item {
	q.seq++
	it := &item{when: when, seq: q.seq, str: v}
	heap.Push(q, it)
	q.arm()
	return it
}

func (q *queue) remove(it *item) bool {
	if it.index < 0 {
		return false
	}
	heap.Remove(q, it.index)
	return true
}

func (q *queue) tryReceiveString() (string, bool) {
	if len(q.items) == 0 || q.items[0].when > q.now {
		return "", false
	}
	it := heap.Pop(q).(*item)
	if q.armedAt <= q.now {
		q.armedAt = 1<<63 - 1
	}
	q.arm()
	return it.str, true
}

type rng struct{ s uint64 }

func (r *rng) next() uint64 {
	r.s ^= r.s << 13
	r.s ^= r.s >> 7
	r.s ^= r.s << 17
	return r.s
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: delay <case> [n]")
		os.Exit(2)
	}
	r := &rng{s: 0x9E3779B97F4A7C15}
	q := &queue{armedAt: 1<<63 - 1}
	switch os.Args[1] {
	case "delay_insert_receive":
		n := 1000000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		var sum uint64
		got := 0
		t0 := time.Now()
		for i := 0; i < n; i++ {
			q.insert(uint64(i), int64(r.next()%1000000000))
		}
		for step := 1; step <= 1000; step++ {
			q.now = int64(step) * 1000000
			for {
				v, ok := q.tryReceive()
				if !ok {
					break
				}
				sum += v
				got++
			}
		}
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=delay_insert_receive impl=go ns=%.2f n=%d got=%d sum=%d\n", wall*1e9/float64(n), n, got, sum)
	case "delay_reset_heavy":
		n := 100000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		keys := make([]*item, 0, n)
		t0 := time.Now()
		for i := 0; i < n; i++ {
			keys = append(keys, q.insert(uint64(i), 1000000000+int64(r.next()%1000000000)))
		}
		for round := 0; round < 10; round++ {
			for i := 0; i < n; i++ {
				q.reset(keys[i], 1000000000+int64(r.next()%1000000000))
			}
		}
		q.now = 2000000000
		got := 0
		for {
			if _, ok := q.tryReceive(); !ok {
				break
			}
			got++
		}
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=delay_reset_heavy impl=go ns=%.2f n=%d got=%d\n", wall*1e9/float64(n*12), n, got)
	case "delay_insert_earlier":
		n := 100000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		t0 := time.Now()
		for i := 0; i < n; i++ {
			q.insert(uint64(i), int64(time.Hour)-int64(i))
		}
		wall := time.Since(t0).Seconds()
		if q.timer != nil {
			q.timer.Stop()
		}
		fmt.Printf("case=delay_insert_earlier impl=go ns=%.2f n=%d size=%d\n", wall*1e9/float64(n), n, q.Len())
	case "delay_insert_arm": // n rounds (200 k) of a new queue, one element an hour ahead (its timer made) and the close (the timer stopped): per round
		n := 200000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		left := 0
		t0 := time.Now()
		for i := 0; i < n; i++ {
			c := &queue{armedAt: 1<<63 - 1}
			c.insert(uint64(i), int64(time.Hour)+int64(r.next()%1000000000))
			if c.timer != nil {
				c.timer.Stop()
			}
			for j := range c.items {
				c.items[j].index = -1
				c.items[j] = nil
			}
			c.items = nil
			left += c.Len()
		}
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=delay_insert_arm impl=go ns=%.2f n=%d left=%d\n", wall*1e9/float64(n), n, left)
	case "delay_close":
		n := 100000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		const rounds = 20
		var wall float64
		left := 0
		for round := 0; round < rounds; round++ {
			c := &queue{armedAt: 1<<63 - 1}
			for i := 0; i < n; i++ {
				c.insert(uint64(i), int64(time.Hour)+int64(r.next()%1000000000))
			}
			t0 := time.Now()
			// the close: the timer stopped, every element not due let go of
			if c.timer != nil {
				c.timer.Stop()
			}
			for i := range c.items {
				c.items[i].index = -1
				c.items[i] = nil
			}
			c.items = nil
			wall += time.Since(t0).Seconds()
			left += c.Len()
		}
		fmt.Printf("case=delay_close impl=go ns=%.2f n=%d left=%d\n", wall*1e9/float64(n*rounds), n, left)
	case "delay_remove":
		n := 100000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		const rounds = 10
		var wall float64
		back := 0
		keys := make([]*item, 0, n)
		for round := 0; round < rounds; round++ {
			c := &queue{armedAt: 1<<63 - 1}
			keys = keys[:0]
			for i := 0; i < n; i++ {
				keys = append(keys, c.insert(uint64(i), int64(time.Hour)+int64(r.next()%1000000000)))
			}
			t0 := time.Now()
			for i := 0; i < n; i++ {
				if c.remove(keys[i]) {
					back++
				}
			}
			wall += time.Since(t0).Seconds()
			if c.timer != nil {
				c.timer.Stop()
			}
		}
		fmt.Printf("case=delay_remove impl=go ns=%.2f n=%d back=%d\n", wall*1e9/float64(n*rounds), n, back)
	case "delay_string_insert_receive":
		n := 200000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		value := "session-0123456789"
		bytes := 0
		got := 0
		t0 := time.Now()
		for i := 0; i < n; i++ {
			q.insertString(value, int64(r.next()%1000000000))
		}
		for step := 1; step <= 1000; step++ {
			q.now = int64(step) * 1000000
			for {
				v, ok := q.tryReceiveString()
				if !ok {
					break
				}
				bytes += len(v)
				got++
			}
		}
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=delay_string_insert_receive impl=go ns=%.2f n=%d got=%d bytes=%d\n", wall*1e9/float64(n), n, got, bytes)
	case "delay_string_insert":
		n := 200000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		value := "session-0123456789"
		t0 := time.Now()
		for i := 0; i < n; i++ {
			q.insertString(value, int64(time.Hour)+int64(r.next()%1000000000))
		}
		wall := time.Since(t0).Seconds()
		if q.timer != nil {
			q.timer.Stop()
		}
		fmt.Printf("case=delay_string_insert impl=go ns=%.2f n=%d held=%d\n", wall*1e9/float64(n), n, q.Len())
	case "delay_string_close":
		n := 100000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		const rounds = 20
		value := "session-0123456789"
		var wall float64
		left := 0
		for round := 0; round < rounds; round++ {
			c := &queue{armedAt: 1<<63 - 1}
			for i := 0; i < n; i++ {
				c.insertString(value, int64(time.Hour)+int64(r.next()%1000000000))
			}
			t0 := time.Now()
			if c.timer != nil {
				c.timer.Stop()
			}
			for i := range c.items {
				c.items[i].index = -1
				c.items[i] = nil
			}
			c.items = nil
			wall += time.Since(t0).Seconds()
			left += c.Len()
		}
		fmt.Printf("case=delay_string_close impl=go ns=%.2f n=%d left=%d\n", wall*1e9/float64(n*rounds), n, left)
	case "delay_threads":
		n := 20000
		if len(os.Args) > 2 {
			n, _ = strconv.Atoi(os.Args[2])
		}
		senders := runtime.NumCPU()
		receivers := senders/2 + 2
		total := n * senders
		value := "session-0123456789"
		var mu sync.Mutex
		cond := sync.NewCond(&mu)
		closed := false
		got := 0
		t0 := time.Now()
		var rw sync.WaitGroup
		for k := 0; k < receivers; k++ {
			rw.Add(1)
			go func() {
				defer rw.Done()
				for {
					mu.Lock()
					for len(q.items) == 0 && !closed {
						cond.Wait()
					}
					if len(q.items) == 0 {
						mu.Unlock()
						return
					}
					v, _ := q.tryReceiveString()
					_ = v
					got++
					if got == total {
						closed = true
						cond.Broadcast()
					}
					mu.Unlock()
				}
			}()
		}
		var sw sync.WaitGroup
		for k := 0; k < senders; k++ {
			sw.Add(1)
			go func() {
				defer sw.Done()
				for i := 0; i < n; i++ {
					mu.Lock()
					q.insertString(value, 0)
					mu.Unlock()
					cond.Signal()
				}
			}()
		}
		sw.Wait()
		rw.Wait()
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=delay_threads impl=go ns=%.2f n=%d threads=%d got=%d\n", wall*1e9/float64(total), total, senders+receivers, got)
	default:
		fmt.Fprintln(os.Stderr, "no such case:", os.Args[1])
		os.Exit(2)
	}
}
