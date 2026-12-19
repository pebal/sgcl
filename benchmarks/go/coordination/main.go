// The counterparts of benchmarks/async/coordination.cpp in Go. The
// singleflight group is golang.org/x/sync/singleflight's algorithm written
// out (a mutex around a map of the calls in flight, a WaitGroup per call,
// the first caller running the function). The retry is a loop of the same
// policy (exponential waits with full jitter from math/rand/v2, a timer
// beside the context), Go having none of its own. The rate
// limiter is the algorithm of golang.org/x/time/rate written out here (a
// mutex around a float of tokens and the time of the last update, the
// tokens advanced by the time passed, a reservation that may go into debt
// and a Wait that sleeps on a timer beside the context), since the x module
// is not on this machine and the committed programs use the standard
// library only. The limited group is errgroup's SetLimit written out (a
// channel of tokens); the barrier, the pool, the circuit breaker (sony/gobreaker's
// algorithm), the debounce and the throttle are the idioms Go programs write.
// The weighted semaphore is golang.org/x/sync/semaphore's
// algorithm written out (a mutex around the count and a list of waiters).
// The watch is Go's idiom for one (no package has it): an
// atomic.Pointer to the current node, a channel per node closed by the
// send that replaces it. One case per run; prints one line, ns per operation.
package main

import (
	"container/list"
	"context"
	"errors"
	"fmt"
	"math"
	"math/rand/v2"
	"os"
	"runtime"
	"strconv"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func report(what string, wall float64, ops int64) {
	fmt.Printf("coordination %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall*1e9/float64(ops), float64(ops)/wall, wall, cpuSeconds())
}

// The token bucket of x/time/rate
type limiter struct {
	mu     sync.Mutex
	limit  float64
	burst  int
	tokens float64
	last   time.Time
}

func newLimiter(limit float64, burst int) *limiter {
	return &limiter{limit: limit, burst: burst, tokens: float64(burst)}
}

func (l *limiter) advance(t time.Time) (time.Time, float64) {
	last := l.last
	if t.Before(last) {
		last = t
	}
	elapsed := t.Sub(last)
	tokens := l.tokens + elapsed.Seconds()*l.limit
	if b := float64(l.burst); tokens > b {
		tokens = b
	}
	return t, tokens
}

func (l *limiter) reserveN(t time.Time, n int, maxWait time.Duration) (bool, time.Time) {
	l.mu.Lock()
	defer l.mu.Unlock()
	t, tokens := l.advance(t)
	tokens -= float64(n)
	var wait time.Duration
	if tokens < 0 {
		wait = time.Duration(-tokens / l.limit * 1e9)
	}
	ok := n <= l.burst && wait <= maxWait
	if ok {
		l.last = t
		l.tokens = tokens
		return true, t.Add(wait)
	}
	return false, time.Time{}
}

func (l *limiter) allow() bool {
	ok, _ := l.reserveN(time.Now(), 1, 0)
	return ok
}

// SetLimit of x/time/rate: the tokens advanced to now under the old limit,
// then the new one
func (l *limiter) setLimit(limit float64) {
	l.mu.Lock()
	defer l.mu.Unlock()
	t, tokens := l.advance(time.Now())
	l.last = t
	l.tokens = tokens
	l.limit = limit
}

// The many side of the scenarios of many threads at once (RULES 7, DESIGN
// 1122): twice the cores, unless the case is given its k
func manyThreads() int64 {
	if len(os.Args) > 3 {
		if k, _ := strconv.ParseInt(os.Args[3], 10, 64); k > 0 {
			return k
		}
	}
	return 2 * int64(runtime.NumCPU())
}

// k goroutines, each running body, waited for
func onGoroutines(k int64, body func()) {
	var wg sync.WaitGroup
	for t := int64(0); t < k; t++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			body()
		}()
	}
	wg.Wait()
}

