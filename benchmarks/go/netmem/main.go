// Memory per unit of network servers and clients (DESIGN 558, third
// addendum): the driver of both sides, and Go's side. The module's side is
// benchmarks/net/mem_per_unit.cpp (bench_mem_per_unit); both take the same
// commands, so that one driver measures either.
//
//	netmem run <case> <sgcl|go> <N> [runs=3]
//	    The measured side started as a process of its own (sgcl: $SGCL_NETMEM_BIN, by default
//	    build-release/benchmarks/bench_mem_per_unit; go: this program), W=8 units opened first
//	    (warm-up, kept), a checkpoint (the base), N units, a second's wait, a second checkpoint. At
//	    each checkpoint the process collects (sgcl: two full cycles; Go: runtime.GC twice) and prints
//	    what it sees of itself, and this driver reads the process's phys_footprint and resident size
//	    from outside (proc_pid_rusage). Prints, of the run with the median footprint per unit:
//	      netmem|<case>-n<N>|<impl>|<footprint B/unit>|res=<resident B/unit>|live=<B/unit>|managed=|malloc=
//	        (sgcl) or heap=|stack= (Go)|units=<n>|rss=<MB>MB
//	    live: sgcl the managed heap's live bytes plus the malloc heap in use; Go HeapInuse plus
//	    StackInuse. Each run's line and, for sgcl, the managed types grown per unit go to stderr.
//	    The driver's own connections are closed with SO_LINGER 0 before the measured process
//	    ends, so neither side leaves TIME_WAIT behind (16384 ephemeral ports, thousands per run).
//	netmem server <tcp|tls|http|http_h2|http_h2_wide>  Go's servers (the cases below), on stdin's commands
//	netmem client <case> <port> <N> <W>        Go's clients
//
// Server cases (the driver is the client: raw sockets, crypto/tls, or net/http's h2c transport):
//
//	tcp_idle   a goroutine (task) per connection reading into 1 KB
//	tls_idle   the same over TLS 1.3 (X25519 alone, the ECDSA P-256 leaf of tests/net/tls_testdata,
//	           session tickets on); the driver holds the established connection, sends nothing
//	h1_idle    HTTP/1.1, a kept connection after one GET of 13 bytes
//	h1_active  HTTP/1.1, a POST of Content-Length 1000 of which 10 bytes came: the handler reading
//	           the body whole (Go: io.ReadAll; sgcl: request::async_text)
//	h2_idle    HTTP/2 by prior knowledge (h2c), a connection after one GET
//	           (both servers at their default of 250 concurrent streams)
//	h2_idle_wide  h2_idle with both servers allowing 10000 concurrent streams
//	h2_stream  HTTP/2, one connection (after a GET), N POSTs whose bodies never come: per open stream
//	           (both servers allow 10000 streams)
//	ws_idle    WebSocket after the upgrade, the handler waiting for a message (Go: the minimal server
//	           of benchmarks/go/net, written by hand from RFC 6455 over a hijacked connection: Go's
//	           standard library has none)
//	sse_sub    Server-Sent Events, one event sent, the stream held
//	imap_auth  IMAP after LOGIN (sgcl alone: Go has no IMAP server)
//	smtp_ehlo  SMTP after EHLO (sgcl alone)
//	mqtt_idle  MQTT 3.1.1 after CONNECT, keep-alive 0 (sgcl alone: Go has no broker)
//	mqtt_sub   one MQTT client, N subscriptions of distinct topics: per subscription (sgcl alone)
//
// Client cases (the driver is the server: Go's net/http, crypto/tls):
//
//	tcp_c      N connections held          tls_c   N TLS 1.3 connections held, no read pending
//	h1_c       one client, a GET to each of N origins (N listeners on consecutive ports): per idle
//	           pooled HTTP/1.1 connection (Go: one Transport)
//	h2_c       the same over h2c: per idle HTTP/2 connection
//	h2s_c      one h2c client, N GETs on one origin whose responses stay open: per open stream
//	task       N tasks (goroutines) waiting for one event (a channel): per pending task
package main

