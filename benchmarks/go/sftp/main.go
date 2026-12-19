// SFTP in Go, the sftp benchmark's other side (benchmarks/net/ssh.cpp's
// sftp_upload and sftp_download, sgcl client against sgcl server):
// github.com/pkg/sftp v1.13.11's server over golang.org/x/crypto/ssh in this
// process on the loopback, its client putting or getting a file of MB
// megabytes (curve25519-sha256, aes128-gcm@openssh.com, Ed25519 keys), the
// connection included. Prints "ssh <case>/go-go ns/op=… MB/s=… wall=…s".
//
//	sftp sftp_upload [MB]     a file of MB megabytes (64 by default) put
//	sftp sftp_download [MB]   the same file got back
//
// A module of its own, built from the module cache without the network
// (GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off), its go.mod written when missing:
//
//	module sftpbench
//	go 1.26
//	require github.com/pkg/sftp v1.13.11
//	require golang.org/x/crypto v0.54.0
//
// (pkg/sftp v1.13.11 needs golang.org/x/crypto v0.54.0 and github.com/kr/fs
// v0.1.0 in the cache.)
package main

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"time"

	"github.com/pkg/sftp"
	"golang.org/x/crypto/ssh"
)

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: sftp <sftp_upload|sftp_download> [MB]")
		os.Exit(2)
	}
	what := os.Args[1]
	mb := 64
	if len(os.Args) > 2 {
		mb, _ = strconv.Atoi(os.Args[2])
	}
	dir, _ := os.MkdirTemp("", "sgcl_go_sftp_")
	defer os.RemoveAll(dir)
	block := make([]byte, 1<<20)
	for i := range block {
		block[i] = byte(uint32(i) * 2654435761 >> 24)
	}
	data := bytes.Repeat(block, mb)
	remote := filepath.Join(dir, "remote.bin")
	if what == "sftp_download" {
		os.WriteFile(remote, data, 0644)
	}
	_, hostPriv, _ := ed25519.GenerateKey(rand.Reader)
	hostSigner, _ := ssh.NewSignerFromKey(hostPriv)
	_, userPriv, _ := ed25519.GenerateKey(rand.Reader)
	userSigner, _ := ssh.NewSignerFromKey(userPriv)
	config := &ssh.ServerConfig{PublicKeyCallback: func(ssh.ConnMetadata, ssh.PublicKey) (*ssh.Permissions, error) { return nil, nil }}
	config.KeyExchanges = []string{"curve25519-sha256"}
	config.Ciphers = []string{"aes128-gcm@openssh.com"}
	config.AddHostKey(hostSigner)
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		panic(err)
	}
	go func() {
		for {
			c, err := l.Accept()
			if err != nil {
				return
			}
			go func() {
				_, chans, reqs, err := ssh.NewServerConn(c, config)
				if err != nil {
					return
				}
				go ssh.DiscardRequests(reqs)
				for nc := range chans {
					ch, requests, err := nc.Accept()
					if err != nil {
						continue
					}
					go func() {
						for req := range requests {
							ok := req.Type == "subsystem" && string(req.Payload[4:]) == "sftp"
							req.Reply(ok, nil)
							if ok {
								srv, _ := sftp.NewServer(ch, sftp.WithServerWorkingDirectory(dir))
								srv.Serve()
								ch.Close()
							}
						}
					}()
				}
			}()
		}
	}()
	t0 := time.Now()
	cc := &ssh.ClientConfig{User: "bench", Auth: []ssh.AuthMethod{ssh.PublicKeys(userSigner)}, HostKeyCallback: ssh.InsecureIgnoreHostKey()}
	cc.KeyExchanges = []string{"curve25519-sha256"}
	cc.Ciphers = []string{"aes128-gcm@openssh.com"}
	conn, err := ssh.Dial("tcp", l.Addr().String(), cc)
	if err != nil {
		panic(err)
	}
	client, err := sftp.NewClient(conn)
	if err != nil {
		panic(err)
	}
	var n int64
	if what == "sftp_upload" {
		f, err := client.Create(remote)
		if err != nil {
			panic(err)
		}
		n, err = f.ReadFrom(bytes.NewReader(data))
		f.Close()
	} else {
		f, err := client.Open(remote)
		if err != nil {
			panic(err)
		}
		local, err := os.Create(filepath.Join(dir, "local.bin")) // into a file, as the module's download
		if err != nil {
			panic(err)
		}
		n, err = f.WriteTo(local)
		local.Close()
		f.Close()
	}
	client.Close()
	conn.Close()
	wall := time.Since(t0).Seconds()
	if n != int64(mb)<<20 {
		fmt.Fprintln(os.Stderr, "short:", n)
		os.Exit(1)
	}
	fmt.Printf("ssh %s/go-go ns/op=%.1f MB/s=%.1f wall=%.2fs\n", what, wall*1e9, float64(mb)/wall, wall)
}
