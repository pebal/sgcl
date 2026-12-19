// A TLS server of Go's crypto/tls for tls_key_log.cpp: the certificate and
// key given, TLS 1.2 or 1.3 alone, its NSS key log written to the file
// given (Config.KeyLogWriter); for each connection it reads a line, the
// exporter's label, and answers with the hex of 32 bytes of
// ConnectionState.ExportKeyingMaterial(label, nil, 32) and a newline.
// Prints "port N" once it listens. The standard library alone.
//
//	go_exporter CERT KEY 1.2|1.3 KEYLOG
package main

import (
	"bufio"
	"crypto/tls"
	"encoding/hex"
	"fmt"
	"net"
	"os"
	"strings"
)

func main() {
	cert, err := tls.LoadX509KeyPair(os.Args[1], os.Args[2])
	if err != nil {
		panic(err)
	}
	version := uint16(tls.VersionTLS13)
	if os.Args[3] == "1.2" {
		version = tls.VersionTLS12
	}
	keys, err := os.Create(os.Args[4])
	if err != nil {
		panic(err)
	}
	cfg := &tls.Config{Certificates: []tls.Certificate{cert}, MinVersion: version, MaxVersion: version, KeyLogWriter: keys}
	l, err := tls.Listen("tcp", "127.0.0.1:0", cfg)
	if err != nil {
		panic(err)
	}
	fmt.Printf("port %d\n", l.Addr().(*net.TCPAddr).Port)
	os.Stdout.Sync()
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		go func(c net.Conn) {
			defer c.Close()
			line, err := bufio.NewReader(c).ReadString('\n')
			if err != nil {
				return
			}
			st := c.(*tls.Conn).ConnectionState()
			km, err := st.ExportKeyingMaterial(strings.TrimSpace(line), nil, 32)
			if err != nil {
				fmt.Fprintf(c, "error %v\n", err)
				return
			}
			fmt.Fprintf(c, "%s\n", hex.EncodeToString(km))
		}(c)
	}
}