import (
	"bufio"
	"context"
	"crypto/sha1"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/binary"
	"fmt"
	"io"
	"math/rand"
	"net"
	"net/http"
	"os"
	"os/exec"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

const warm = 8

var active atomic.Int64

func main() {
	var r syscall.Rlimit
	if syscall.Getrlimit(syscall.RLIMIT_NOFILE, &r) == nil {
		r.Cur = min(r.Max, 65536)
		syscall.Setrlimit(syscall.RLIMIT_NOFILE, &r)
	}
	if len(os.Args) >= 3 && os.Args[1] == "server" {
		goServer(os.Args[2])
		return
	}
	if len(os.Args) >= 6 && os.Args[1] == "client" {
		port, _ := strconv.Atoi(os.Args[3])
		n, _ := strconv.Atoi(os.Args[4])
		w, _ := strconv.Atoi(os.Args[5])
		goClient(os.Args[2], port, n, w)
		return
	}
	if len(os.Args) >= 5 && os.Args[1] == "run" {
		n, _ := strconv.Atoi(os.Args[4])
		runs := 3
		if len(os.Args) >= 6 {
			runs, _ = strconv.Atoi(os.Args[5])
		}
		drive(os.Args[2], os.Args[3], n, runs)
		return
	}
	fmt.Fprintln(os.Stderr, "usage: netmem run <case> <sgcl|go> <N> [runs] | netmem server <case> | netmem client <case> <port> <N> <W>")
	os.Exit(2)
}

// ---------------------------------------------------------------- shared

func tlsServerConfig() *tls.Config {
	cert, err := tls.LoadX509KeyPair("tests/net/tls_testdata/ecdsa.pem", "tests/net/tls_testdata/ecdsa.key")
	if err != nil {
		fmt.Fprintln(os.Stderr, "certificate:", err)
		os.Exit(1)
	}
	return &tls.Config{Certificates: []tls.Certificate{cert}, MinVersion: tls.VersionTLS13, CurvePreferences: []tls.CurveID{tls.X25519}}
}

func tlsClientConfig() *tls.Config {
	pem, err := os.ReadFile("tests/net/tls_testdata/ca.pem")
	if err != nil {
		fmt.Fprintln(os.Stderr, "ca:", err)
		os.Exit(1)
	}
	roots := x509.NewCertPool()
	roots.AppendCertsFromPEM(pem)
	return &tls.Config{RootCAs: roots, ServerName: "localhost", MinVersion: tls.VersionTLS13, CurvePreferences: []tls.CurveID{tls.X25519}}
}

func h2cProtocols(http1 bool) *http.Protocols {
	p := new(http.Protocols)
	p.SetHTTP1(http1)
	p.SetUnencryptedHTTP2(true)
	return p
}

// A checkpoint of a Go process: two collections, then what the runtime sees
func goStats() {
	runtime.GC()
	runtime.GC()
	var m runtime.MemStats
	runtime.ReadMemStats(&m)
	fmt.Printf("stats heap=%d stack=%d alloc=%d sys=%d goroutines=%d active=%d\n", m.HeapInuse, m.StackInuse, m.HeapAlloc, m.Sys, runtime.NumGoroutine(), active.Load())
}

// ---------------------------------------------------------------- Go's servers

func wsAcceptKey(key string) string {
	h := sha1.Sum([]byte(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
	return base64.StdEncoding.EncodeToString(h[:])
}

// A frame read by hand (benchmarks/go/net's minimal peer)
func wsRead(r *bufio.Reader) (byte, []byte, error) {
	var h [2]byte
	if _, err := io.ReadFull(r, h[:]); err != nil {
		return 0, nil, err
	}
	n := uint64(h[1] & 0x7F)
	switch n {
	case 126:
		var b [2]byte
		io.ReadFull(r, b[:])
		n = uint64(binary.BigEndian.Uint16(b[:]))
	case 127:
		var b [8]byte
		io.ReadFull(r, b[:])
		n = binary.BigEndian.Uint64(b[:])
	}
	var key [4]byte
	if h[1]&0x80 != 0 {
		io.ReadFull(r, key[:])
	}
	p := make([]byte, n)
	if _, err := io.ReadFull(r, p); err != nil {
		return 0, nil, err
	}
	for i := range p {
		p[i] ^= key[i%4]
	}
	return h[0] & 0x0F, p, nil
}

func goServer(what string) {
	stop := make(chan struct{})
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		fmt.Fprintln(os.Stderr, "listen:", err)
		os.Exit(1)
	}
	hold := func(c net.Conn) {
		active.Add(1)
		buf := make([]byte, 1024)
		for {
			if _, err := c.Read(buf); err != nil {
				break
			}
		}
		active.Add(-1)
		c.Close()
	}
	switch what {
	case "tcp", "tls":
		var cfg *tls.Config
		if what == "tls" {
			cfg = tlsServerConfig()
		}
		go func() {
			for {
				c, err := l.Accept()
				if err != nil {
					return
				}
				if cfg != nil {
					c = tls.Server(c, cfg)
				}
				go hold(c)
			}
		}()
	case "http", "http_h2", "http_h2_wide":
		mux := http.NewServeMux()
		mux.HandleFunc("GET /hello", func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello, world\n") })
		mux.HandleFunc("POST /upload", func(w http.ResponseWriter, r *http.Request) {
			active.Add(1)
			_, err := io.ReadAll(r.Body)
			active.Add(-1)
			if err != nil {
				io.WriteString(w, "error\n")
				return
			}
			io.WriteString(w, "ok\n")
		})
		mux.HandleFunc("/ws", func(w http.ResponseWriter, r *http.Request) {
			c, rw, err := w.(http.Hijacker).Hijack()
			if err != nil {
				return
			}
			defer c.Close()
			c.Write([]byte("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + wsAcceptKey(r.Header.Get("Sec-WebSocket-Key")) + "\r\n\r\n"))
			reader := rw.Reader
			active.Add(1)
			for {
				op, _, err := wsRead(reader)
				if err != nil || op == 8 {
					break
				}
			}
			active.Add(-1)
		})
		mux.HandleFunc("GET /events", func(w http.ResponseWriter, r *http.Request) {
			w.Header().Set("Content-Type", "text/event-stream")
			w.Header().Set("Cache-Control", "no-cache")
			io.WriteString(w, "data: hello\n\n")
			w.(http.Flusher).Flush()
			active.Add(1)
			select {
			case <-stop:
			case <-r.Context().Done():
			}
			active.Add(-1)
		})
		// the module's server's defaults: a head within 10 s, a kept connection idle for 120 s
		srv := &http.Server{Handler: mux, ReadHeaderTimeout: 10 * time.Second, IdleTimeout: 120 * time.Second}
		if what != "http" {
			srv.Protocols = h2cProtocols(true)
		}
		if what == "http_h2_wide" {
			srv.HTTP2 = &http.HTTP2Config{MaxConcurrentStreams: 10000}
		}
		go srv.Serve(l)
	default:
		fmt.Fprintln(os.Stderr, "unknown server case", what)
		os.Exit(2)
	}
	fmt.Printf("port %d\n", l.Addr().(*net.TCPAddr).Port)
	in := bufio.NewScanner(os.Stdin)
	for in.Scan() {
		line := in.Text()
		switch {
		case line == "mark":
			goStats()
		case strings.HasPrefix(line, "measure "):
			goStats()
			fmt.Println("end")
		case line == "quit":
			os.Exit(0)
		}
	}
	os.Exit(0)
}

// ---------------------------------------------------------------- Go's clients

func checkpointWait(in *bufio.Scanner) {
	goStats()
	in.Scan()
}

func goClient(what string, port, n, w int) {
	in := bufio.NewScanner(os.Stdin)
	addr := fmt.Sprintf("127.0.0.1:%d", port)
	var held []any
	switch what {
	case "tcp_c", "tls_c":
		var cfg *tls.Config
		if what == "tls_c" {
			cfg = tlsClientConfig()
		}
		open := func(k int) {
			for i := 0; i < k; i++ {
				var c net.Conn
				var err error
				if cfg != nil {
					c, err = tls.Dial("tcp", addr, cfg)
				} else {
					c, err = net.Dial("tcp", addr)
				}
				if err != nil {
					fmt.Fprintln(os.Stderr, "dial:", err)
					break
				}
				held = append(held, c)
				active.Add(1)
			}
		}
		open(w)
		checkpointWait(in)
		open(n)
	case "h1_c", "h2_c":
		tr := &http.Transport{Proxy: nil, IdleConnTimeout: 90 * time.Second}
		if what == "h2_c" {
			tr.Protocols = h2cProtocols(false)
		}
		client := &http.Client{Transport: tr}
		get := func(first, k int) {
			for i := 0; i < k; i++ {
				res, err := client.Get(fmt.Sprintf("http://127.0.0.1:%d/hello", first+i))
				if err != nil {
					fmt.Fprintln(os.Stderr, "get:", err)
					break
				}
				b, _ := io.ReadAll(res.Body)
				res.Body.Close()
				if len(b) == 13 {
					active.Add(1)
				}
			}
		}
		get(port, w)
		checkpointWait(in)
		get(port+w, n)
		held = append(held, client)
	case "h2s_c":
		tr := &http.Transport{Proxy: nil, Protocols: h2cProtocols(false)}
		client := &http.Client{Transport: tr}
		res, err := client.Get("http://" + addr + "/hello")
		if err != nil {
			fmt.Fprintln(os.Stderr, "get:", err)
			os.Exit(1)
		}
		io.ReadAll(res.Body)
		res.Body.Close()
		stop := make(chan struct{})
		open := func(k int) {
			for i := 0; i < k; i++ {
				go func() {
					res, err := client.Get("http://" + addr + "/slow")
					if err != nil {
						fmt.Fprintln(os.Stderr, "get:", err)
						return
					}
					active.Add(1)
					<-stop // the response held, its body unread: the stream open
					res.Body.Close()
				}()
			}
		}
		waitActive := func(target int64) {
			for i := 0; i < 3000 && active.Load() < target; i++ {
				time.Sleep(10 * time.Millisecond)
			}
		}
		open(w)
		waitActive(int64(w))
		checkpointWait(in)
		open(n)
		waitActive(int64(w + n))
		held = append(held, client, stop)
	case "task":
		stop := make(chan struct{})
		open := func(k int) {
			for i := 0; i < k; i++ {
				go func() {
					active.Add(1)
					<-stop
				}()
			}
		}
		waitActive := func(target int64) {
			for i := 0; i < 3000 && active.Load() < target; i++ {
				time.Sleep(10 * time.Millisecond)
			}
		}
		open(w)
		waitActive(int64(w))
		checkpointWait(in)
		open(n)
		waitActive(int64(w + n))
		held = append(held, stop)
	default:
		fmt.Fprintln(os.Stderr, "unknown client case", what)
		os.Exit(2)
	}
	time.Sleep(time.Second)
	checkpointWait(in)
	fmt.Println("end")
	in.Scan()
	runtime.KeepAlive(held)
	os.Exit(0)
}

// ---------------------------------------------------------------- the driver

// The driver's own connections, closed with SO_LINGER 0 (a reset: no TIME_WAIT on either side)
var (
	connsMu sync.Mutex
	conns   []net.Conn
)

func keep(c net.Conn) {
	connsMu.Lock()
	conns = append(conns, c)
	connsMu.Unlock()
}

func resetAll() {
	connsMu.Lock()
	defer connsMu.Unlock()
	for _, c := range conns {
		if t, ok := c.(*tls.Conn); ok {
			c = t.NetConn()
		}
		if t, ok := c.(*net.TCPConn); ok {
			t.SetLinger(0)
		}
		c.Close()
	}
	conns = nil
}

func dialKept(ctx context.Context, network, addr string) (net.Conn, error) {
	var d net.Dialer
	c, err := d.DialContext(ctx, network, addr)
	if err == nil {
		keep(c)
	}
	return c, err
}

// k units opened by f(i), 16 at a time (the loopback's backlog is 128): how many opened
func parallel(k int, f func(i int) bool) int {
	var ok atomic.Int64
	var next atomic.Int64
	var wg sync.WaitGroup
	for t := 0; t < 16; t++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for {
				i := int(next.Add(1)) - 1
				if i >= k {
					return
				}
				if f(i) {
					ok.Add(1)
				}
			}
		}()
	}
	wg.Wait()
	return int(ok.Load())
}

func rawDial(addr string) (net.Conn, error) {
	c, err := net.Dial("tcp", addr)
	if err == nil {
		keep(c)
	}
	return c, err
}

func readLineUntil(r *bufio.Reader, prefix string) bool {
	for {
		line, err := r.ReadString('\n')
		if err != nil {
			return false
		}
		if strings.HasPrefix(line, prefix) {
			return true
		}
	}
}

func mqttLength(n int) []byte {
	var out []byte
	for {
		b := byte(n % 128)
		n /= 128
		if n > 0 {
			b |= 0x80
		}
		out = append(out, b)
		if n == 0 {
			return out
		}
	}
}

func mqttString(s string) []byte {
	return append([]byte{byte(len(s) >> 8), byte(len(s))}, s...)
}

func mqttConnect(addr string, id int) (net.Conn, bool) {
	c, err := rawDial(addr)
	if err != nil {
		return nil, false
	}
	body := append([]byte{0, 4, 'M', 'Q', 'T', 'T', 4, 0x02, 0, 0}, mqttString(fmt.Sprintf("c%d", id))...)
	c.Write(append(append([]byte{0x10}, mqttLength(len(body))...), body...))
	var ack [4]byte
	if _, err := io.ReadFull(c, ack[:]); err != nil || ack[0] != 0x20 || ack[3] != 0 {
		return c, false
	}
	return c, true
}

// What the driver keeps of a server case between its phases
type serverRun struct {
	addr string
	tr   *http.Transport // h2: the connection's transport
	mq   net.Conn        // mqtt_sub: the one client
	mqr  *bufio.Reader
	next int // mqtt_sub: the next topic
}

type serverCase struct {
	server string
	goSide bool
	base   func(s *serverRun) bool
	open   func(s *serverRun, k int) int
}

var serverCases = map[string]serverCase{
	"tcp_idle": {"tcp", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool { _, err := rawDial(s.addr); return err == nil })
	}},
	"tls_idle": {"tls", true, nil, func(s *serverRun, k int) int {
		cfg := tlsClientConfig()
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			t := tls.Client(c, cfg)
			return t.Handshake() == nil
		})
	}},
	"h1_idle": {"http", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			io.WriteString(c, "GET /hello HTTP/1.1\r\nHost: bench\r\n\r\n")
			res, err := http.ReadResponse(bufio.NewReader(c), nil)
			if err != nil {
				return false
			}
			b, _ := io.ReadAll(res.Body)
			return len(b) == 13
		})
	}},
	"h1_active": {"http", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			_, err = io.WriteString(c, "POST /upload HTTP/1.1\r\nHost: bench\r\nContent-Length: 1000\r\n\r\n0123456789")
			return err == nil
		})
	}},
	"h2_idle": {"http_h2", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			tr := &http.Transport{Protocols: h2cProtocols(false), DialContext: dialKept}
			res, err := (&http.Client{Transport: tr}).Get("http://" + s.addr + "/hello")
			if err != nil {
				return false
			}
			b, _ := io.ReadAll(res.Body)
			res.Body.Close()
			return len(b) == 13
		})
	}},
	"h2_stream": {"http_h2_wide", true, func(s *serverRun) bool {
		s.tr = &http.Transport{Protocols: h2cProtocols(false), DialContext: dialKept}
		res, err := (&http.Client{Transport: s.tr}).Get("http://" + s.addr + "/hello")
		if err != nil {
			return false
		}
		io.ReadAll(res.Body)
		res.Body.Close()
		return true
	}, func(s *serverRun, k int) int {
		for i := 0; i < k; i++ {
			pr, _ := io.Pipe()
			req, _ := http.NewRequest("POST", "http://"+s.addr+"/upload", pr)
			go s.tr.RoundTrip(req) // its body never comes: the stream stays open
		}
		return k
	}},
	"ws_idle": {"http", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			var key [16]byte
			rand.Read(key[:])
			k := base64.StdEncoding.EncodeToString(key[:])
			fmt.Fprintf(c, "GET /ws HTTP/1.1\r\nHost: bench\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", k)
			res, err := http.ReadResponse(bufio.NewReader(c), nil)
			return err == nil && res.StatusCode == 101 && res.Header.Get("Sec-WebSocket-Accept") == wsAcceptKey(k)
		})
	}},
	"sse_sub": {"http", true, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			io.WriteString(c, "GET /events HTTP/1.1\r\nHost: bench\r\nAccept: text/event-stream\r\n\r\n")
			res, err := http.ReadResponse(bufio.NewReader(c), nil)
			if err != nil || res.StatusCode != 200 {
				return false
			}
			return readLineUntil(bufio.NewReader(res.Body), "data: hello")
		})
	}},
	"imap_auth": {"imap", false, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			r := bufio.NewReader(c)
			if !readLineUntil(r, "* OK") {
				return false
			}
			io.WriteString(c, "a1 LOGIN u p\r\n")
			line := ""
			for !strings.HasPrefix(line, "a1 ") {
				if line, err = r.ReadString('\n'); err != nil {
					return false
				}
			}
			return strings.HasPrefix(line, "a1 OK")
		})
	}},
	"smtp_ehlo": {"smtp", false, nil, func(s *serverRun, k int) int {
		return parallel(k, func(int) bool {
			c, err := rawDial(s.addr)
			if err != nil {
				return false
			}
			r := bufio.NewReader(c)
			if !readLineUntil(r, "220 ") {
				return false
			}
			io.WriteString(c, "EHLO client.test\r\n")
			return readLineUntil(r, "250 ")
		})
	}},
	"mqtt_idle": {"mqtt", false, nil, func(s *serverRun, k int) int {
		var id atomic.Int64
		return parallel(k, func(int) bool {
			_, ok := mqttConnect(s.addr, int(id.Add(1))+rand.Intn(1<<30))
			return ok
		})
	}},
	"mqtt_sub": {"mqtt", false, func(s *serverRun) bool {
		c, ok := mqttConnect(s.addr, 1)
		s.mq, s.mqr = c, bufio.NewReader(c)
		return ok
	}, func(s *serverRun, k int) int {
		go func() {
			w := bufio.NewWriter(s.mq)
			for i := 0; i < k; i++ {
				id := s.next + i + 1
				body := append([]byte{byte(id >> 8), byte(id)}, mqttString(fmt.Sprintf("bench/topic/%d", id))...)
				body = append(body, 0)
				w.Write(append(append([]byte{0x82}, mqttLength(len(body))...), body...))
			}
			w.Flush()
		}()
		got := 0
		for i := 0; i < k; i++ {
			var ack [5]byte
			if _, err := io.ReadFull(s.mqr, ack[:]); err != nil || ack[0] != 0x90 || ack[4] > 2 {
				break
			}
			got++
		}
		s.next += k
		return got
	}},
}

