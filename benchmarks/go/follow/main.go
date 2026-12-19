// A log followed in Go, the follow benchmark's other side
// (benchmarks/io/follow.cpp has the module's io::follow): Go's standard
// library has no tail, and a program writes it on os as here — the file
// read through bufio, and at its end a stat of the path (a new file, a
// truncation) and a millisecond's sleep before the next try. Prints
// "case=io_follow_lines impl=go ns=<per line> n=<lines>".
//
//	follow io_follow_lines DIR [n]   n lines (1 M) of 64 bytes appended by a writer goroutine
//	                                 in writes of 1000 lines
package main

import (
	"bufio"
	"bytes"
	"fmt"
	"io"
	"os"
	"strconv"
	"time"
)

func main() {
	if len(os.Args) < 3 || os.Args[1] != "io_follow_lines" {
		fmt.Fprintln(os.Stderr, "usage: follow io_follow_lines DIR [n]")
		os.Exit(2)
	}
	path := os.Args[2] + "/app.log"
	n := 1000000
	if len(os.Args) > 3 {
		n, _ = strconv.Atoi(os.Args[3])
	}
	os.Remove(path)
	os.WriteFile(path, nil, 0644)
	in, err := os.Open(path)
	if err != nil {
		panic(err)
	}
	line := append(bytes.Repeat([]byte("x"), 63), '\n')
	t0 := time.Now()
	done := make(chan struct{})
	go func() {
		out, _ := os.OpenFile(path, os.O_WRONLY|os.O_APPEND, 0644)
		batch := make([]byte, 0, 64000)
		for i := 0; i < n; i += 1000 {
			batch = batch[:0]
			for k := i; k < i+1000 && k < n; k++ {
				batch = append(batch, line...)
			}
			out.Write(batch)
		}
		out.Close()
		close(done)
	}()
	r := bufio.NewReaderSize(in, 64<<10)
	got := 0
	var part []byte
	for got < n {
		b, err := r.ReadBytes('\n')
		if err == io.EOF {
			part = append(part, b...)
			os.Stat(path) // the rotation check a follower makes at the end
			time.Sleep(time.Millisecond)
			continue
		}
		if len(part) > 0 {
			part = part[:0]
		}
		got++
	}
	wall := time.Since(t0).Seconds()
	<-done
	in.Close()
	fmt.Printf("case=io_follow_lines impl=go ns=%.2f n=%d\n", wall*1e9/float64(got), got)
}