func (l *limiter) wait(ctx context.Context) error {
	select {
	case <-ctx.Done():
		return ctx.Err()
	default:
	}
	now := time.Now()
	ok, act := l.reserveN(now, 1, time.Duration(1<<62))
	if !ok {
		return fmt.Errorf("rate: wait exceeds burst")
	}
	d := act.Sub(now)
	if d <= 0 {
		return nil
	}
	t := time.NewTimer(d)
	defer t.Stop()
	select {
	case <-t.C:
		return nil
	case <-ctx.Done():
		return ctx.Err()
	}
}

// The group of x/sync/singleflight
type call struct {
	wg  sync.WaitGroup
	val int64
}

type group struct {
	mu sync.Mutex
	m  map[string]*call
}

func (g *group) do(key string, fn func() int64) int64 {
	g.mu.Lock()
	if g.m == nil {
		g.m = make(map[string]*call)
	}
	if c, ok := g.m[key]; ok {
		g.mu.Unlock()
		c.wg.Wait()
		return c.val
	}
	c := new(call)
	c.wg.Add(1)
	g.m[key] = c
	g.mu.Unlock()
	c.val = fn()
	g.mu.Lock()
	if g.m[key] == c {
		delete(g.m, key)
	}
	g.mu.Unlock()
	c.wg.Done()
	return c.val
}

// The work of a shared call: 2 us of the processor
func spin2us() int64 {
	until := time.Now().Add(2 * time.Microsecond)
	for time.Now().Before(until) {
	}
	return 1
}

// A retry with exponential backoff and full jitter
type policy struct {
	attempts   int
	maxElapsed time.Duration
	initial    time.Duration
	maxDelay   time.Duration
	multiplier float64
}

func defaultPolicy() policy {
	return policy{attempts: 5, initial: 100 * time.Millisecond, maxDelay: 10 * time.Second, multiplier: 2}
}

func retry[T any](ctx context.Context, p policy, f func() (T, error)) (T, error) {
	var start time.Time
	if p.maxElapsed > 0 {
		start = time.Now()
	}
	for n := 1; ; n++ {
		v, err := f()
		if err == nil {
			return v, nil
		}
		if p.attempts != 0 && n >= p.attempts {
			return v, err
		}
		d := float64(p.initial) * math.Pow(p.multiplier, float64(n-1))
		if d > float64(p.maxDelay) {
			d = float64(p.maxDelay)
		}
		wait := time.Duration(rand.Float64() * d)
		if p.maxElapsed > 0 && time.Since(start)+wait > p.maxElapsed {
			return v, err
		}
		if wait > 0 {
			t := time.NewTimer(wait)
			select {
			case <-t.C:
			case <-ctx.Done():
				t.Stop()
				return v, err
			}
		}
	}
}

var errBusy = errors.New("busy")

// The weighted semaphore of golang.org/x/sync/semaphore written out: a
// mutex around the size, the count taken and a list of the waiters, each
// with a channel closed when it is granted, served in order
type waiter struct {
	n     int64
	ready chan struct{}
}

type weighted struct {
	size    int64
	cur     int64
	mu      sync.Mutex
	waiters list.List
}

func newWeighted(n int64) *weighted {
	return &weighted{size: n}
}

func (s *weighted) acquire(ctx context.Context, n int64) error {
	s.mu.Lock()
	if s.size-s.cur >= n && s.waiters.Len() == 0 {
		s.cur += n
		s.mu.Unlock()
		return nil
	}
	if n > s.size {
		s.mu.Unlock()
		<-ctx.Done()
		return ctx.Err()
	}
	ready := make(chan struct{})
	w := waiter{n: n, ready: ready}
	elem := s.waiters.PushBack(w)
	s.mu.Unlock()
	select {
	case <-ctx.Done():
		s.mu.Lock()
		select {
		case <-ready:
			s.cur -= n
			s.notifyWaiters()
		default:
			s.waiters.Remove(elem)
		}
		s.mu.Unlock()
		return ctx.Err()
	case <-ready:
		return nil
	}
}