func init() {
	c := serverCases["h2_idle"]
	c.server = "http_h2_wide"
	serverCases["h2_idle_wide"] = c
}

var clientCases = map[string]bool{"tcp_c": true, "tls_c": true, "h1_c": true, "h2_c": true, "h2s_c": true, "task": true}

// A checkpoint line of either side, its fields by name
type stats map[string]uint64

func parseStats(line string) stats {
	s := stats{}
	for _, f := range strings.Fields(line)[1:] {
		if k, v, ok := strings.Cut(f, "="); ok {
			n, _ := strconv.ParseUint(v, 10, 64)
			s[k] = n
		}
	}
	return s
}

func (s stats) live(impl string) uint64 {
	if impl == "sgcl" {
		return s["managed"] + s["malloc"]
	}
	return s["heap"] + s["stack"]
}

type result struct {
	units         int
	fp, res, live float64
	a, b          float64 // sgcl: managed, malloc; Go: heap, stack
	rssMB         float64
	activeDelta   int64
	types         []string
	ok            bool
}

func perUnit(after, before uint64, units int) float64 {
	return (float64(after) - float64(before)) / float64(units)
}

type child struct {
	cmd *exec.Cmd
	in  io.WriteCloser
	out *bufio.Reader
}

func start(impl string, args ...string) (*child, error) {
	bin := os.Getenv("SGCL_NETMEM_BIN")
	if bin == "" {
		bin = "build-release/benchmarks/bench_mem_per_unit"
	}
	if impl == "go" {
		bin = os.Args[0]
	}
	cmd := exec.Command(bin, args...)
	cmd.Stderr = os.Stderr
	in, err := cmd.StdinPipe()
	if err != nil {
		return nil, err
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		return nil, err
	}
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	return &child{cmd, in, bufio.NewReader(out)}, nil
}

