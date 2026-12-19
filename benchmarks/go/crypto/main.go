// The crypto module's cases that Go's standard library has, in Go
// (benchmarks/crypto/crypto.cpp has the SGCL and OpenSSL sides, the same
// cases, keys and lengths). Prints one line: ns per call and MB/s, after a
// quarter of a second thrown away and about two seconds timed.
//
//	crypto <case> [length=1024]
//
//	md5                    the MD5 of `length` bytes (md5.Sum)
//	cshake128 cshake256    32 bytes of cSHAKE of `length` bytes under the
//	                       customization "Email Signature" (sha3.NewCSHAKE128/256)
//	shake128               32 bytes of SHAKE128 (sha3.SumSHAKE128)
//	shake128-of            the same, beside sgcl's one-shot shake128::of
//	aes256cbc-encrypt      CBC encryption of `length` bytes (whole blocks), the
//	aes256cbc-decrypt      chain carried from call to call: cipher.NewCBCEncrypter
//	                       / NewCBCDecrypter's CryptBlocks, in place
//	p521-keygen            an ECDSA P-521 key generated
//	p521-sign              a signature of a SHA-512 digest (ecdsa.SignASN1)
//	p521-verify            its verification (ecdsa.VerifyASN1)
//	p521-ecdh              an ECDH shared secret with a fixed peer (crypto/ecdh)
//	key-pem-read           an RSA-2048 key's PKCS #8 PEM decoded (pem.Decode)
//	key-pem-write          and encoded (pem.EncodeToMemory)
//	totp                   a TOTP code of six digits, HMAC-SHA1 over the step
//	cose-verify            a COSE_Sign1 (RFC 9052) of `length` bytes, ES256,
//	                       verified: no COSE library in Go's standard
//	                       library, the CBOR read and the Sig_structure
//	                       written by hand, crypto/ecdsa's Verify
//	webauthn-login         a WebAuthn assertion verified as a relying party
//	                       verifies one (the JSON, the client data's type,
//	                       challenge and origin, the authenticator data's
//	                       RP ID hash and flags, ES256 over the authenticator
//	                       data and the client data's hash): by hand on
//	                       encoding/json, encoding/base64 and crypto/ecdsa
//	random                 `length` random bytes a call into a buffer made
//	                       once (crypto/rand.Read; on macOS arc4random_buf,
//	                       as its documentation says)
package main

import (
	"bytes"
	"crypto/aes"
	"crypto/cipher"
	"crypto/ecdh"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/hmac"
	"crypto/md5"
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha1"
	"crypto/sha256"
	"crypto/sha3"
	"crypto/sha512"
	"crypto/x509"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"math/big"
	"os"
	"strconv"
	"time"
)

var sink uint64

