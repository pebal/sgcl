// The reader goroutine's cases (package 1432, DESIGN 1432): the work of
// amqp_get, amqp_confirm and nats_request of benchmarks/go/amqp and
// benchmarks/go/nats in the structure of the module's clients, where one
// reader per connection reads every frame or message and hands each answer
// to the operation that waits for it. Go's clients there are synchronous,
// the caller reading its own answer off the connection; here a goroutine
// reads and the caller waits on a channel, as net::amqp and net::nats wait
// on their reader task. Minimal clients by hand from the AMQP 0-9-1
// specification and the NATS protocol's documentation, the standard library
// alone, against the same servers ($SGCL_AMQP_SERVER: bench_amqp server;
// $SGCL_NATS_SERVER: bench_nats server). Prints one line, ns per operation
// and the process's CPU time.
//
//	amqp_get_reader [n]       basic.get and its message of 64 B, the reader handing the body's size over a channel: per get
//	amqp_confirm_reader [n]   a publication of 64 B with publisher confirms, the reader handing each basic.ack over a channel: per message
//	nats_request_reader [n]   a request of 64 B and its reply through a responder on another connection, the reader handing the reply over a channel: per request
package main

import (
	"bufio"
	"encoding/binary"
	"fmt"
	"io"
	"net"
	"os"
	"strconv"
	"strings"
	"time"
)

type rdAmqpWriter struct{ b []byte }

func (w *rdAmqpWriter) u8(v byte)    { w.b = append(w.b, v) }
func (w *rdAmqpWriter) u16(v uint16) { w.b = binary.BigEndian.AppendUint16(w.b, v) }
func (w *rdAmqpWriter) u32(v uint32) { w.b = binary.BigEndian.AppendUint32(w.b, v) }
func (w *rdAmqpWriter) u64(v uint64) { w.b = binary.BigEndian.AppendUint64(w.b, v) }
func (w *rdAmqpWriter) short(s string) {
	w.u8(byte(len(s)))
	w.b = append(w.b, s...)
}
func (w *rdAmqpWriter) long(s string) {
	w.u32(uint32(len(s)))
	w.b = append(w.b, s...)
}

// A method frame: its head, class and method, the arguments by f
func (w *rdAmqpWriter) method(ch uint16, class, id uint16, f func(w *rdAmqpWriter)) {
	start := len(w.b)
	w.u8(1)
	w.u16(ch)
	w.u32(0)
	w.u16(class)
	w.u16(id)
	if f != nil {
		f(w)
	}
	binary.BigEndian.PutUint32(w.b[start+3:], uint32(len(w.b)-start-7))
	w.u8(0xCE)
}

// A content header and one body frame (the body is far below frame_max)
func (w *rdAmqpWriter) content(ch uint16, body []byte) {
	start := len(w.b)
	w.u8(2)
	w.u16(ch)
	w.u32(0)
	w.u16(60)
	w.u16(0)
	w.u64(uint64(len(body)))
	w.u16(0)
	binary.BigEndian.PutUint32(w.b[start+3:], uint32(len(w.b)-start-7))
	w.u8(0xCE)
	w.u8(3)
	w.u16(ch)
	w.u32(uint32(len(body)))
	w.b = append(w.b, body...)
	w.u8(0xCE)
}

type rdFrame struct {
	typ     byte
	payload []byte
}

func rdReadFrame(r *bufio.Reader) (rdFrame, error) {
	var h [7]byte
	if _, err := io.ReadFull(r, h[:]); err != nil {
		return rdFrame{}, err
	}
	size := binary.BigEndian.Uint32(h[3:])
	p := make([]byte, size+1)
	if _, err := io.ReadFull(r, p); err != nil {
		return rdFrame{}, err
	}
	return rdFrame{h[0], p[:size]}, nil
}