func (c *child) line(prefix string) (string, error) {
	for {
		l, err := c.out.ReadString('\n')
		if err != nil {
			return "", err
		}
		l = strings.TrimRight(l, "\n")
		if strings.HasPrefix(l, prefix) {
			return l, nil
		}
	}
}

func (c *child) rest() []string {
	var lines []string
	for {
		l, err := c.out.ReadString('\n')
		l = strings.TrimRight(l, "\n")
		if err != nil || l == "end" {
			return lines
		}
		lines = append(lines, l)
	}
}

func (c *child) finish() {
	done := make(chan struct{})
	go func() { c.cmd.Wait(); close(done) }()
	select {
	case <-done:
	case <-time.After(10 * time.Second):
		c.cmd.Process.Kill()
		<-done
	}
}

func measured(impl string, units int, s0, s1 stats, f0, f1 footprint, lines []string) result {
	r := result{units: units, types: lines, ok: units > 0}
	if units == 0 {
		return r
	}
	r.fp = perUnit(f1.phys, f0.phys, units)
	r.res = perUnit(f1.resident, f0.resident, units)
	r.live = perUnit(s1.live(impl), s0.live(impl), units)
	if impl == "sgcl" {
		r.a, r.b = perUnit(s1["managed"], s0["managed"], units), perUnit(s1["malloc"], s0["malloc"], units)
	} else {
		r.a, r.b = perUnit(s1["heap"], s0["heap"], units), perUnit(s1["stack"], s0["stack"], units)
	}
	r.rssMB = float64(f1.resident) / 1048576
	r.activeDelta = int64(s1["active"]) - int64(s0["active"])
	return r
}