func (s *weighted) release(n int64) {
	s.mu.Lock()
	s.cur -= n
	s.notifyWaiters()
	s.mu.Unlock()
}

func (s *weighted) notifyWaiters() {
	for {
		next := s.waiters.Front()
		if next == nil {
			break
		}
		w := next.Value.(waiter)
		if s.size-s.cur < w.n {
			break
		}
		s.cur += w.n
		s.waiters.Remove(next)
		close(w.ready)
	}
}

// errgroup's SetLimit written out: a channel of tokens, a goroutine per child
type limitGroup struct {
	wg  sync.WaitGroup
	sem chan struct{}
}

func (g *limitGroup) Go(f func()) {
	g.sem <- struct{}{}
	g.wg.Add(1)
	go func() {
		defer func() { <-g.sem; g.wg.Done() }()
		f()
	}()
}

// A barrier, Go's idiom: a mutex, a condition and a generation
type barrier struct {
	mu    sync.Mutex
	cond  *sync.Cond
	n     int
	count int
	gen   int
}

func newBarrier(n int) *barrier {
	b := &barrier{n: n}
	b.cond = sync.NewCond(&b.mu)
	return b
}

func (b *barrier) wait() {
	b.mu.Lock()
	gen := b.gen
	b.count++
	if b.count == b.n {
		b.count = 0
		b.gen++
		b.cond.Broadcast()
	} else {
		for gen == b.gen {
			b.cond.Wait()
		}
	}
	b.mu.Unlock()
}

// A pool of resources as database/sql keeps one, written out: the idle ones
// on a buffered channel, the open ones counted under a mutex, a waiter's
// channel when max are open
type resPool struct {
	mu      sync.Mutex
	idle    []*int64
	open    int
	max     int
	waiters []chan *int64
	made    int64
}

func (p *resPool) get() *int64 {
	p.mu.Lock()
	if n := len(p.idle); n > 0 {
		r := p.idle[n-1]
		p.idle = p.idle[:n-1]
		p.mu.Unlock()
		return r
	}
	if p.open < p.max {
		p.open++
		p.made++
		p.mu.Unlock()
		v := p.made
		return &v
	}
	ch := make(chan *int64, 1)
	p.waiters = append(p.waiters, ch)
	p.mu.Unlock()
	return <-ch
}

func (p *resPool) put(r *int64) {
	p.mu.Lock()
	if len(p.waiters) > 0 {
		ch := p.waiters[0]
		p.waiters = p.waiters[1:]
		p.mu.Unlock()
		ch <- r
		return
	}
	p.idle = append(p.idle, r)
	p.mu.Unlock()
}

// sony/gobreaker's algorithm written out: a mutex around the state and the counts
type breaker struct {
	mu       sync.Mutex
	state    int
	requests int
	failures int
	expiry   time.Time
}

var errOpen = errors.New("open")

func (b *breaker) call(f func() (int64, error)) (int64, error) {
	b.mu.Lock()
	now := time.Now()
	if b.state == 1 && now.Before(b.expiry) {
		b.mu.Unlock()
		return 0, errOpen
	}
	b.requests++
	b.mu.Unlock()
	v, err := f()
	b.mu.Lock()
	if err != nil {
		b.failures++
		if b.requests >= 10 && b.failures*2 >= b.requests {
			b.state = 1
			b.expiry = time.Now().Add(30 * time.Second)
		}
	}
	b.mu.Unlock()
	return v, err
}

// A debounce, Go's idiom: one timer reset by every call
type debouncer struct {
	mu sync.Mutex
	t  *time.Timer
	d  time.Duration
	f  func()
}

func (b *debouncer) call() {
	b.mu.Lock()
	if b.t == nil {
		b.t = time.AfterFunc(b.d, b.f)
	} else {
		b.t.Reset(b.d)
	}
	b.mu.Unlock()
}