// The next method frame, heartbeats passed over; its class and method, 0 at an error
func rdMethod(r *bufio.Reader) (uint32, rdFrame) {
	for {
		f, err := rdReadFrame(r)
		if err != nil {
			return 0, f
		}
		if f.typ == 8 {
			continue
		}
		if f.typ != 1 || len(f.payload) < 4 {
			return 0, f
		}
		return binary.BigEndian.Uint32(f.payload), f
	}
}

func rdID(c, m uint16) uint32 { return uint32(c)<<16 | uint32(m) }

func amqpReaderCase(what string, n int64) bool {
	addr := os.Getenv("SGCL_AMQP_SERVER")
	if addr == "" {
		fmt.Fprintln(os.Stderr, "SGCL_AMQP_SERVER: the address of bench_amqp's server")
		return false
	}
	c, err := net.Dial("tcp", addr)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return false
	}
	defer c.Close()
	r := bufio.NewReaderSize(c, 65536)
	w := &rdAmqpWriter{}
	send := func() bool {
		_, err := c.Write(w.b)
		w.b = w.b[:0]
		return err == nil
	}
	expect := func(m uint32) bool {
		got, _ := rdMethod(r)
		return got == m
	}
	c.Write([]byte("AMQP\x00\x00\x09\x01"))
	if !expect(rdID(10, 10)) {
		return false
	}
	w.method(0, 10, 11, func(w *rdAmqpWriter) {
		w.u32(0)
		w.short("PLAIN")
		w.long("\x00guest\x00guest")
		w.short("en_US")
	})
	if !send() || !expect(rdID(10, 30)) {
		return false
	}
	w.method(0, 10, 31, func(w *rdAmqpWriter) { w.u16(2047); w.u32(131072); w.u16(0) })
	w.method(0, 10, 40, func(w *rdAmqpWriter) { w.short("/"); w.short(""); w.u8(0) })
	if !send() || !expect(rdID(10, 41)) {
		return false
	}
	w.method(1, 20, 10, func(w *rdAmqpWriter) { w.short("") })
	if !send() || !expect(rdID(20, 11)) {
		return false
	}
	body := []byte(strings.Repeat("m", 64))
	ok := true
	switch what {
	case "amqp_get_reader":
		if n == 0 {
			n = 50000
		}
		// the reader: each get-ok's header and body read, the body's size handed over
		answers := make(chan uint64, 1)
		go func() {
			for {
				m, _ := rdMethod(r)
				if m != rdID(60, 71) {
					close(answers)
					return
				}
				h, err := rdReadFrame(r)
				if err != nil || len(h.payload) < 12 {
					close(answers)
					return
				}
				size := binary.BigEndian.Uint64(h.payload[4:])
				var got uint64
				for got < size {
					b, err := rdReadFrame(r)
					if err != nil {
						close(answers)
						return
					}
					got += uint64(len(b.payload))
				}
				answers <- got
			}
		}()
		get := func() bool {
			w.method(1, 60, 70, func(w *rdAmqpWriter) { w.u16(0); w.short("bench"); w.u8(0) })
			if !send() {
				return false
			}
			got, open := <-answers
			return open && got == uint64(len(body))
		}
		for i := 0; i < 1000 && ok; i++ { // warm-up, not counted
			ok = get()
		}
		t0 := time.Now()
		for i := int64(0); i < n && ok; i++ {
			ok = get()
		}
		report(what, time.Since(t0).Seconds(), float64(n), "")
	case "amqp_confirm_reader":
		if n == 0 {
			n = 50000
		}
		w.method(1, 85, 10, func(w *rdAmqpWriter) { w.u8(0) })
		if !send() || !expect(rdID(85, 11)) {
			return false
		}
		// the reader: each basic.ack handed over
		acks := make(chan struct{}, 1)
		go func() {
			for {
				if m, _ := rdMethod(r); m != rdID(60, 80) {
					close(acks)
					return
				}
				acks <- struct{}{}
			}
		}()
		t0 := time.Now()
		for i := int64(0); i < n && ok; i++ {
			w.method(1, 60, 40, func(w *rdAmqpWriter) { w.u16(0); w.short(""); w.short("bench"); w.u8(0) })
			w.content(1, body)
			if !send() {
				ok = false
				break
			}
			_, ok = <-acks
		}
		report(what, time.Since(t0).Seconds(), float64(n), "")
	}
	return ok
}

