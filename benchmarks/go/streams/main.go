// The io module's stream counterparts in Go: the per-buffer cost of a read
// through the io.Reader interface against the concrete type, io.ReadAll,
// io.Copy, a write of text; one case per run (benchmarks/io/io.cpp has the
// SGCL side: the same sizes, the values of io in place of the interfaces).
// Prints one line, ns per operation.
//
//	streams read4k      a 4 KB read of a 1 MB file, *os.File directly
//	streams readvalue   the same read through an io.Reader interface value
//	streams readbuf     a 64-byte read of a 1 MB bytes.Reader directly, the Reset not timed
//	streams readbufvalue the same through io.Reader
//	streams readall     io.ReadAll of a 1 MB bytes.Reader
//	streams copybuf     io.Copy of a 1 MB bytes.Reader into io.Discard
//	streams copyfile    io.Copy of a 1 MB file into /dev/null
//	streams writetext   a write of a 24-byte literal into a bytes.Buffer through io.Writer
//	streams nullwrite64k a 64 KB write to /dev/null, *os.File directly
//	streams nullwrite64  a 64-byte write to /dev/null, *os.File directly
//
// The reads through io.Reader run in functions the compiler does not
// inline (readsOf, timedReadsOf): in the loop beside the assignment the
// compiler saw the concrete type and devirtualized the call
// ("devirtualizing r.Read to *bytes.Reader", -gcflags=-m), so the case
// measured a direct call, while SGCL's io::reader value is an indirect
// call through its table. readbuf's and readbufvalue's clock stops for the
// Reset, as SGCL's stops for its io::buffer's refill, a copy of the
// megabyte that Reset does not make.
package main

import (
	"bytes"
	"fmt"
	"io"
	"os"
	"strconv"
	"strings"
	"syscall"
	"time"
)

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func report(what string, wall float64, ops int64) {
	fmt.Printf("io %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall*1e9/float64(ops), float64(ops)/wall, wall, cpuSeconds())
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: streams CASE [n]")
		os.Exit(2)
	}
	what := os.Args[1]
	n := int64(0)
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	megabyte := []byte(strings.Repeat("x", 1<<20))
	path := os.TempDir() + "/sgcl_bench_streams_" + strconv.Itoa(os.Getpid())
	if err := os.WriteFile(path, megabyte, 0644); err != nil {
		panic(err)
	}
	defer os.Remove(path)
	sink := 0
	switch what {
	case "read4k", "readvalue":
		if n == 0 {
			n = 2500000
		}
		f, err := os.Open(path)
		if err != nil {
			panic(err)
		}
		block := make([]byte, 4096)
		t0 := time.Now()
		if what == "read4k" {
			for i := int64(0); i < n; i++ {
				k, _ := f.Read(block)
				if k < 4096 {
					f.Seek(0, io.SeekStart)
				}
				sink += int(block[7])
			}
		} else {
			sink += readsOf(f, f, block, n)
		}
		report(what, time.Since(t0).Seconds(), n)
		f.Close()
	case "readbuf", "readbufvalue":
		if n == 0 {
			n = 20000000
		}
		b := bytes.NewReader(megabyte)
		block := make([]byte, 64)
		var wall time.Duration
		if what == "readbuf" {
			t0 := time.Now()
			for i := int64(0); i < n; i++ {
				k, _ := b.Read(block)
				if k < 64 {
					wall += time.Since(t0)
					b.Reset(megabyte)
					t0 = time.Now()
				}
				sink += int(block[7])
			}
			wall += time.Since(t0)
		} else {
			var k int
			k, wall = timedReadsOf(b, func() { b.Reset(megabyte) }, block, n)
			sink += k
		}
		report(what, wall.Seconds(), n)
	case "readall":
		if n == 0 {
			n = 2000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			all, _ := io.ReadAll(bytes.NewReader(megabyte))
			sink += len(all)
		}
		report(what, time.Since(t0).Seconds(), n)
	case "copybuf":
		if n == 0 {
			n = 20000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			k, _ := io.Copy(io.Discard, bytes.NewReader(megabyte))
			sink += int(k)
		}
		report(what, time.Since(t0).Seconds(), n)
	case "copyfile":
		if n == 0 {
			n = 5000
		}
		f, err := os.Open(path)
		if err != nil {
			panic(err)
		}
		null, err := os.OpenFile("/dev/null", os.O_WRONLY, 0)
		if err != nil {
			panic(err)
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			f.Seek(0, io.SeekStart)
			k, _ := io.Copy(null, f)
			sink += int(k)
		}
		report(what, time.Since(t0).Seconds(), n)
		f.Close()
		null.Close()
	case "nullwrite64k", "nullwrite64":
		size, most := 64, int64(4000000)
		if what == "nullwrite64k" {
			size, most = 65536, 2000000
		}
		if n == 0 {
			n = most
		}
		null, err := os.OpenFile("/dev/null", os.O_WRONLY, 0)
		if err != nil {
			panic(err)
		}
		block := make([]byte, size)
		for i := 0; i < 1000; i++ {
			null.Write(block)
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			k, _ := null.Write(block)
			sink += k
		}
		report(what, time.Since(t0).Seconds(), n)
		null.Close()
	case "writetext":
		if n == 0 {
			n = 20000000
		}
		var b bytes.Buffer
		var w io.Writer = &b
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			k, _ := io.WriteString(w, "a literal of some length")
			sink += k
			if b.Len() > 1<<16 {
				b.Reset()
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	default:
		fmt.Fprintln(os.Stderr, "streams: unknown case", what)
		os.Exit(2)
	}
	if sink == -1 {
		fmt.Println(sink)
	}
}

// n reads of block through r, the stream sought back to its start (s) at
// its end; not inlined, so that r.Read is a call through the interface
//
//go:noinline
func readsOf(r io.Reader, s io.Seeker, block []byte, n int64) int {
	sink := 0
	for i := int64(0); i < n; i++ {
		k, _ := r.Read(block)
		if k < len(block) {
			s.Seek(0, io.SeekStart)
		}
		sink += int(block[7])
	}
	return sink
}

// The same with the way back to the start (reset) not timed: the reads'
// time
//
//go:noinline
func timedReadsOf(r io.Reader, reset func(), block []byte, n int64) (int, time.Duration) {
	sink := 0
	var wall time.Duration
	t0 := time.Now()
	for i := int64(0); i < n; i++ {
		k, _ := r.Read(block)
		if k < len(block) {
			wall += time.Since(t0)
			reset()
			t0 = time.Now()
		}
		sink += int(block[7])
	}
	return sink, wall + time.Since(t0)
}