// A throttle, leading and trailing: the time of the last run under a mutex,
// a timer for the trailing one
type throttler struct {
	mu      sync.Mutex
	last    time.Time
	pending bool
	d       time.Duration
	f       func()
}

func (t *throttler) call() {
	t.mu.Lock()
	now := time.Now()
	if now.Sub(t.last) >= t.d {
		t.last = now
		t.mu.Unlock()
		go t.f()
		return
	}
	if !t.pending {
		t.pending = true
		time.AfterFunc(t.d-now.Sub(t.last), func() {
			t.mu.Lock()
			t.pending = false
			t.last = time.Now()
			t.mu.Unlock()
			t.f()
		})
	}
	t.mu.Unlock()
}

// The latest value and a channel closed when it is replaced
type wnode struct {
	v    int64
	ver  uint64
	done chan struct{}
}

type watch struct {
	p atomic.Pointer[wnode]
}

func newWatch(v int64) *watch {
	w := &watch{}
	w.p.Store(&wnode{v: v, done: make(chan struct{})})
	return w
}

func (w *watch) send(v int64) {
	n := &wnode{v: v, done: make(chan struct{})}
	for {
		old := w.p.Load()
		n.ver = old.ver + 1
		if w.p.CompareAndSwap(old, n) {
			close(old.done)
			return
		}
	}
}

// The receiver's cursor: waits for a version past seen, gives the newest
func (w *watch) changed(seen *uint64) int64 {
	n := w.p.Load()
	if n.ver == *seen {
		<-n.done
		n = w.p.Load()
	}
	*seen = n.ver
	return n.v
}

func pong(in, out *watch, n int64, first bool, res chan<- int64) {
	var sum int64
	var seen uint64
	for i := int64(0); i < n; i++ {
		if first {
			out.send(i)
		}
		sum += in.changed(&seen)
		if !first {
			out.send(i)
		}
	}
	res <- sum
}