func runFor(f func() uint64, seconds float64, batch int) (uint64, float64) {
	var calls, acc uint64
	t0 := time.Now()
	wall := 0.0
	for wall < seconds {
		for i := 0; i < batch; i++ {
			acc += f()
		}
		calls += uint64(batch)
		wall = time.Since(t0).Seconds()
	}
	sink = acc
	return calls, wall
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: crypto <md5|cshake128|cshake256|shake128|shake128-of|aes256cbc-encrypt|aes256cbc-decrypt|p521-keygen|p521-sign|p521-verify|p521-ecdh|key-pem-read|key-pem-write|totp|cose-verify|webauthn-login|random> [length]")
		os.Exit(2)
	}
	what := os.Args[1]
	n := 1024
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	key := make([]byte, 32)
	for i := range key {
		key[i] = byte(i + 1)
	}
	data := make([]byte, n)
	for i := range data {
		data[i] = byte(i * 7)
	}
	digest := sha512.Sum512([]byte("the message"))
	batch := 64
	var f func() uint64
	switch what {
	case "cshake128", "cshake256":
		custom := []byte("Email Signature")
		b128 := what == "cshake128"
		out := make([]byte, 32)
		f = func() uint64 {
			var x *sha3.SHAKE
			if b128 {
				x = sha3.NewCSHAKE128(nil, custom)
			} else {
				x = sha3.NewCSHAKE256(nil, custom)
			}
			x.Write(data)
			x.Read(out)
			return uint64(out[0])
		}
	case "shake128", "shake128-of":
		f = func() uint64 {
			d := sha3.SumSHAKE128(data, 32)
			return uint64(d[0])
		}
	case "md5":
		f = func() uint64 {
			d := md5.Sum(data)
			return uint64(d[0])
		}
	case "aes256cbc-encrypt", "aes256cbc-decrypt":
		block, _ := aes.NewCipher(key)
		iv := make([]byte, 16)
		for i := range iv {
			iv[i] = 7
		}
		var mode cipher.BlockMode
		if what == "aes256cbc-encrypt" {
			mode = cipher.NewCBCEncrypter(block, iv)
		} else {
			mode = cipher.NewCBCDecrypter(block, iv)
		}
		whole := data[:n/16*16]
		f = func() uint64 {
			mode.CryptBlocks(whole, whole)
			return uint64(whole[0])
		}
	case "p521-keygen":
		f = func() uint64 {
			k, _ := ecdsa.GenerateKey(elliptic.P521(), rand.Reader)
			return uint64(k.D.Bits()[0])
		}
	case "p521-sign", "p521-verify":
		k, _ := ecdsa.GenerateKey(elliptic.P521(), rand.Reader)
		sig, _ := ecdsa.SignASN1(rand.Reader, k, digest[:])
		if what == "p521-sign" {
			f = func() uint64 {
				s, _ := ecdsa.SignASN1(rand.Reader, k, digest[:])
				return uint64(s[0])
			}
		} else {
			f = func() uint64 {
				if !ecdsa.VerifyASN1(&k.PublicKey, digest[:], sig) {
					panic("p521-verify")
				}
				return 1
			}
		}
	case "p521-ecdh":
		priv, _ := ecdh.P521().GenerateKey(rand.Reader)
		peer, _ := ecdh.P521().GenerateKey(rand.Reader)
		pub := peer.PublicKey()
		f = func() uint64 {
			s, _ := priv.ECDH(pub)
			return uint64(s[0])
		}
	case "key-pem-read", "key-pem-write":
		key, _ := rsa.GenerateKey(rand.Reader, 2048)
		der, _ := x509.MarshalPKCS8PrivateKey(key)
		text := pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: der})
		fmt.Fprintf(os.Stderr, "key-pem: %d characters, %d bytes of DER\n", len(text), len(der))
		if what == "key-pem-read" {
			f = func() uint64 {
				b, _ := pem.Decode(text)
				return uint64(len(b.Bytes))
			}
		} else {
			f = func() uint64 {
				return uint64(len(pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: der})))
			}
		}
	case "totp":
		secret := []byte("12345678901234567890")
		var step uint64 = 59 / 30
		f = func() uint64 {
			var msg [8]byte
			binary.BigEndian.PutUint64(msg[:], step)
			step++
			m := hmac.New(sha1.New, secret)
			m.Write(msg[:])
			sum := m.Sum(nil)
			off := sum[len(sum)-1] & 15
			code := (binary.BigEndian.Uint32(sum[off:]) & 0x7fffffff) % 1000000
			return uint64(code)
		}
	case "cose-verify":
		k, _ := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		msg := coseSign1(data, k)
		f = func() uint64 {
			p, err := coseVerify1(msg, &k.PublicKey)
			if err != nil {
				panic(err)
			}
			return uint64(len(p))
		}
	case "webauthn-login":
		k, _ := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		answer, challenge := webauthnAssertion(k)
		f = func() uint64 {
			c, err := webauthnVerify(answer, "example.com", "https://example.com", challenge, []byte{1, 2, 3, 4}, &k.PublicKey)
			if err != nil {
				panic(err)
			}
			return uint64(c)
		}
	case "random":
		out := make([]byte, n)
		f = func() uint64 {
			if _, err := rand.Read(out); err != nil {
				panic(err)
			}
			return uint64(out[0])
		}
	default:
		fmt.Fprintln(os.Stderr, "unknown case", what)
		os.Exit(2)
	}
	runFor(f, 0.25, batch)
	calls, wall := runFor(f, 2.0, batch)
	ns := wall * 1e9 / float64(calls)
	mbs := float64(n) * float64(calls) / wall / 1e6
	fmt.Printf("crypto %s go length=%d ns/op=%.1f MB/s=%.0f wall=%.2fs\n", what, n, ns, mbs, wall)
}

