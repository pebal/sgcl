// crypto::sealer's formats in Go (benchmarks/crypto/sealer.cpp has the SGCL
// side, the same cases and lengths): sealed data as sealer.h writes it
// (version, key id, a random 24-byte nonce, XChaCha20-Poly1305 of
// golang.org/x/crypto with the additional data "sgcl-sealer-1" || purpose)
// and signed tokens (HMAC-SHA256 over the token's bytes, the purpose's
// length and the purpose, base64url without padding). Prints one line: ns
// per call, after a quarter of a second thrown away and about two seconds
// timed.
//
//	sealer <seal|open|sign-token|verify-token> [length=64]
package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"fmt"
	"os"
	"strconv"
	"time"

	"golang.org/x/crypto/chacha20poly1305"
)

var sink int

func run(f func() int, seconds float64) (int, float64) {
	calls := 0
	t0 := time.Now()
	for {
		for i := 0; i < 64; i++ {
			sink += f()
		}
		calls += 64
		if w := time.Since(t0).Seconds(); w >= seconds {
			return calls, w
		}
	}
}

func main() {
	what := os.Args[1]
	n := 64
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	key := make([]byte, 32)
	for i := range key {
		key[i] = byte(i)
	}
	aead, _ := chacha20poly1305.NewX(key)
	data := make([]byte, n)
	purpose := []byte("session")
	ad := append([]byte("sgcl-sealer-1"), purpose...)
	seal := func() []byte {
		out := make([]byte, 5, 5+24+n+16)
		out[0] = 1
		binary.BigEndian.PutUint32(out[1:], 0x01020304)
		nonce := make([]byte, 24)
		rand.Read(nonce)
		out = append(out, nonce...)
		return aead.Seal(out, nonce, data, ad)
	}
	sealed := seal()
	sign := func() string {
		t := make([]byte, 13, 13+len(data)+32)
		t[0] = 2
		binary.BigEndian.PutUint32(t[1:], 0x01020304)
		binary.BigEndian.PutUint64(t[5:], uint64(time.Now().UnixMilli()+60000))
		t = append(t, data...)
		m := hmac.New(sha256.New, key)
		m.Write(t)
		var l [4]byte
		binary.BigEndian.PutUint32(l[:], uint32(len(purpose)))
		m.Write(l[:])
		m.Write(purpose)
		return base64.RawURLEncoding.EncodeToString(m.Sum(t))
	}
	token := sign()
	var f func() int
	switch what {
	case "seal":
		f = func() int { return len(seal()) }
	case "open":
		f = func() int {
			p, err := aead.Open(nil, sealed[5:29], sealed[29:], ad)
			if err != nil {
				panic(err)
			}
			return len(p)
		}
	case "sign-token":
		f = func() int { return len(sign()) }
	case "verify-token":
		f = func() int {
			b, err := base64.RawURLEncoding.DecodeString(token)
			if err != nil {
				panic(err)
			}
			m := hmac.New(sha256.New, key)
			m.Write(b[:len(b)-32])
			var l [4]byte
			binary.BigEndian.PutUint32(l[:], uint32(len(purpose)))
			m.Write(l[:])
			m.Write(purpose)
			if !hmac.Equal(m.Sum(nil), b[len(b)-32:]) || int64(binary.BigEndian.Uint64(b[5:13])) < time.Now().UnixMilli() {
				panic("bad")
			}
			return len(b) - 45
		}
	default:
		fmt.Fprintln(os.Stderr, "unknown case")
		os.Exit(2)
	}
	run(f, 0.25)
	calls, wall := run(f, 2)
	fmt.Printf("sealer %s go length=%d ns/op=%.1f\n", what, n, wall*1e9/float64(calls))
}
