// The twin of the module's pingpong_thread and pingpong_threadmany (package
// 1443, DESIGN 1443): a net client's blocking loop, 64 B there and back over
// a TCP connection on the loopback, client and server goroutines with
// blocking Read and Write (Go has no plain thread apart from its
// goroutines: the work is pingpong's, written as a client loop that keeps
// each round trip's time). k pairs at once, n round trips in all, after a
// warm-up of 1000 a client. Prints one line: ns per round trip, the median
// and the 90th and 99th percentile of the clients' round trips, the
// process's processor time a round trip. The module's pingpong_thread_tasks
// (a server of tasks) has this pingpong_thread beside it.

package main

import (
	"fmt"
	"io"
	"net"
	"sort"
	"sync"
	"time"
)

func pingpongOnGoroutines(what string, n int64, k int64) bool {
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		return false
	}
	clients := make([]net.Conn, k)
	var servers sync.WaitGroup
	for i := int64(0); i < k; i++ {
		c, err := net.Dial("tcp", l.Addr().String())
		if err != nil {
			return false
		}
		clients[i] = c
		a, err := l.Accept()
		if err != nil {
			return false
		}
		servers.Add(1)
		go func() {
			defer servers.Done()
			b := make([]byte, 64)
			for {
				m, err := a.Read(b)
				if err != nil || m == 0 {
					break
				}
				if _, err := a.Write(b[:m]); err != nil {
					break
				}
			}
			a.Close()
		}()
	}
	each := n / k
	run := func(rounds int64, times []uint32) int64 {
		var wg sync.WaitGroup
		var mu sync.Mutex
		done := int64(0)
		for i := int64(0); i < k; i++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				b := make([]byte, 64)
				ok := int64(0)
				last := time.Now()
				for r := int64(0); r < rounds; r++ {
					if _, err := clients[i].Write(b); err != nil {
						break
					}
					if _, err := io.ReadFull(clients[i], b); err != nil {
						break
					}
					now := time.Now()
					times[i*rounds+r] = uint32(min(now.Sub(last).Nanoseconds(), 0xffffffff))
					last = now
					ok++
				}
				mu.Lock()
				done += ok
				mu.Unlock()
			}()
		}
		wg.Wait()
		return done
	}
	run(1000, make([]uint32, 1000*k))
	times := make([]uint32, each*k)
	cpu0 := cpuSeconds()
	t0 := time.Now()
	done := run(each, times)
	wall := time.Since(t0).Seconds()
	cpu := cpuSeconds() - cpu0
	for _, c := range clients {
		c.Close()
	}
	servers.Wait()
	l.Close()
	all := each * k
	sort.Slice(times, func(a, b int) bool { return times[a] < times[b] })
	at := func(q float64) float64 {
		i := int(float64(len(times)) * q)
		if i >= len(times) {
			i = len(times) - 1
		}
		return float64(times[i])
	}
	report(what, wall, float64(all), fmt.Sprintf(" threads=%d p50=%.0f p90=%.0f p99=%.0f cpu-per-round=%.1f", k, at(0.5), at(0.9), at(0.99), cpu*1e9/float64(all)))
	return done == all
}
