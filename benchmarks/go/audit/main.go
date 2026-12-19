// A tamper-evident log in Go, the audit benchmark's other side
// (benchmarks/slog/audit.cpp has the module's slog::audit_file): Go has none,
// and a program writes it by hand as here — log/slog's JSON lines through a
// writer that appends "audit_seq" and "audit_prev" (base64url of the SHA-256
// of the line before) and, every 1000 lines, a checkpoint signed with Ed25519
// over "sgcl-audit-v1\n" + seq + "\n" + prev; the verifier reads the lines
// back, checks each hash and signature. The same format as the module's, so
// the same work. Prints "case=<name> impl=go ns=<per record> n=<n>".
//
//	audit audit_write DIR [n]    n records (100 k) through slog's JSON handler into DIR/audit.log
//	audit audit_verify DIR [n]   that file verified: per line
package main

import (
	"bufio"
	"bytes"
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"log/slog"
	"os"
	"strconv"
	"sync"
	"time"
)

var b64 = base64.RawURLEncoding

type auditWriter struct {
	mu    sync.Mutex
	f     *os.File
	key   ed25519.PrivateKey
	seq   uint64
	prev  string
	since int
	out   []byte
}

func (w *auditWriter) chain(body []byte, sig string) {
	w.seq++
	start := len(w.out)
	w.out = append(w.out, body...)
	if len(body) > 0 && body[len(body)-1] != '{' {
		w.out = append(w.out, ',')
	}
	w.out = append(w.out, `"audit_seq":`...)
	w.out = strconv.AppendUint(w.out, w.seq, 10)
	w.out = append(w.out, `,"audit_prev":"`...)
	w.out = append(w.out, w.prev...)
	if sig != "" {
		w.out = append(w.out, `","audit_sig":"`...)
		w.out = append(w.out, sig...)
	}
	w.out = append(w.out, `"}`...)
	h := sha256.Sum256(w.out[start:])
	w.prev = b64.EncodeToString(h[:])
	w.out = append(w.out, '\n')
}

func (w *auditWriter) checkpoint() {
	msg := "sgcl-audit-v1\n" + strconv.FormatUint(w.seq+1, 10) + "\n" + w.prev
	sig := b64.EncodeToString(ed25519.Sign(w.key, []byte(msg)))
	body := []byte(`{"time":"` + time.Now().UTC().Format(time.RFC3339Nano) + `","level":"INFO","msg":"audit checkpoint"`)
	w.chain(body, sig)
	w.since = 0
}

func (w *auditWriter) Write(p []byte) (int, error) {
	w.mu.Lock()
	defer w.mu.Unlock()
	for _, line := range bytes.Split(bytes.TrimSuffix(p, []byte{'\n'}), []byte{'\n'}) {
		w.chain(line[:len(line)-1], "")
		w.since++
		if w.since >= 1000 {
			w.checkpoint()
		}
	}
	_, err := w.f.Write(w.out)
	w.out = w.out[:0]
	return len(p), err
}

func main() {
	if len(os.Args) < 3 {
		fmt.Fprintln(os.Stderr, "usage: audit <case> DIR [n]")
		os.Exit(2)
	}
	path := os.Args[2] + "/audit.log"
	n := 100000
	if len(os.Args) > 3 {
		n, _ = strconv.Atoi(os.Args[3])
	}
	seed := bytes.Repeat([]byte{5}, 32)
	key := ed25519.NewKeyFromSeed(seed)
	switch os.Args[1] {
	case "audit_write":
		os.Remove(path)
		f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0666)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		empty := sha256.Sum256(nil)
		w := &auditWriter{f: f, key: key, prev: b64.EncodeToString(empty[:])}
		log := slog.New(slog.NewJSONHandler(w, nil))
		took := 1500 * time.Microsecond
		t0 := time.Now()
		for i := 0; i < n; i++ {
			log.Info("request", "method", "GET", "status", 200, "took", took, "id", i)
		}
		w.mu.Lock()
		w.checkpoint()
		f.Write(w.out)
		w.mu.Unlock()
		f.Close()
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=audit_write impl=go ns=%.2f n=%d seq=%d\n", wall*1e9/float64(n), n, w.seq)
	case "audit_verify":
		t0 := time.Now()
		f, err := os.Open(path)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		pub := key.Public().(ed25519.PublicKey)
		empty := sha256.Sum256(nil)
		prev := b64.EncodeToString(empty[:])
		sc := bufio.NewScanner(f)
		sc.Buffer(make([]byte, 64<<10), 1<<20+2)
		var expect uint64 = 1
		records := 0
		for sc.Scan() {
			line := sc.Bytes()
			at := bytes.LastIndex(line, []byte(`"audit_seq":`))
			if at < 0 {
				fmt.Fprintln(os.Stderr, "broken at", records+1)
				os.Exit(1)
			}
			k := at + 12
			e := k
			for e < len(line) && line[e] >= '0' && line[e] <= '9' {
				e++
			}
			seq, _ := strconv.ParseUint(string(line[k:e]), 10, 64)
			k = e + len(`,"audit_prev":"`)
			p := string(line[k : k+43])
			if seq != expect || p != prev {
				fmt.Fprintln(os.Stderr, "broken at", records+1)
				os.Exit(1)
			}
			rest := line[k+43:]
			if len(rest) > 2 {
				sig, err := b64.DecodeString(string(rest[len(`","audit_sig":"`) : len(rest)-2]))
				msg := "sgcl-audit-v1\n" + strconv.FormatUint(seq, 10) + "\n" + p
				if err != nil || !ed25519.Verify(pub, []byte(msg), sig) {
					fmt.Fprintln(os.Stderr, "bad signature at", records+1)
					os.Exit(1)
				}
			}
			h := sha256.Sum256(line)
			prev = b64.EncodeToString(h[:])
			expect++
			records++
		}
		f.Close()
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=audit_verify impl=go ns=%.2f n=%d\n", wall*1e9/float64(records), records)
	default:
		fmt.Fprintln(os.Stderr, "no such case:", os.Args[1])
		os.Exit(2)
	}
}