// NETMEM_HEAP=<dir>: an analysis run (not a measurement: the tools stop the process): the malloc heap
// of the measured process at the base written as a memory graph (leaks --outputGraph), and at the
// last checkpoint the blocks made since, by class and size (heap --diffFrom), into <dir>/<case>-<impl>.heap
func heapBase(pid int) {
	if dir := os.Getenv("NETMEM_HEAP"); dir != "" {
		exec.Command("leaks", "--outputGraph="+dir+"/base.memgraph", strconv.Itoa(pid)).Run()
	}
}

func heapDiff(pid int, what, impl string) {
	if dir := os.Getenv("NETMEM_HEAP"); dir != "" {
		out, _ := exec.Command("heap", "--diffFrom="+dir+"/base.memgraph", "-s", "--showSizes", strconv.Itoa(pid)).CombinedOutput()
		os.WriteFile(dir+"/"+what+"-"+impl+".heap", out, 0o644)
	}
}

func runServerCase(name string, sc serverCase, impl string, n int) result {
	c, err := start(impl, "server", sc.server)
	if err != nil {
		fmt.Fprintln(os.Stderr, "start:", err)
		return result{}
	}
	defer func() {
		resetAll()
		io.WriteString(c.in, "quit\n")
		c.finish()
	}()
	p, err := c.line("port ")
	if err != nil {
		return result{}
	}
	s := &serverRun{addr: "127.0.0.1:" + strings.TrimPrefix(p, "port ")}
	if sc.base != nil && !sc.base(s) {
		fmt.Fprintln(os.Stderr, name, ": the base failed")
		return result{}
	}
	sc.open(s, warm)
	time.Sleep(300 * time.Millisecond)
	io.WriteString(c.in, "mark\n")
	l0, err := c.line("stats ")
	if err != nil {
		return result{}
	}
	f0 := footprintOf(c.cmd.Process.Pid)
	heapBase(c.cmd.Process.Pid)
	units := sc.open(s, n)
	time.Sleep(time.Second)
	fmt.Fprintf(c.in, "measure %d\n", units)
	l1, err := c.line("stats ")
	if err != nil {
		return result{}
	}
	f1 := footprintOf(c.cmd.Process.Pid)
	heapDiff(c.cmd.Process.Pid, name, impl)
	return measured(impl, units, parseStats(l0), parseStats(l1), f0, f1, c.rest())
}