// CBOR heads (RFC 8949), the few the COSE cases need
func cborHead(out []byte, major byte, n uint64) []byte {
	switch {
	case n < 24:
		return append(out, major<<5|byte(n))
	case n < 1<<8:
		return append(out, major<<5|24, byte(n))
	case n < 1<<16:
		return append(out, major<<5|25, byte(n>>8), byte(n))
	default:
		return append(out, major<<5|26, byte(n>>24), byte(n>>16), byte(n>>8), byte(n))
	}
}

func cborBytes(out, b []byte) []byte {
	return append(cborHead(out, 2, uint64(len(b))), b...)
}

type cborReader struct {
	p  []byte
	at int
}

var errCbor = errors.New("cose: not a COSE_Sign1")

func (r *cborReader) head() (byte, uint64, error) {
	if r.at >= len(r.p) {
		return 0, 0, errCbor
	}
	b := r.p[r.at]
	r.at++
	major, info := b>>5, b&31
	if info < 24 {
		return major, uint64(info), nil
	}
	size := 0
	switch info {
	case 24:
		size = 1
	case 25:
		size = 2
	case 26:
		size = 4
	case 27:
		size = 8
	default:
		return 0, 0, errCbor
	}
	if len(r.p)-r.at < size {
		return 0, 0, errCbor
	}
	var n uint64
	for i := 0; i < size; i++ {
		n = n<<8 | uint64(r.p[r.at+i])
	}
	r.at += size
	return major, n, nil
}

func (r *cborReader) bytes() ([]byte, error) {
	major, n, err := r.head()
	if err != nil || major != 2 || uint64(len(r.p)-r.at) < n {
		return nil, errCbor
	}
	b := r.p[r.at : r.at+int(n)]
	r.at += int(n)
	return b, nil
}

func sigStructure(protected, payload []byte) []byte {
	tbs := cborHead(nil, 4, 4)
	tbs = append(cborHead(tbs, 3, 10), "Signature1"...)
	tbs = cborBytes(tbs, protected)
	tbs = cborBytes(tbs, nil)
	return cborBytes(tbs, payload)
}

func coseSign1(payload []byte, k *ecdsa.PrivateKey) []byte {
	protected := []byte{0xa1, 0x01, 0x26} // {1: -7}
	h := sha256.Sum256(sigStructure(protected, payload))
	r, s, _ := ecdsa.Sign(rand.Reader, k, h[:])
	sig := make([]byte, 64)
	r.FillBytes(sig[:32])
	s.FillBytes(sig[32:])
	m := cborHead(nil, 6, 18)
	m = cborHead(m, 4, 4)
	m = cborBytes(m, protected)
	m = cborHead(m, 5, 0)
	m = cborBytes(m, payload)
	return cborBytes(m, sig)
}

func coseVerify1(msg []byte, pub *ecdsa.PublicKey) ([]byte, error) {
	r := cborReader{p: msg}
	major, n, err := r.head()
	if err != nil {
		return nil, err
	}
	if major == 6 {
		if n != 18 {
			return nil, errCbor
		}
		if major, n, err = r.head(); err != nil {
			return nil, err
		}
	}
	if major != 4 || n != 4 {
		return nil, errCbor
	}
	protected, err := r.bytes()
	if err != nil {
		return nil, err
	}
	if major, n, err = r.head(); err != nil || major != 5 || n != 0 {
		return nil, errCbor
	}
	payload, err := r.bytes()
	if err != nil {
		return nil, err
	}
	sig, err := r.bytes()
	if err != nil || len(sig) != 64 || r.at != len(msg) {
		return nil, errCbor
	}
	// the protected header {1: -7}
	ph := cborReader{p: protected}
	if major, n, err = ph.head(); err != nil || major != 5 || n != 1 {
		return nil, errCbor
	}
	if major, n, err = ph.head(); err != nil || major != 0 || n != 1 {
		return nil, errCbor
	}
	if major, n, err = ph.head(); err != nil || major != 1 || n != 6 {
		return nil, errors.New("cose: the message's algorithm is not ES256")
	}
	h := sha256.Sum256(sigStructure(protected, payload))
	if !ecdsa.Verify(pub, h[:], new(big.Int).SetBytes(sig[:32]), new(big.Int).SetBytes(sig[32:])) {
		return nil, errors.New("cose: the signature does not verify")
	}
	return payload, nil
}

