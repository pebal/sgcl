// The WebSocket peer of golang.org/x/net/websocket (v0.61.0 of the module
// cache), the independent implementation of tests/net/http/websocket_xnet.cpp:
// run, never read. Built by the test in a module of its own (go.mod written
// there, GOFLAGS=-mod=mod GOPROXY=off). Every frame is read and written by
// the package's frame reader and writer, below its message codecs, so that
// each frame's header (FIN, the opcode, the mask bit, the length's form) is
// seen as the library wrote it, and control frames reach this program.
//
//	go_xnet_websocket server          an echo server at /echo: a text or binary frame back
//	                                  as it came; a ping answered by a pong of its data;
//	                                  "close-with CODE REASON" answered by a close frame of
//	                                  them; "ping-me DATA" by a ping of DATA. Prints "port N",
//	                                  then a line per frame read (below), and ends after
//	                                  two minutes
//	go_xnet_websocket client URL      a client of URL: text and binary messages at the
//	                                  lengths of the frame header's forms (0, 1, 125, 126,
//	                                  65535, 65536), each echo compared; a ping, its pong
//	                                  awaited; "ping-me", the server's ping answered;
//	                                  a close of 4002 "go done", the server's close read.
//	                                  Prints a line per check, "ok ..." or "FAIL ...", then
//	                                  "done"
//
// A frame read is printed as "frame OP fin=F masked=M header=H len=L", OP
// the opcode's number, H the header's length in bytes (2, 4 or 10, and 4
// more for a mask), then "close CODE REASON", "ping HEX" or "pong HEX" for
// control frames.
package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"io"
	"net"
	"net/http"
	neturl "net/url"
	"os"
	"strconv"
	"strings"
	"time"

	"golang.org/x/net/websocket"
)

// One frame read: its header's bytes, its opcode and its payload
type frame struct {
	op      byte
	fin     bool
	masked  bool
	header  int
	payload []byte
}

func read(ws *websocket.Conn) (frame, error) {
	fr, err := ws.NewFrameReader()
	if err != nil {
		return frame{}, err
	}
	var f frame
	h, err := io.ReadAll(fr.HeaderReader())
	if err != nil {
		return frame{}, err
	}
	f.header = len(h)
	if len(h) >= 2 {
		f.fin = h[0]&0x80 != 0
		f.masked = h[1]&0x80 != 0
	}
	f.op = fr.PayloadType()
	f.payload, err = io.ReadAll(fr)
	if err != nil {
		return frame{}, err
	}
	return f, nil
}

func write(ws *websocket.Conn, op byte, payload []byte) error {
	w, err := ws.NewFrameWriter(op)
	if err != nil {
		return err
	}
	if _, err := w.Write(payload); err != nil {
		return err
	}
	return w.Close()
}

func closePayload(code int, reason string) []byte {
	b := make([]byte, 2, 2+len(reason))
	binary.BigEndian.PutUint16(b, uint16(code))
	return append(b, reason...)
}

func describe(f frame) string {
	return fmt.Sprintf("frame %d fin=%t masked=%t header=%d len=%d", f.op, f.fin, f.masked, f.header, len(f.payload))
}

func closeOf(f frame) (int, string) {
	if len(f.payload) < 2 {
		return 1005, ""
	}
	return int(binary.BigEndian.Uint16(f.payload)), string(f.payload[2:])
}

func serve(ws *websocket.Conn) {
	defer ws.Close()
	for {
		f, err := read(ws)
		if err != nil {
			fmt.Println("end", err)
			return
		}
		fmt.Println(describe(f))
		switch f.op {
		case websocket.TextFrame, websocket.BinaryFrame:
			s := string(f.payload)
			if f.op == websocket.TextFrame && strings.HasPrefix(s, "close-with ") {
				parts := strings.SplitN(s, " ", 3)
				code, _ := strconv.Atoi(parts[1])
				reason := ""
				if len(parts) > 2 {
					reason = parts[2]
				}
				write(ws, websocket.CloseFrame, closePayload(code, reason))
				continue
			}
			if f.op == websocket.TextFrame && strings.HasPrefix(s, "ping-me ") {
				write(ws, websocket.PingFrame, []byte(s[8:]))
				continue
			}
			write(ws, f.op, f.payload)
		case websocket.PingFrame:
			fmt.Println("ping", hex.EncodeToString(f.payload))
			write(ws, websocket.PongFrame, f.payload)
		case websocket.PongFrame:
			fmt.Println("pong", hex.EncodeToString(f.payload))
		case websocket.CloseFrame:
			code, reason := closeOf(f)
			fmt.Println("close", code, reason)
			write(ws, websocket.CloseFrame, f.payload)
			return
		default:
			fmt.Println("unexpected opcode", f.op)
			return
		}
	}
}