// The driver as the server of a client case
type peer struct {
	listeners []net.Listener
	first     int
	accepted  atomic.Int64
	stop      chan struct{}
}

func (p *peer) close() {
	close(p.stop)
	for _, l := range p.listeners {
		l.Close()
	}
	resetAll()
}

func listenRange(k int) ([]net.Listener, int) {
	for attempt := 0; attempt < 20; attempt++ {
		first := 20000 + rand.Intn(20000)
		var ls []net.Listener
		for i := 0; i < k; i++ {
			l, err := net.Listen("tcp", fmt.Sprintf("127.0.0.1:%d", first+i))
			if err != nil {
				break
			}
			ls = append(ls, l)
		}
		if len(ls) == k {
			return ls, first
		}
		for _, l := range ls {
			l.Close()
		}
	}
	return nil, 0
}

func startPeer(what string, n int) *peer {
	p := &peer{stop: make(chan struct{})}
	mux := http.NewServeMux()
	mux.HandleFunc("GET /hello", func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello, world\n") })
	mux.HandleFunc("GET /slow", func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(200)
		w.(http.Flusher).Flush()
		p.accepted.Add(1)
		select {
		case <-p.stop:
		case <-r.Context().Done():
		}
	})
	srv := &http.Server{Handler: mux, Protocols: h2cProtocols(true),
		ConnState: func(c net.Conn, st http.ConnState) {
			if st == http.StateNew {
				keep(c)
				if what != "h2s_c" {
					p.accepted.Add(1)
				}
			}
		}}
	switch what {
	case "tcp_c", "tls_c":
		l, err := net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			return nil
		}
		p.listeners = []net.Listener{l}
		p.first = l.Addr().(*net.TCPAddr).Port
		var cfg *tls.Config
		if what == "tls_c" {
			cfg = tlsServerConfig()
		}
		go func() {
			for {
				c, err := l.Accept()
				if err != nil {
					return
				}
				keep(c)
				if cfg == nil {
					p.accepted.Add(1)
					continue
				}
				go func() {
					t := tls.Server(c, cfg)
					if t.Handshake() == nil {
						p.accepted.Add(1)
						io.Copy(io.Discard, t)
					}
				}()
			}
		}()
	case "h1_c", "h2_c":
		p.listeners, p.first = listenRange(warm + n)
		if p.listeners == nil {
			return nil
		}
		for _, l := range p.listeners {
			go srv.Serve(l)
		}
	case "h2s_c":
		srv.HTTP2 = &http.HTTP2Config{MaxConcurrentStreams: 10000} // the N streams on one connection (sgcl's client opens at most 1000 per connection)
		l, err := net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			return nil
		}
		p.listeners = []net.Listener{l}
		p.first = l.Addr().(*net.TCPAddr).Port
		go srv.Serve(l)
	case "task":
	}
	return p
}