func main() {
	what := "allow"
	if len(os.Args) > 1 {
		what = os.Args[1]
	}
	var n int64
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	var sum int64
	ctx := context.Background()
	switch what {
	case "allow": // tokens always there: 1e9 a second, a burst of 1e9
		if n == 0 {
			n = 20000000
		}
		l := newLimiter(1e9, 1000000000)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if l.allow() {
				sum++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "deny": // an empty bucket: 1 a second, burst 1, taken
		if n == 0 {
			n = 20000000
		}
		l := newLimiter(1, 1)
		l.allow()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if l.allow() {
				sum++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "allowpar": // 8 goroutines on one bucket, per call
		if n == 0 {
			n = 4000000
		}
		l := newLimiter(1e9, 1000000000)
		var wg sync.WaitGroup
		t0 := time.Now()
		for g := 0; g < 8; g++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				for i := int64(0); i < n; i++ {
					l.allow()
				}
			}()
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), 8*n)
	case "waitnow": // Wait with the tokens there
		if n == 0 {
			n = 5000000
		}
		l := newLimiter(1e9, 1000000000)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if l.wait(ctx) == nil {
				sum++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "paced": // Wait at 10000 a second, burst 1: per wait (100 us is exact)
		if n == 0 {
			n = 10000
		}
		l := newLimiter(10000, 1)
		l.allow()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if l.wait(ctx) == nil {
				sum++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "sfsolo", "sftask": // one caller, the function returns at once: a call made and ended
		if n == 0 {
			n = 5000000
		}
		var g group
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			v := i
			sum += g.do("key", func() int64 { return v })
		}
		report(what, time.Since(t0).Seconds(), n)
	case "sfpar": // 8 goroutines on 16 keys, per call
		if n == 0 {
			n = 1000000
		}
		var g group
		var wg sync.WaitGroup
		t0 := time.Now()
		for t := 0; t < 8; t++ {
			wg.Add(1)
			go func(t int) {
				defer wg.Done()
				keys := make([]string, 16)
				for k := range keys {
					keys[k] = strconv.Itoa(k)
				}
				for i := int64(0); i < n; i++ {
					v := i
					g.do(keys[(i+int64(t))&15], func() int64 { return v })
				}
			}(t)
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), 8*n)
	case "sfmany": // k goroutines (2 x the cores) on one key, the function returns at once: per call
		if n == 0 {
			n = 2000000
		}
		k := manyThreads()
		n -= n % k
		var g group
		t0 := time.Now()
		onGoroutines(k, func() {
			for i := int64(0); i < n/k; i++ {
				v := i
				g.do("key", func() int64 { return v })
			}
		})
		wall := time.Since(t0).Seconds()
		fmt.Printf("coordination sfmany threads=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpuSeconds())
	case "setlimitmany": // k goroutines (2 x the cores) on one bucket, SetLimit then Allow in turn: per pair
		if n == 0 {
			n = 1000000
		}
		k := manyThreads()
		n -= n % k
		lim := newLimiter(1e9, 1000000000)
		var total atomic.Int64
		t0 := time.Now()
		onGoroutines(k, func() {
			var s int64
			for i := int64(0); i < n/k; i++ {
				if i&1 != 0 {
					lim.setLimit(1e9)
				} else {
					lim.setLimit(2e9)
				}
				if lim.allow() {
					s++
				}
			}
			total.Add(s)
		})
		wall := time.Since(t0).Seconds()
		sum += total.Load()
		fmt.Printf("coordination setlimitmany threads=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpuSeconds())
	case "semth": // k goroutines (2 x the cores) on a semaphore of 4, acquire(1) and release(1): per pair
		if n == 0 {
			n = 2000000
		}
		k := manyThreads()
		n -= n % k
		sem := newWeighted(4)
		t0 := time.Now()
		onGoroutines(k, func() {
			for i := int64(0); i < n/k; i++ {
				sem.acquire(ctx, 1)
				sem.release(1)
			}
		})
		wall := time.Since(t0).Seconds()
		fmt.Printf("coordination semth threads=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpuSeconds())
	case "sfshared": // 8 goroutines on one key, the function 2 us of work: per caller's call
		if n == 0 {
			n = 500000
		}
		var g group
		var wg sync.WaitGroup
		t0 := time.Now()
		for t := 0; t < 8; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				for i := int64(0); i < n; i++ {
					g.do("key", spin2us)
				}
			}()
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), 8*n)
	case "retryok", "retrytask": // a value at once: per retry
		if n == 0 {
			n = 10000000
		}
		p := defaultPolicy()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			v := i
			r, _ := retry(ctx, p, func() (int64, error) { return v, nil })
			sum += r
		}
		report(what, time.Since(t0).Seconds(), n)
	case "semone": // acquire(1) and release(1) on one goroutine, nobody waiting
		if n == 0 {
			n = 20000000
		}
		sem := newWeighted(8)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			sem.acquire(ctx, 1)
			sem.release(1)
		}
		report(what, time.Since(t0).Seconds(), n)
	case "semweighted": // 8 goroutines, weights 1 to 8, a limit of 16: per acquire and release
		if n == 0 {
			n = 1000000
		}
		sem := newWeighted(16)
		var wg sync.WaitGroup
		t0 := time.Now()
		for g := int64(0); g < 8; g++ {
			wg.Add(1)
			go func(w int64) {
				defer wg.Done()
				for i := int64(0); i < n; i++ {
					sem.acquire(ctx, w)
					sem.release(w)
				}
			}(g + 1)
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), 8*n)
	case "watchsend": // a send with nobody waiting
		if n == 0 {
			n = 10000000
		}
		w := newWatch(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			w.send(i)
		}
		report(what, time.Since(t0).Seconds(), n)
		sum += w.p.Load().v
	case "watchload": // the newest value read
		if n == 0 {
			n = 50000000
		}
		w := newWatch(1)
		var seen uint64
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			nd := w.p.Load()
			seen = nd.ver
			sum += nd.v
		}
		report(what, time.Since(t0).Seconds(), n)
		sum += int64(seen)
	case "watchpong": // two goroutines, each waiting for the other's change: per round trip
		if n == 0 {
			n = 500000
		}
		a, b := newWatch(-1), newWatch(-1)
		res := make(chan int64, 2)
		t0 := time.Now()
		go pong(b, a, n, true, res)
		go pong(a, b, n, false, res)
		sum += <-res + <-res
		report(what, time.Since(t0).Seconds(), n)
	case "grouplimit": // 10000 children of a group of 8 at once, each yielding once: per child
		if n == 0 {
			n = 200000
		}
		g := &limitGroup{sem: make(chan struct{}, 8)}
		var done atomic.Int64
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			g.Go(func() { runtime.Gosched(); done.Add(1) })
		}
		g.wg.Wait()
		report(what, time.Since(t0).Seconds(), n)
		sum += done.Load()
	case "barrier": // 4 goroutines through a barrier: per phase
		if n == 0 {
			n = 200000
		}
		b := newBarrier(4)
		var wg sync.WaitGroup
		t0 := time.Now()
		for g := 0; g < 4; g++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				for i := int64(0); i < n; i++ {
					b.wait()
				}
			}()
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), n)
	case "poolget", "poolgetref": // a get and a put of an idle resource: per pair (the resource is a pointer: poolgetref, sgcl's pool of a tracked word, is the same work)
		if n == 0 {
			n = 10000000
		}
		p := &resPool{max: 4}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			r := p.get()
			sum += *r
			p.put(r)
		}
		report(what, time.Since(t0).Seconds(), n)
	case "poolpar": // 16 goroutines on a pool of 4: per get and put
		if n == 0 {
			n = 500000
		}
		p := &resPool{max: 4}
		var wg sync.WaitGroup
		t0 := time.Now()
		for g := 0; g < 16; g++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				for i := int64(0); i < n; i++ {
					r := p.get()
					runtime.Gosched()
					p.put(r)
				}
			}()
		}
		wg.Wait()
		report(what, time.Since(t0).Seconds(), 16*n)
	case "breaker": // a successful call through a closed breaker: per call
		if n == 0 {
			n = 20000000
		}
		b := &breaker{}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			v, _ := b.call(func() (int64, error) { return i, nil })
			sum += v
		}
		report(what, time.Since(t0).Seconds(), n)
	case "debounce": // calls of a debounce in a burst: per call
		if n == 0 {
			n = 10000000
		}
		var runs atomic.Int64
		d := &debouncer{d: time.Hour, f: func() { runs.Add(1) }}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			d.call()
		}
		report(what, time.Since(t0).Seconds(), n)
	case "throttle": // calls of a throttle in a burst: per call
		if n == 0 {
			n = 10000000
		}
		var runs atomic.Int64
		t := &throttler{d: time.Hour, f: func() { runs.Add(1) }}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			t.call()
		}
		report(what, time.Since(t0).Seconds(), n)
	case "retryfail": // three failures, then a value, waits of zero: per retry
		if n == 0 {
			n = 5000000
		}
		p := defaultPolicy()
		p.initial = 0
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			left := 3
			v := i
			r, _ := retry(ctx, p, func() (int64, error) {
				if left > 0 {
					left--
					return 0, errBusy
				}
				return v, nil
			})
			sum += r
		}
		report(what, time.Since(t0).Seconds(), n)
	default:
		fmt.Fprintln(os.Stderr, "unknown case", what)
		os.Exit(2)
	}
	if sum < 0 {
		fmt.Println(sum)
	}
}
