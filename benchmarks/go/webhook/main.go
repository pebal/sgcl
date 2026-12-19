// Go's side of bench_g4a's webhook cases: Standard Webhooks' v1 signature
// (HMAC-SHA256 of id.timestamp.body, base64) made and verified by hand with
// crypto/hmac, the header parsed as the spec writes it, hmac.Equal, the
// timestamp's tolerance. One case per run, ns per operation.
//
//	webhook webhook_sign|webhook_verify [n]
package main

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"os"
	"strconv"
	"strings"
	"time"
)

func sign(key []byte, id string, ts int64, body []byte) (string, string, string) {
	t := strconv.FormatInt(ts, 10)
	m := hmac.New(sha256.New, key)
	m.Write([]byte(id))
	m.Write([]byte("."))
	m.Write([]byte(t))
	m.Write([]byte("."))
	m.Write(body)
	return id, t, "v1," + base64.StdEncoding.EncodeToString(m.Sum(nil))
}

func verify(key []byte, id, ts, sig string, body []byte, now int64) bool {
	n, err := strconv.ParseInt(ts, 10, 64)
	if err != nil || n < now-300 || n > now+300 {
		return false
	}
	m := hmac.New(sha256.New, key)
	m.Write([]byte(id))
	m.Write([]byte("."))
	m.Write([]byte(ts))
	m.Write([]byte("."))
	m.Write(body)
	want := m.Sum(nil)
	for _, e := range strings.Split(sig, " ") {
		v, s, ok := strings.Cut(e, ",")
		if !ok || v != "v1" {
			continue
		}
		got, err := base64.StdEncoding.DecodeString(s)
		if err == nil && hmac.Equal(got, want) {
			return true
		}
	}
	return false
}

func main() {
	what := os.Args[1]
	n := 1000000
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	key, _ := base64.StdEncoding.DecodeString(strings.TrimPrefix("whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw", "whsec_"))
	body := []byte(strings.Repeat("w", 1024))
	sink := 0
	switch what {
	case "webhook_sign":
		for i := 0; i < n/10; i++ {
			_, _, s := sign(key, "msg_1", 1700000000, body)
			sink += len(s)
		}
		t0 := time.Now()
		for i := 0; i < n; i++ {
			_, _, s := sign(key, "msg_1", 1700000000, body)
			sink += len(s)
		}
		fmt.Printf("g4a webhook_sign ns/op=%.1f\n", float64(time.Since(t0).Nanoseconds())/float64(n))
	case "webhook_verify":
		id, ts, sig := sign(key, "msg_1", 1700000000, body)
		for i := 0; i < n/10; i++ {
			if verify(key, id, ts, sig, body, 1700000000) {
				sink++
			}
		}
		t0 := time.Now()
		for i := 0; i < n; i++ {
			if verify(key, id, ts, sig, body, 1700000000) {
				sink++
			}
		}
		fmt.Printf("g4a webhook_verify ns/op=%.1f\n", float64(time.Since(t0).Nanoseconds())/float64(n))
	}
	if sink == 42 {
		os.Exit(1)
	}
}