func runClientCase(what, impl string, n int) result {
	p := startPeer(what, n)
	if p == nil {
		fmt.Fprintln(os.Stderr, "peer: no listeners")
		return result{}
	}
	c, err := start(impl, "client", what, strconv.Itoa(p.first), strconv.Itoa(n), strconv.Itoa(warm))
	if err != nil {
		p.close()
		return result{}
	}
	l0, err := c.line("stats ")
	if err != nil {
		p.close()
		c.finish()
		return result{}
	}
	f0 := footprintOf(c.cmd.Process.Pid)
	heapBase(c.cmd.Process.Pid)
	a0 := p.accepted.Load()
	io.WriteString(c.in, "\n")
	l1, err := c.line("stats ")
	if err != nil {
		p.close()
		c.finish()
		return result{}
	}
	f1 := footprintOf(c.cmd.Process.Pid)
	heapDiff(c.cmd.Process.Pid, what, impl)
	units := int(p.accepted.Load() - a0)
	if what == "task" {
		units = n
	}
	io.WriteString(c.in, "\n")
	lines := c.rest()
	p.close() // the peer's connections reset first: no TIME_WAIT on the client's ports
	io.WriteString(c.in, "\n")
	c.finish()
	return measured(impl, units, parseStats(l0), parseStats(l1), f0, f1, lines)
}