// The assertion bench_crypto's webauthn-login makes: the same JSON, client
// data, authenticator data (UP and UV, sign count 9) and ES256 in DER
func webauthnAssertion(k *ecdsa.PrivateKey) ([]byte, []byte) {
	challenge := bytes.Repeat([]byte{7}, 32)
	b64 := base64.RawURLEncoding.EncodeToString
	cd := `{"type":"webauthn.get","challenge":"` + b64(challenge) + `","origin":"https://example.com"}`
	rp := sha256.Sum256([]byte("example.com"))
	auth := append(rp[:], 0x05, 0, 0, 0, 9)
	cdh := sha256.Sum256([]byte(cd))
	h := sha256.Sum256(append(append([]byte{}, auth...), cdh[:]...))
	sig, _ := ecdsa.SignASN1(rand.Reader, k, h[:])
	j := `{"id":"AQIDBA","rawId":"AQIDBA","type":"public-key","response":{"clientDataJSON":"` + b64([]byte(cd)) +
		`","authenticatorData":"` + b64(auth) + `","signature":"` + b64(sig) + `"}}`
	return []byte(j), challenge
}

type webauthnResponse struct {
	ID       string `json:"id"`
	RawID    string `json:"rawId"`
	Type     string `json:"type"`
	Response struct {
		ClientDataJSON    string `json:"clientDataJSON"`
		AuthenticatorData string `json:"authenticatorData"`
		Signature         string `json:"signature"`
		UserHandle        string `json:"userHandle"`
	} `json:"response"`
}

type webauthnClientData struct {
	Type        string `json:"type"`
	Challenge   string `json:"challenge"`
	Origin      string `json:"origin"`
	CrossOrigin bool   `json:"crossOrigin"`
}

func webauthnVerify(answer []byte, rpID, origin string, challenge, credID []byte, pub *ecdsa.PublicKey) (uint32, error) {
	var r webauthnResponse
	if err := json.Unmarshal(answer, &r); err != nil {
		return 0, err
	}
	dec := base64.RawURLEncoding.DecodeString
	raw, err := dec(r.RawID)
	if err != nil || r.Type != "public-key" || r.ID != r.RawID || !bytes.Equal(raw, credID) {
		return 0, errors.New("webauthn: another credential")
	}
	cd, err := dec(r.Response.ClientDataJSON)
	if err != nil {
		return 0, err
	}
	auth, err := dec(r.Response.AuthenticatorData)
	if err != nil {
		return 0, err
	}
	sig, err := dec(r.Response.Signature)
	if err != nil {
		return 0, err
	}
	var c webauthnClientData
	if err := json.Unmarshal(cd, &c); err != nil {
		return 0, err
	}
	ch, err := dec(c.Challenge)
	if err != nil || c.Type != "webauthn.get" || !bytes.Equal(ch, challenge) || c.Origin != origin || c.CrossOrigin {
		return 0, errors.New("webauthn: the client data")
	}
	if len(auth) < 37 {
		return 0, errors.New("webauthn: authenticator data")
	}
	rp := sha256.Sum256([]byte(rpID))
	if !bytes.Equal(auth[:32], rp[:]) || auth[32]&1 == 0 {
		return 0, errors.New("webauthn: the RP ID hash or UP")
	}
	cdh := sha256.Sum256(cd)
	h := sha256.Sum256(append(append(make([]byte, 0, len(auth)+32), auth...), cdh[:]...))
	if !ecdsa.VerifyASN1(pub, h[:], sig) {
		return 0, errors.New("webauthn: the signature")
	}
	return binary.BigEndian.Uint32(auth[33:37]), nil
}