type rdNatsConn struct {
	c net.Conn
	r *bufio.Reader
}

func (k *rdNatsConn) line() (string, bool) {
	l, err := k.r.ReadString('\n')
	return strings.TrimRight(l, "\r\n"), err == nil
}

func rdNatsDial(addr string) (*rdNatsConn, bool) {
	c, err := net.Dial("tcp", addr)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return nil, false
	}
	k := &rdNatsConn{c, bufio.NewReaderSize(c, 65536)}
	if _, ok := k.line(); !ok { // INFO
		return nil, false
	}
	k.c.Write([]byte("CONNECT {\"verbose\":false,\"pedantic\":false,\"headers\":true}\r\nPING\r\n"))
	return k, k.until("PONG")
}

func (k *rdNatsConn) until(want string) bool {
	for {
		l, ok := k.line()
		if !ok {
			return false
		}
		if l == want {
			return true
		}
	}
}

// The next MSG: its reply subject and payload; false at an error
func (k *rdNatsConn) msg() (string, []byte, bool) {
	for {
		l, ok := k.line()
		if !ok {
			return "", nil, false
		}
		if l == "PING" {
			k.c.Write([]byte("PONG\r\n"))
			continue
		}
		if !strings.HasPrefix(l, "MSG ") {
			continue
		}
		f := strings.Fields(l)
		n, _ := strconv.Atoi(f[len(f)-1])
		reply := ""
		if len(f) == 5 {
			reply = f[3]
		}
		b := make([]byte, n+2)
		if _, err := io.ReadFull(k.r, b); err != nil {
			return "", nil, false
		}
		return reply, b[:n], true
	}
}

func natsReaderCase(what string, n int64) bool {
	addr := os.Getenv("SGCL_NATS_SERVER")
	if addr == "" {
		fmt.Fprintln(os.Stderr, "SGCL_NATS_SERVER: the address of bench_nats's server")
		return false
	}
	if n == 0 {
		n = 50000
	}
	const size = 64
	data := strings.Repeat("d", size)
	nc, ok := rdNatsDial(addr)
	if !ok {
		return false
	}
	defer nc.c.Close()
	rc, ok := rdNatsDial(addr)
	if !ok {
		return false
	}
	defer rc.c.Close()
	rc.c.Write([]byte("SUB bench.svc 1\r\nPING\r\n"))
	if !rc.until("PONG") {
		return false
	}
	go func() { // the responder, as nats_request's
		for {
			reply, b, ok := rc.msg()
			if !ok {
				return
			}
			rc.c.Write([]byte("PUB " + reply + " " + strconv.Itoa(len(b)) + "\r\n" + string(b) + "\r\n"))
		}
	}()
	nc.c.Write([]byte("SUB _INBOX.go.* 9\r\nPING\r\n"))
	if !nc.until("PONG") {
		return false
	}
	// the reader: each reply's size handed over
	replies := make(chan int, 1)
	go func() {
		for {
			_, b, ok := nc.msg()
			if !ok {
				close(replies)
				return
			}
			replies <- len(b)
		}
	}()
	t0 := time.Now()
	for i := int64(0); i < n && ok; i++ {
		nc.c.Write([]byte("PUB bench.svc _INBOX.go." + strconv.FormatInt(i, 10) + " " + strconv.Itoa(size) + "\r\n" + data + "\r\n"))
		got, open := <-replies
		ok = open && got == size
	}
	report(what, time.Since(t0).Seconds(), float64(n), "")
	return ok
}
