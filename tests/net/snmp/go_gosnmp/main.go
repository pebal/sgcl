// An SNMPv3 manager of github.com/gosnmp/gosnmp (v1.45.0 of the Go module
// cache), the independent implementation of tests/net/snmp/homebrew.cpp for
// what net-snmp of this machine does not take: AES-192 and AES-256 privacy
// (draft-blumenthal-aes-usm-04 and the Reeder form Cisco uses). Run, never
// read; built by the test in a module of its own (GOFLAGS=-mod=mod
// GOPROXY=off).
//
//	go_gosnmp ADDR USER AUTH AUTHPASS PRIV PRIVPASS get OID...
//	go_gosnmp ADDR USER AUTH AUTHPASS PRIV PRIVPASS walk OID
//	go_gosnmp ADDR USER AUTH AUTHPASS PRIV PRIVPASS set OID TEXT
//
// AUTH: SHA, SHA224, SHA256, SHA384, SHA512; PRIV: NoPriv, AES, AES192,
// AES256, AES192C, AES256C. Prints a line per variable, "OID TYPE VALUE"
// (an OCTET STRING as text, a number in decimal), or "error ..." and exit 1.
package main

import (
	"fmt"
	"net"
	"os"
	"strconv"
	"time"

	"github.com/gosnmp/gosnmp"
)

func authOf(s string) gosnmp.SnmpV3AuthProtocol {
	switch s {
	case "SHA":
		return gosnmp.SHA
	case "SHA224":
		return gosnmp.SHA224
	case "SHA256":
		return gosnmp.SHA256
	case "SHA384":
		return gosnmp.SHA384
	case "SHA512":
		return gosnmp.SHA512
	}
	return gosnmp.NoAuth
}

func privOf(s string) gosnmp.SnmpV3PrivProtocol {
	switch s {
	case "AES":
		return gosnmp.AES
	case "AES192":
		return gosnmp.AES192
	case "AES256":
		return gosnmp.AES256
	case "AES192C":
		return gosnmp.AES192C
	case "AES256C":
		return gosnmp.AES256C
	}
	return gosnmp.NoPriv
}

func print(v gosnmp.SnmpPDU) {
	switch v.Type {
	case gosnmp.OctetString:
		fmt.Printf("%s OctetString %s\n", v.Name, string(v.Value.([]byte)))
	case gosnmp.ObjectIdentifier:
		fmt.Printf("%s ObjectIdentifier %s\n", v.Name, v.Value.(string))
	case gosnmp.NoSuchObject, gosnmp.NoSuchInstance, gosnmp.EndOfMibView:
		fmt.Printf("%s %s -\n", v.Name, v.Type)
	default:
		fmt.Printf("%s %s %s\n", v.Name, v.Type, gosnmp.ToBigInt(v.Value).String())
	}
}

func fail(err error) {
	fmt.Println("error", err)
	os.Exit(1)
}

func main() {
	if len(os.Args) < 9 {
		fmt.Fprintln(os.Stderr, "usage: go_gosnmp ADDR USER AUTH AUTHPASS PRIV PRIVPASS get|walk|set ...")
		os.Exit(2)
	}
	host, port, err := net.SplitHostPort(os.Args[1])
	if err != nil {
		fail(err)
	}
	p, _ := strconv.Atoi(port)
	flags := gosnmp.AuthPriv
	if os.Args[5] == "NoPriv" {
		flags = gosnmp.AuthNoPriv
	}
	g := &gosnmp.GoSNMP{
		Target:         host,
		Port:           uint16(p),
		Version:        gosnmp.Version3,
		Timeout:        5 * time.Second,
		Retries:        1,
		MaxRepetitions: 20,
		SecurityModel:  gosnmp.UserSecurityModel,
		MsgFlags:       flags,
		SecurityParameters: &gosnmp.UsmSecurityParameters{
			UserName:                 os.Args[2],
			AuthenticationProtocol:   authOf(os.Args[3]),
			AuthenticationPassphrase: os.Args[4],
			PrivacyProtocol:          privOf(os.Args[5]),
			PrivacyPassphrase:        os.Args[6],
		},
	}
	if err := g.Connect(); err != nil {
		fail(err)
	}
	defer g.Conn.Close()
	switch os.Args[7] {
	case "get":
		r, err := g.Get(os.Args[8:])
		if err != nil {
			fail(err)
		}
		if r.Error != gosnmp.NoError {
			fmt.Println("error-status", r.Error)
		}
		for _, v := range r.Variables {
			print(v)
		}
	case "walk":
		vs, err := g.WalkAll(os.Args[8])
		if err != nil {
			fail(err)
		}
		for _, v := range vs {
			print(v)
		}
	case "set":
		r, err := g.Set([]gosnmp.SnmpPDU{{Name: os.Args[8], Type: gosnmp.OctetString, Value: os.Args[9]}})
		if err != nil {
			fail(err)
		}
		if r.Error != gosnmp.NoError {
			fmt.Println("error-status", r.Error)
		}
		for _, v := range r.Variables {
			print(v)
		}
	default:
		fail(fmt.Errorf("unknown command %s", os.Args[7]))
	}
}