func server() {
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		fmt.Println("listen:", err)
		os.Exit(1)
	}
	fmt.Println("port", l.Addr().(*net.TCPAddr).Port)
	mux := http.NewServeMux()
	// no Origin check: the library's client sends none unless asked
	mux.Handle("/echo", websocket.Server{Handler: serve, Handshake: func(*websocket.Config, *http.Request) error { return nil }})
	go func() {
		time.Sleep(2 * time.Minute)
		os.Exit(0)
	}()
	http.Serve(l, mux)
}

var failed = false

func check(ok bool, what string) {
	if ok {
		fmt.Println("ok", what)
	} else {
		failed = true
		fmt.Println("FAIL", what)
	}
}

// The header's length the RFC gives a frame of n bytes from a server (no mask)
func headerOf(n int) int {
	switch {
	case n <= 125:
		return 2
	case n <= 65535:
		return 4
	}
	return 10
}

func client(url string) {
	// the Origin of the server's own host: a server takes another only when told to (RFC 6455 §10.2)
	u, err := neturl.Parse(url)
	if err != nil {
		fmt.Println("FAIL url", err)
		return
	}
	cfg, err := websocket.NewConfig(url, "http://"+u.Host+"/")
	if err != nil {
		fmt.Println("FAIL config", err)
		return
	}
	ws, err := websocket.DialConfig(cfg)
	if err != nil {
		fmt.Println("FAIL dial", err)
		return
	}
	ws.SetDeadline(time.Now().Add(60 * time.Second))
	for _, op := range []byte{websocket.TextFrame, websocket.BinaryFrame} {
		for _, n := range []int{0, 1, 125, 126, 65535, 65536} {
			msg := make([]byte, n)
			for i := range msg {
				if op == websocket.TextFrame {
					msg[i] = byte('a' + i%26)
				} else {
					msg[i] = byte(i * 7)
				}
			}
			if err := write(ws, op, msg); err != nil {
				check(false, fmt.Sprintf("write %d %d: %v", op, n, err))
				return
			}
			f, err := read(ws)
			if err != nil {
				check(false, fmt.Sprintf("read %d %d: %v", op, n, err))
				return
			}
			check(f.op == op && f.fin && !f.masked && f.header == headerOf(n) && bytes.Equal(f.payload, msg), fmt.Sprintf("echo %d %d %s", op, n, describe(f)))
		}
	}
	// a ping of ours: the pong of its data
	write(ws, websocket.PingFrame, []byte("go-ping"))
	f, err := read(ws)
	check(err == nil && f.op == websocket.PongFrame && string(f.payload) == "go-ping" && !f.masked, "pong "+describe(f))
	// the server's ping, asked for: answered with a pong of its data
	write(ws, websocket.TextFrame, []byte("ping-me from-sgcl"))
	f, err = read(ws)
	check(err == nil && f.op == websocket.PingFrame && string(f.payload) == "from-sgcl" && !f.masked, "ping "+describe(f))
	write(ws, websocket.PongFrame, f.payload)
	// a close of ours: the server's close frame back, of our code
	write(ws, websocket.CloseFrame, closePayload(4002, "go done"))
	f, err = read(ws)
	if err != nil {
		check(false, fmt.Sprintf("close: %v", err))
	} else {
		code, reason := closeOf(f)
		check(f.op == websocket.CloseFrame && code == 4002 && !f.masked, fmt.Sprintf("close %d %q %s", code, reason, describe(f)))
	}
	ws.Close()
	if failed {
		fmt.Println("failed")
	} else {
		fmt.Println("done")
	}
}

func main() {
	if len(os.Args) >= 2 && os.Args[1] == "server" {
		server()
		return
	}
	if len(os.Args) >= 3 && os.Args[1] == "client" {
		client(os.Args[2])
		return
	}
	fmt.Fprintln(os.Stderr, "usage: go_xnet_websocket server | client URL")
	os.Exit(2)
}