func drive(what, impl string, n, runs int) {
	var results []result
	for i := 0; i < runs; i++ {
		var r result
		if sc, ok := serverCases[what]; ok {
			if impl == "go" && !sc.goSide {
				fmt.Fprintf(os.Stderr, "%s: no Go side\n", what)
				return
			}
			r = runServerCase(what, sc, impl, n)
		} else if clientCases[what] {
			r = runClientCase(what, impl, n)
		} else {
			fmt.Fprintln(os.Stderr, "unknown case", what)
			os.Exit(2)
		}
		if !r.ok {
			fmt.Fprintf(os.Stderr, "# %s %s n=%d run %d failed\n", what, impl, n, i+1)
			continue
		}
		fmt.Fprintf(os.Stderr, "# %s %s n=%d run %d: %s\n", what, impl, n, i+1, format(what, impl, n, r))
		for _, t := range r.types {
			fmt.Fprintf(os.Stderr, "#   %s\n", t)
		}
		results = append(results, r)
	}
	if len(results) == 0 {
		fmt.Printf("netmem|%s-n%d|%s|n/a\n", what, n, impl)
		return
	}
	sort.Slice(results, func(a, b int) bool { return results[a].fp < results[b].fp })
	fmt.Println(format(what, impl, n, results[len(results)/2]))
}

func format(what, impl string, n int, r result) string {
	split := fmt.Sprintf("managed=%.0f|malloc=%.0f", r.a, r.b)
	if impl == "go" {
		split = fmt.Sprintf("heap=%.0f|stack=%.0f", r.a, r.b)
	}
	return fmt.Sprintf("netmem|%s-n%d|%s|%.0f|res=%.0f|live=%.0f|%s|units=%d|active=%d|rss=%.0fMB", what, n, impl, r.fp, r.res, r.live, split, r.units, r.activeDelta, r.rssMB)
}
