// The async module's counterparts in Go: goroutines on the runtime's
// scheduler, channels, time.After, sync.Cond, sync.Mutex and a pulled
// iterator (iter.Pull), one case per run (benchmarks/async/async.cpp
// has the SGCL side; the cases with no counterpart here, an executor's
// yield, its making, a strand and the scheduler's start and stop, are left out). Prints one line, ns per operation.
package main

import (
	"fmt"
	"iter"
	"net"
	"os"
	"runtime"
	"sort"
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
	fmt.Printf("async %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall*1e9/float64(ops), float64(ops)/wall, wall, cpuSeconds())
}

// Sleeps to a deadline n times in each of `tasks` goroutines: how late the
// wake is (the time read once the goroutine runs again, less the deadline),
// the median as ns/op, p90 and p99 beside it (benchmarks/async/async.cpp: sleeplat)
func sleeplat(n int64, us int64, tasks int) {
	d := time.Duration(us) * time.Microsecond
	if n == 0 {
		n = 1000000 / max(us, 1)
		n = min(max(n, 100), 20000)
		if tasks > 1 {
			n = max(n/4, 50)
		}
	}
	lat := make([][]int64, tasks)
	var wg sync.WaitGroup
	t0 := time.Now()
	for t := 0; t < tasks; t++ {
		wg.Add(1)
		go func(t int) {
			defer wg.Done()
			v := make([]int64, n)
			for i := int64(0); i < n; i++ {
				deadline := time.Now().Add(d)
				time.Sleep(time.Until(deadline))
				v[i] = int64(time.Since(deadline))
			}
			lat[t] = v
		}(t)
	}
	wg.Wait()
	wall := time.Since(t0).Seconds()
	var all []int64
	for _, v := range lat {
		all = append(all, v...)
	}
	sort.Slice(all, func(i, j int) bool { return all[i] < all[j] })
	at := func(p int) float64 { return float64(all[len(all)*p/100]) }
	fmt.Printf("async sleeplat d=%dus tasks=%d ns/op=%.0f p50=%.1fus p90=%.1fus p99=%.1fus wall=%.2fs cpu=%.2fs\n", us, tasks, at(50), at(50)/1e3, at(90)/1e3, at(99)/1e3, wall, cpuSeconds())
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

func counting(n int64) func(func(int64) bool) {
	return func(yield func(int64) bool) {
		for i := int64(0); i < n; i++ {
			if !yield(i) {
				return
			}
		}
	}
}

func main() {
	what := "yield"
	if len(os.Args) > 1 {
		what = os.Args[1]
	}
	var n int64
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	var sum int64
	switch what {
	case "yield": // runtime.Gosched in a goroutine
		if n == 0 {
			n = 2000000
		}
		done := make(chan struct{})
		t0 := time.Now()
		go func() {
			for i := int64(0); i < n; i++ {
				runtime.Gosched()
			}
			close(done)
		}()
		<-done
		report("yield", time.Since(t0).Seconds(), n)
	case "await", "spawn", "blocking", "blockingco": // a goroutine started and waited for, one at a time; for blocking and blockingco (spawn_blocking's job waited for from a thread and from a task) the same goroutine, Go's answer to a blocking call being a goroutine whose thread the runtime replaces while it is in the call
		if n == 0 {
			n = 500000
		}
		t0 := time.Now()
		r := make(chan int64)
		for i := int64(0); i < n; i++ {
			go func(v int64) { r <- v }(i)
			sum += <-r
		}
		report(what, time.Since(t0).Seconds(), n)
	case "fanout": // async fanout [n] [k]: a goroutine starts k goroutines (64) that send at once on one channel, then takes the k values, n rounds; per goroutine
		if n == 0 {
			n = 10000
		}
		k := int64(64)
		if len(os.Args) > 3 {
			k, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		done := make(chan int64)
		t0 := time.Now()
		go func() {
			var s int64
			r := make(chan int64, k)
			for round := int64(0); round < n; round++ {
				for i := int64(0); i < k; i++ {
					go func(v int64) { r <- v }(i)
				}
				for i := int64(0); i < k; i++ {
					s += <-r
				}
			}
			done <- s
		}()
		sum += <-done
		report("fanout", time.Since(t0).Seconds(), n*k)
	case "extwake": // a goroutine locked to its thread (runtime.LockOSThread, Go's nearest to a thread outside the scheduler) sends into a channel of one that another goroutine waits on, then spins on an atomic the receiver stores what it got into; per wake. The receiver is readied into the sender's P (runnext), which the spinning sender does not give up: another P steals it
		if n == 0 {
			n = 300000
		}
		time.AfterFunc(240*time.Second, func() { // the spins below wait for the receiver: past the deadline a FAILED line and status 124, as the SGCL side's bench::Deadline (DESIGN 808)
			fmt.Println("extwake FAILED: no end within 240 s")
			os.Exit(124)
		})
		ch := make(chan int64, 1)
		var seen atomic.Int64
		seen.Store(-1)
		go func() {
			for i := int64(0); i < n+1000; i++ {
				seen.Store(<-ch)
			}
		}()
		runtime.LockOSThread()
		for i := int64(0); i < 1000; i++ {
			ch <- i
			for seen.Load() != i {
			}
		}
		t0 := time.Now()
		for i := int64(1000); i < n+1000; i++ {
			ch <- i
			for seen.Load() != i {
			}
		}
		report("extwake", time.Since(t0).Seconds(), n)
		runtime.UnlockOSThread()
	case "blockingth": // async blockingth [n] [k]: the blocking case from k goroutines at once (2 x the cores): per goroutine started and waited for
		if n == 0 {
			n = 200000
		}
		k := manyThreads()
		n -= n % k
		t0 := time.Now()
		var wg sync.WaitGroup
		for t := int64(0); t < k; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				r := make(chan int64)
				for i := int64(0); i < n/k; i++ {
					go func(v int64) { r <- v & 7 }(i)
					<-r
				}
			}()
		}
		wg.Wait()
		wall := time.Since(t0).Seconds()
		fmt.Printf("async blockingth threads=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpuSeconds())
	case "extwakemany": // async extwakemany [n] [k]: k goroutines locked to their threads (2 x the cores), each sending into a channel of one that a goroutine of its own waits on and waiting for the answer on a channel: per wake (the sgcl side waits on an atomic)
		if n == 0 {
			n = 400000
		}
		k := manyThreads()
		n -= n % k
		t0 := time.Now()
		var wg sync.WaitGroup
		for t := int64(0); t < k; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				runtime.LockOSThread()
				defer runtime.UnlockOSThread()
				req := make(chan int64, 1)
				ans := make(chan int64, 1)
				go func() {
					for v := range req {
						ans <- v
					}
				}()
				for i := int64(0); i < n/k; i++ {
					req <- i
					<-ans
				}
				close(req)
			}()
		}
		wg.Wait()
		wall := time.Since(t0).Seconds()
		fmt.Printf("async extwakemany threads=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpuSeconds())
	case "descmany": // async descmany [n] [k]: k goroutines (2 x the cores) reading one byte at a time from one socket of a pair (a net.Conn, Go's fdMutex and pollDesc: one reader in the poller, the others queued on the read lock), the main goroutine writing a byte and waiting until a reader took it, n rounds; per round (the sgcl side: plain threads waiting through io's descriptor, benchmarks/async/async.cpp)
		if n == 0 {
			n = 100000
		}
		k := manyThreads()
		fds, err := syscall.Socketpair(syscall.AF_UNIX, syscall.SOCK_STREAM, 0)
		if err != nil {
			fmt.Fprintln(os.Stderr, "descmany: socketpair failed")
			os.Exit(1)
		}
		f := os.NewFile(uintptr(fds[1]), "reader")
		conn, err := net.FileConn(f) // a dup of the descriptor, non-blocking, in the poller
		f.Close()
		if err != nil {
			fmt.Fprintln(os.Stderr, "descmany: FileConn failed")
			os.Exit(1)
		}
		got := make(chan struct{}, k)
		var wg sync.WaitGroup
		for t := int64(0); t < k; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				b := make([]byte, 1)
				for {
					if m, err := conn.Read(b); err != nil {
						return
					} else if m == 1 {
						got <- struct{}{}
					}
				}
			}()
		}
		b := []byte{'x'}
		round := func() {
			syscall.Write(fds[0], b)
			<-got
		}
		for w := 0; w < 1000; w++ {
			round()
		}
		times := make([]int64, n) // each round's time, for its median and its 90th and 99th percentile
		cpu0 := cpuSeconds()
		t0 := time.Now()
		last := t0
		for i := int64(0); i < n; i++ {
			round()
			now := time.Now()
			times[i] = now.Sub(last).Nanoseconds()
			last = now
		}
		wall := time.Since(t0).Seconds()
		cpu := cpuSeconds() - cpu0
		conn.Close()
		wg.Wait()
		syscall.Close(fds[0])
		sort.Slice(times, func(a, b int) bool { return times[a] < times[b] })
		at := func(q float64) int64 {
			i := int64(float64(n) * q)
			if i > n-1 {
				i = n - 1
			}
			return times[i]
		}
		fmt.Printf("async descmany threads=%d ns/op=%.1f p50=%d p90=%d p99=%d cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), at(0.5), at(0.9), at(0.99), cpu*1e9/float64(n), wall, cpu)
	case "descaway": // async descaway [n] [k] [away]: descmany's k goroutines (2 x the cores), but a goroutine that read a byte stays away until `away` (12) more bytes were read by the others, parked on a channel of its own that the one read ending its absence sends on: the shape of a pool on one descriptor; per round (the sgcl side: plain threads, the one away asleep on a word through the kernel, benchmarks/async/async.cpp; the away goroutine's wake is a goroutine's, not a thread's)
		if n == 0 {
			n = 100000
		}
		k := manyThreads()
		away := int64(12)
		if len(os.Args) > 4 {
			if a, _ := strconv.ParseInt(os.Args[4], 10, 64); a > 0 {
				away = a
			}
		}
		if k < 2 || away >= k {
			fmt.Fprintln(os.Stderr, "descaway: k >= 2 goroutines and 1 <= away < k")
			os.Exit(2)
		}
		fds, err := syscall.Socketpair(syscall.AF_UNIX, syscall.SOCK_STREAM, 0)
		if err != nil {
			fmt.Fprintln(os.Stderr, "descaway: socketpair failed")
			os.Exit(1)
		}
		f := os.NewFile(uintptr(fds[1]), "reader")
		conn, err := net.FileConn(f) // a dup of the descriptor, non-blocking, in the poller
		f.Close()
		if err != nil {
			fmt.Fprintln(os.Stderr, "descaway: FileConn failed")
			os.Exit(1)
		}
		const warm = 1000
		// tickets[r]: the channel of the goroutine that read byte r, or the released mark when the reader of byte
		// r + away came first
		tickets := make([]atomic.Pointer[chan struct{}], warm+n+2)
		releasedMark := make(chan struct{})
		var count atomic.Int64
		stop := make(chan struct{})
		release := func(r int64) {
			t := &tickets[r]
			for {
				p := t.Load()
				if p == nil {
					if t.CompareAndSwap(nil, &releasedMark) {
						return
					}
				} else {
					*p <- struct{}{}
					return
				}
			}
		}
		got := make(chan struct{}, k)
		var wg sync.WaitGroup
		for t := int64(0); t < k; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				b := make([]byte, 1)
				own := make(chan struct{}, 1)
				for {
					m, err := conn.Read(b)
					if err != nil {
						return
					}
					if m == 1 {
						mine := count.Add(1)
						got <- struct{}{}
						if mine > away {
							release(mine - away)
						}
						if tickets[mine].CompareAndSwap(nil, &own) {
							select {
							case <-own:
							case <-stop:
								return
							}
						}
					}
				}
			}()
		}
		b := []byte{'x'}
		round := func() {
			syscall.Write(fds[0], b)
			<-got
		}
		for w := 0; w < warm; w++ {
			round()
		}
		times := make([]int64, n)
		cpu0 := cpuSeconds()
		t0 := time.Now()
		last := t0
		for i := int64(0); i < n; i++ {
			round()
			now := time.Now()
			times[i] = now.Sub(last).Nanoseconds()
			last = now
		}
		wall := time.Since(t0).Seconds()
		cpu := cpuSeconds() - cpu0
		close(stop)
		conn.Close()
		wg.Wait()
		syscall.Close(fds[0])
		sort.Slice(times, func(a, b int) bool { return times[a] < times[b] })
		at := func(q float64) int64 {
			i := int64(float64(n) * q)
			if i > n-1 {
				i = n - 1
			}
			return times[i]
		}
		fmt.Printf("async descaway threads=%d away=%d ns/op=%.1f p50=%d p90=%d p99=%d cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", k, away, wall*1e9/float64(n), at(0.5), at(0.9), at(0.99), cpu*1e9/float64(n), wall, cpu)
	case "descsend": // async descsend [n]: a goroutine writing n MiB into one socket of a pair through a net.Conn, 64 KiB a call (Go's poller waits for room), against a reader on a goroutine of its own taking 4 KiB a call with a blocking read; per MiB (the sgcl side: a plain thread waiting through io's descriptor, benchmarks/async/async.cpp)
		if n <= 4 {
			n = 512
		}
		fds, err := syscall.Socketpair(syscall.AF_UNIX, syscall.SOCK_STREAM, 0)
		if err != nil {
			fmt.Fprintln(os.Stderr, "descsend: socketpair failed")
			os.Exit(1)
		}
		f := os.NewFile(uintptr(fds[1]), "writer")
		conn, err := net.FileConn(f) // a dup of the descriptor, non-blocking, in the poller
		f.Close()
		if err != nil {
			fmt.Fprintln(os.Stderr, "descsend: FileConn failed")
			os.Exit(1)
		}
		total := n << 20
		done := make(chan struct{})
		go func() {
			b := make([]byte, 4096)
			for got := int64(0); got < total; {
				m, err := syscall.Read(fds[0], b)
				if err != nil || m <= 0 {
					break
				}
				got += int64(m)
			}
			close(done)
		}()
		block := make([]byte, 65536)
		writeAll := func(bytes int64) {
			for sent := int64(0); sent < bytes; {
				c := min(int64(len(block)), bytes-sent)
				m, err := conn.Write(block[:c])
				if err != nil {
					fmt.Fprintln(os.Stderr, "descsend: write failed")
					os.Exit(1)
				}
				sent += int64(m)
			}
		}
		writeAll(4 << 20)
		measured := total - (4 << 20)
		cpu0 := cpuSeconds()
		t0 := time.Now()
		writeAll(measured)
		wall := time.Since(t0).Seconds()
		cpu := cpuSeconds() - cpu0
		<-done
		conn.Close()
		syscall.Close(fds[0])
		mib := float64(measured) / float64(1<<20)
		fmt.Printf("async descsend mib=%.0f ns/op=%.1f cpu-per-mib=%.1f wall=%.2fs cpu=%.2fs\n", mib, wall*1e9/mib, cpu*1e9/mib, wall, cpu)
	case "descturn": // async descturn [n] [m]: one goroutine reading m sockets (16) in turn through net.Conns, a byte a round from the main goroutine to the next socket, n rounds; per round (the sgcl side: one plain thread waiting through io's descriptors, benchmarks/async/async.cpp)
		if n == 0 {
			n = 100000
		}
		m := int64(16)
		if len(os.Args) > 3 {
			if v, _ := strconv.ParseInt(os.Args[3], 10, 64); v > 0 {
				m = v
			}
		}
		peers := make([]int, m)
		conns := make([]net.Conn, m)
		for i := int64(0); i < m; i++ {
			fds, err := syscall.Socketpair(syscall.AF_UNIX, syscall.SOCK_STREAM, 0)
			if err != nil {
				fmt.Fprintln(os.Stderr, "descturn: socketpair failed")
				os.Exit(1)
			}
			f := os.NewFile(uintptr(fds[1]), "reader")
			conn, err := net.FileConn(f)
			f.Close()
			if err != nil {
				fmt.Fprintln(os.Stderr, "descturn: FileConn failed")
				os.Exit(1)
			}
			peers[i] = fds[0]
			conns[i] = conn
		}
		got := make(chan struct{}, 1)
		go func() {
			b := make([]byte, 1)
			for r := int64(0); ; r++ {
				if _, err := conns[r%m].Read(b); err != nil {
					return
				}
				got <- struct{}{}
			}
		}()
		b := []byte{'x'}
		r := int64(0)
		round := func() {
			syscall.Write(peers[r%m], b)
			r++
			<-got
		}
		for w := 0; w < 1000; w++ {
			round()
		}
		cpu0 := cpuSeconds()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			round()
		}
		wall := time.Since(t0).Seconds()
		cpu := cpuSeconds() - cpu0
		for i := int64(0); i < m; i++ {
			conns[i].Close()
			syscall.Close(peers[i])
		}
		fmt.Printf("async descturn numbers=%d ns/op=%.1f cpu-per-round=%.1f wall=%.2fs cpu=%.2fs\n", m, wall*1e9/float64(n), cpu*1e9/float64(n), wall, cpu)
	case "blockingpaced": // the blocking case once a millisecond (benchmarks/async/async.cpp: blockingpaced), per call
		if n == 0 {
			n = 300
		}
		t0 := time.Now()
		r := make(chan int64)
		for i := int64(0); i < n; i++ {
			go func(v int64) { r <- v & 7 }(i)
			sum += <-r
			time.Sleep(time.Millisecond)
		}
		report(what, time.Since(t0).Seconds(), n)
	case "blockingburst": // 64 goroutines started at once, then their results taken, n rounds; per goroutine
		if n == 0 {
			n = 4000
		}
		t0 := time.Now()
		r := make(chan int64, 64)
		for i := int64(0); i < n; i++ {
			for k := int64(0); k < 64; k++ {
				go func(v int64) { r <- v }(k)
			}
			for k := 0; k < 64; k++ {
				sum += <-r
			}
		}
		report(what, time.Since(t0).Seconds(), 64*n)
	case "goblocking": // 64 goroutines started at once, each counting itself, the main goroutine yielding until the count says they ran, n rounds; per goroutine (sgcl: go_blocking)
		if n == 0 {
			n = 4000
		}
		t0 := time.Now()
		var ran atomic.Int64
		for i := int64(0); i < n; i++ {
			for k := int64(0); k < 64; k++ {
				go func(v int64) {
					if v >= 0 {
						ran.Add(1)
					}
				}(k)
			}
			for ran.Load() < 64*(i+1) {
				runtime.Gosched()
			}
		}
		sum = ran.Load()
		report(what, time.Since(t0).Seconds(), 64*n)
	case "blockingmany": // async blockingmany [n] [k]: k goroutines (8), each starting 64 goroutines at once and taking their results, n rounds in all; per goroutine
		if n == 0 {
			n = 4000
		}
		k := int64(8)
		if len(os.Args) > 3 {
			k, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if k <= 0 {
			k = 8
		}
		n -= n % k
		t0 := time.Now()
		sums := make(chan int64, k)
		for t := int64(0); t < k; t++ {
			go func() {
				var s int64
				r := make(chan int64, 64)
				for i := int64(0); i < n/k; i++ {
					for j := int64(0); j < 64; j++ {
						go func(v int64) { r <- v }(j)
					}
					for j := 0; j < 64; j++ {
						s += <-r
					}
				}
				sums <- s
			}()
		}
		for t := int64(0); t < k; t++ {
			sum += <-sums
		}
		report(what, time.Since(t0).Seconds(), 64*n)
	case "fanoutmany": // async fanoutmany [n] [k]: k goroutines (runtime.NumCPU()), each starting 64 goroutines at once and taking their results, n rounds in all: the children wait in their starter's P and the other Ps steal them (benchmarks/async/async.cpp: fanoutmany); per goroutine
		if n == 0 {
			n = 100000
		}
		k := int64(runtime.NumCPU())
		if len(os.Args) > 3 {
			k, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if k <= 0 {
			k = int64(runtime.NumCPU())
		}
		n -= n % k
		t0 := time.Now()
		sums := make(chan int64, k)
		for t := int64(0); t < k; t++ {
			go func() {
				var s int64
				r := make(chan int64, 64)
				for i := int64(0); i < n/k; i++ {
					for j := int64(0); j < 64; j++ {
						go func(v int64) { r <- v }(j)
					}
					for j := 0; j < 64; j++ {
						s += <-r
					}
				}
				sums <- s
			}()
		}
		for t := int64(0); t < k; t++ {
			sum += <-sums
		}
		report(what, time.Since(t0).Seconds(), 64*n)
	case "whenall": // two goroutines and a WaitGroup, per goroutine
		if n == 0 {
			n = 500000
		}
		t0 := time.Now()
		var a, b int64
		for i := int64(0); i < n; i++ {
			var wg sync.WaitGroup
			wg.Add(2)
			go func() { a = i; wg.Done() }()
			go func() { b = i; wg.Done() }()
			wg.Wait()
			sum += a + b
		}
		report("whenall", time.Since(t0).Seconds(), 2*n)
	case "timeout": // a goroutine that answers at once, raced against time.After(1h)
		if n == 0 {
			n = 200000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			r := make(chan int64, 1)
			go func(v int64) { r <- v }(i)
			select {
			case v := <-r:
				sum += v
			case <-time.After(time.Hour):
			}
		}
		report("timeout", time.Since(t0).Seconds(), n)
	case "after", "at": // n timers an hour and up to 18 minutes ahead, kept (Go 1.23 collects a timer nobody holds), the runtime's heap of the main goroutine's P growing from none to n; per add (sgcl: after(d), at(now + d))
		if n == 0 {
			n = 1000000
		}
		ts := make([]*time.Timer, 0, n)
		now := time.Now()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			d := time.Hour + time.Duration((uint64(i)*2654435761)&0xffffffffff)
			if what == "at" {
				d = time.Until(now.Add(d))
			}
			ts = append(ts, time.NewTimer(d))
		}
		report(what, time.Since(t0).Seconds(), n)
		for _, t := range ts {
			t.Stop()
		}
		sum += int64(len(ts))
	case "every": // a goroutine looping on a time.Ticker of an hour and a stop channel, started and stopped: per pair (sgcl: every(1h, f) and request_stop)
		if n == 0 {
			n = 200000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			stop := make(chan struct{})
			go func() {
				t := time.NewTicker(time.Hour)
				defer t.Stop()
				for {
					select {
					case <-t.C: // never within the run
					case <-stop:
						return
					}
				}
			}()
			close(stop)
		}
		report("every", time.Since(t0).Seconds(), n)
	case "timersmany": // async timersmany [n] [k]: k goroutines (twice the cores), each arming a timer an hour ahead and stopping it (time.AfterFunc, Stop) n times in all: per pair, the wall time of the whole run (sgcl: plain threads, stop_after and request_stop)
		if n == 0 {
			n = 2000000
		}
		k := manyThreads()
		var stopped atomic.Int64
		var wg sync.WaitGroup
		t0 := time.Now()
		for j := int64(0); j < k; j++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				c := int64(0)
				for i := int64(0); i < n/k; i++ {
					t := time.AfterFunc(time.Hour, func() {})
					if t.Stop() {
						c++
					}
				}
				stopped.Add(c)
			}()
		}
		wg.Wait()
		report("timersmany", time.Since(t0).Seconds(), (n/k)*k)
		sum += stopped.Load()
	case "timersgrow": // async timersgrow [n] [k]: k goroutines (twice the cores), each arming n/k timers an hour ahead at once and keeping them, then stopping them all (time.AfterFunc, Stop): per timer, the wall time of the whole run (sgcl: plain threads on one shard, stop_after kept, request_stop)
		if n == 0 {
			n = 1000000
		}
		k := manyThreads()
		var stopped atomic.Int64
		var wg sync.WaitGroup
		t0 := time.Now()
		for j := int64(0); j < k; j++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				held := make([]*time.Timer, 0, n/k)
				for i := int64(0); i < n/k; i++ {
					held = append(held, time.AfterFunc(time.Hour, func() {}))
				}
				c := int64(0)
				for _, t := range held {
					if t.Stop() {
						c++
					}
				}
				stopped.Add(c)
			}()
		}
		wg.Wait()
		report("timersgrow", time.Since(t0).Seconds(), (n/k)*k)
		sum += stopped.Load()
	case "select": // a channel with an element beside time.After(1h)
		if n == 0 {
			n = 500000
		}
		ch := make(chan int64, 1)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			ch <- i
			select {
			case v := <-ch:
				sum += v
			case <-time.After(time.Hour):
			}
		}
		report("select", time.Since(t0).Seconds(), n)
	case "cv": // a turn handed between two goroutines through sync.Cond
		if n == 0 {
			n = 200000
		}
		var m sync.Mutex
		cv := sync.NewCond(&m)
		turn := 0
		side := func(mine int, done chan<- struct{}) {
			for i := int64(0); i < n; i++ {
				m.Lock()
				for turn%2 != mine {
					cv.Wait()
				}
				turn++
				cv.Signal()
				m.Unlock()
			}
			done <- struct{}{}
		}
		done := make(chan struct{}, 2)
		t0 := time.Now()
		go side(0, done)
		go side(1, done)
		<-done
		<-done
		report("cv", time.Since(t0).Seconds(), 2*n)
	case "pingpong": // two goroutines over two unbuffered channels, per hop
		if n == 0 {
			n = 500000
		}
		a, b := make(chan int64), make(chan int64)
		done := make(chan struct{}, 2)
		t0 := time.Now()
		go func() {
			for i := int64(0); i < n; i++ {
				a <- i
				<-b
			}
			done <- struct{}{}
		}()
		go func() {
			for i := int64(0); i < n; i++ {
				<-a
				b <- i
			}
			done <- struct{}{}
		}()
		<-done
		<-done
		report("pingpong", time.Since(t0).Seconds(), 2*n)
	case "pingpongth": // pingpong (a goroutine is both a task and a thread: sgcl's blocking forms on two threads)
		if n == 0 {
			n = 200000
		}
		a, b := make(chan int64), make(chan int64)
		done := make(chan struct{}, 2)
		t0 := time.Now()
		go func() {
			for i := int64(0); i < n; i++ {
				a <- i
				<-b
			}
			done <- struct{}{}
		}()
		go func() {
			for i := int64(0); i < n; i++ {
				<-a
				b <- i
			}
			done <- struct{}{}
		}()
		<-done
		<-done
		report("pingpongth", time.Since(t0).Seconds(), 2*n)
	case "selpingpong", "selpingpongth": // pingpong with every receive a select of the channel and one that never comes (a goroutine is both a task and a thread), per hop
		if n == 0 {
			n = 300000
			if what == "selpingpongth" {
				n = 200000
			}
		}
		a, b, never := make(chan int64), make(chan int64), make(chan int64)
		done := make(chan struct{}, 2)
		t0 := time.Now()
		go func() {
			for i := int64(0); i < n; i++ {
				a <- i
				select {
				case <-b:
				case <-never:
				}
			}
			done <- struct{}{}
		}()
		go func() {
			for i := int64(0); i < n; i++ {
				select {
				case <-a:
				case <-never:
				}
				b <- i
			}
			done <- struct{}{}
		}()
		<-done
		<-done
		report(what, time.Since(t0).Seconds(), 2*n)
	case "selmanyth": // async selmanyth [n] [k]: k goroutines (runtime.NumCPU()) receiving by a select of an unbuffered channel and one that never comes, k goroutines sending n values in all; per value
		if n == 0 {
			n = 400000
		}
		k := int64(runtime.NumCPU())
		if len(os.Args) > 3 {
			if v, err := strconv.ParseInt(os.Args[3], 10, 64); err == nil && v > 0 {
				k = v
			}
		}
		ch, never := make(chan int64), make(chan int64)
		var got atomic.Int64
		var rw, sw sync.WaitGroup
		t0 := time.Now()
		for r := int64(0); r < k; r++ {
			rw.Add(1)
			go func() {
				defer rw.Done()
				for {
					select {
					case _, ok := <-ch:
						if !ok {
							return
						}
						got.Add(1)
					case <-never:
					}
				}
			}()
		}
		for s := int64(0); s < k; s++ {
			sw.Add(1)
			go func(s int64) {
				defer sw.Done()
				for i := s; i < n; i += k {
					ch <- i
				}
			}(s)
		}
		sw.Wait()
		close(ch)
		rw.Wait()
		if got.Load() != n {
			fmt.Printf("async selmanyth FAILED: %d of %d received\n", got.Load(), n)
			return
		}
		report("selmanyth", time.Since(t0).Seconds(), n)
	case "generator": // a generator pulled a value at a time (iter.Pull): the producer runs on a coroutine of its own and the consumer and it hand control to each other per value, as the async::generator and its co_await g.next() do. A range-over-func loop (for v := range counting(n)) is not this work: the compiler inlines the iterator and the loop body into one plain loop (0.3 ns a value), which no coroutine generator can be
		if n == 0 {
			n = 2000000
		}
		t0 := time.Now()
		next, stop := iter.Pull(counting(n))
		for {
			v, ok := next()
			if !ok {
				break
			}
			sum += v
		}
		stop()
		report("generator", time.Since(t0).Seconds(), n)
	case "mutex", "mutexth": // sync.Mutex, uncontended (a goroutine is both a task and a thread)
		if n == 0 {
			n = 2000000
		}
		var m sync.Mutex
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			m.Lock()
			sum += i
			m.Unlock()
		}
		report(what, time.Since(t0).Seconds(), n)
	case "sleeplat": // async sleeplat [n] [us] [tasks]
		us, tasks := int64(1000), 1
		if len(os.Args) > 3 {
			us, _ = strconv.ParseInt(os.Args[3], 10, 64)
		}
		if len(os.Args) > 4 {
			tasks, _ = strconv.Atoi(os.Args[4])
		}
		sleeplat(n, us, tasks)
	default:
		fmt.Fprintln(os.Stderr, "unknown case", what)
		os.Exit(2)
	}
	if sum == -1 {
		fmt.Print("?")
	}
}
