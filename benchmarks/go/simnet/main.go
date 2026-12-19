// The Go side of bench_simnet (benchmarks/net/simnet.cpp): net.Pipe, Go's
// connection in memory, for the cases of the module's simulated network.
//
//	simnet pingpong [n]   64 B there and back over net.Pipe, both ends goroutines: per round trip
//	simnet pingpongmany [n] [k]  pingpong over k net.Pipe pairs at once (2 x the cores): per round trip of all
//	simnet stream [mb]    mb megabytes one way over net.Pipe, 32 KB writes: per byte, and GB/s
//	simnet lines [n]      n lines of 64 B (the new line counted) one way over net.Pipe, written 32 KB at a
//	                      time, read by bufio.Reader's ReadString: per line
//
// Both are net.Pipe one way or both ways, a rendezvous without a buffer:
// the twins of bench_simnet's pipe_pingpong and pipe_stream (over
// connection::in_memory, the same rendezvous); compare.sh also sets them
// beside pingpong and stream over the simulated network, whose
// connections buffer a direction (256 KB) and copy each write twice,
// which is not like for like.
package main

import (
	"bufio"
	"fmt"
	"io"
	"net"
	"os"
	"runtime"
	"strconv"
	"sync"
	"syscall"
	"time"
)

func cpu() float64 {
	var r syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &r)
	return float64(r.Utime.Sec+r.Stime.Sec) + float64(r.Utime.Usec+r.Stime.Usec)*1e-6
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: simnet <pingpong|stream|lines> [n]")
		os.Exit(2)
	}
	arg := func(def int64) int64 {
		if len(os.Args) > 2 {
			v, _ := strconv.ParseInt(os.Args[2], 10, 64)
			return v
		}
		return def
	}
	a, b := net.Pipe()
	switch os.Args[1] {
	case "pingpong":
		n := arg(1000000)
		go func() {
			buf := make([]byte, 64)
			for {
				if _, err := io.ReadFull(b, buf); err != nil {
					return
				}
				if _, err := b.Write(buf); err != nil {
					return
				}
			}
		}()
		buf := make([]byte, 64)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			a.Write(buf)
			io.ReadFull(a, buf)
		}
		wall := time.Since(t0).Seconds()
		fmt.Printf("simnet pingpong ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", wall*1e9/float64(n), float64(n)/wall, wall, cpu())
	case "pingpongmany":
		n := arg(1000000)
		k := int64(2 * runtime.NumCPU())
		if len(os.Args) > 3 {
			if v, _ := strconv.ParseInt(os.Args[3], 10, 64); v > 0 {
				k = v
			}
		}
		n -= n % k
		var wg sync.WaitGroup
		t0 := time.Now()
		for t := int64(0); t < k; t++ {
			x, y := net.Pipe()
			go func() {
				buf := make([]byte, 64)
				for {
					if _, err := io.ReadFull(y, buf); err != nil {
						return
					}
					if _, err := y.Write(buf); err != nil {
						return
					}
				}
			}()
			wg.Add(1)
			go func() {
				defer wg.Done()
				buf := make([]byte, 64)
				for i := int64(0); i < n/k; i++ {
					x.Write(buf)
					io.ReadFull(x, buf)
				}
				x.Close()
			}()
		}
		wg.Wait()
		wall := time.Since(t0).Seconds()
		fmt.Printf("simnet pingpongmany pairs=%d ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", k, wall*1e9/float64(n), float64(n)/wall, wall, cpu())
	case "stream":
		bytes := arg(1024) << 20
		done := make(chan int64)
		go func() {
			buf := make([]byte, 32*1024)
			var total int64
			for {
				n, err := b.Read(buf)
				total += int64(n)
				if err != nil {
					done <- total
					return
				}
			}
		}()
		buf := make([]byte, 32*1024)
		t0 := time.Now()
		for sent := int64(0); sent < bytes; sent += int64(len(buf)) {
			a.Write(buf)
		}
		a.Close()
		got := <-done
		wall := time.Since(t0).Seconds()
		if got != bytes {
			os.Exit(1)
		}
		fmt.Printf("simnet stream ns/op=%.3f GB/s=%.2f wall=%.2fs cpu=%.2fs\n", wall*1e9/float64(bytes), float64(bytes)/wall/1e9, wall, cpu())
	case "lines":
		n := arg(1000000)
		const lineBytes = 64
		done := make(chan int64)
		go func() {
			r := bufio.NewReader(b)
			var lines int64
			for {
				line, err := r.ReadString('\n')
				if err != nil {
					done <- lines
					return
				}
				if len(line) != lineBytes {
					done <- -1
					return
				}
				lines++
			}
		}()
		buf := make([]byte, 32*1024)
		for i := range buf {
			if i%lineBytes == lineBytes-1 {
				buf[i] = '\n'
			} else {
				buf[i] = byte('a' + i%26)
			}
		}
		perWrite := int64(len(buf) / lineBytes)
		t0 := time.Now()
		for sent := int64(0); sent < n; sent += perWrite {
			k := min(perWrite, n-sent)
			a.Write(buf[:k*lineBytes])
		}
		a.Close()
		got := <-done
		wall := time.Since(t0).Seconds()
		if got != n {
			os.Exit(1)
		}
		fmt.Printf("simnet lines ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", wall*1e9/float64(n), float64(n)/wall, wall, cpu())
	default:
		fmt.Fprintln(os.Stderr, "usage: simnet <pingpong|stream|lines> [n]")
		os.Exit(2)
	}
}
