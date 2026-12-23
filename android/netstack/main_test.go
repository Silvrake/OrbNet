package main

import (
	"github.com/noisysockets/netstack/pkg/tcpip"
	"github.com/noisysockets/netstack/pkg/tcpip/adapters/gonet"
	"github.com/noisysockets/netstack/pkg/tcpip/network/ipv4"
	"io"
	"net"
	"testing"
	"time"
)

func TestPrivateRoutes(t *testing.T) {
	m := create(net.ParseIP("100.96.0.5"), 16, 1380)
	defer m.s.Close()
	m.replaceShares([]byte{10, 0, 0, 0, 24, 100, 81, 2, 0, 24, 1, 1, 1, 0, 24, 10, 0, 0, 0, 0})
	for ip, want := range map[string]bool{"10.0.0.1": true, "100.81.2.1": true, "100.96.0.1": true, "10.0.1.1": false, "1.1.1.1": false, "127.0.0.1": false} {
		if m.routed(net.ParseIP(ip)) != want {
			t.Fatal(ip)
		}
	}
	m.replaceShares([]byte{100, 81, 2, 0, 24})
	if m.routed(net.ParseIP("10.0.0.1")) || !m.routed(net.ParseIP("100.81.2.1")) {
		t.Fatal("local conflict")
	}
	m.replaceShares(nil)
	if m.routed(net.ParseIP("100.81.2.1")) {
		t.Fatal("revocation")
	}
}
func TestPrivateMesh(t *testing.T) {
	a := create(net.ParseIP("100.96.0.5"), 16, 1380)
	b := create(net.ParseIP("100.96.0.2"), 16, 1380)
	if a == nil || b == nil {
		t.Fatal("create")
	}
	defer a.s.Close()
	defer b.s.Close()
	if _, err := a.dial(net.ParseIP("1.1.1.1"), 80); err == nil {
		t.Fatal("external dial")
	}
	done := make(chan struct{})
	defer close(done)
	pump := func(x, y *mesh) {
		for {
			select {
			case <-done:
				return
			default:
			}
			p := x.link.Read()
			if p == nil {
				time.Sleep(time.Millisecond)
				continue
			}
			v := p.ToView()
			y.inject(append([]byte(nil), v.AsSlice()...))
			v.Release()
			p.DecRef()
		}
	}
	go pump(a, b)
	go pump(b, a)
	l, err := gonet.ListenTCP(b.s, tcpip.FullAddress{NIC: 1, Port: 80}, ipv4.ProtocolNumber)
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	go func() {
		c, err := l.Accept()
		if err != nil {
			return
		}
		defer c.Close()
		io.Copy(c, c)
	}()
	c, err := a.dial(net.ParseIP("100.96.0.2"), 80)
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	c.SetDeadline(time.Now().Add(3 * time.Second))
	c.Write([]byte("OrbNet"))
	buf := make([]byte, 6)
	_, err = io.ReadFull(c, buf)
	if err != nil || string(buf) != "OrbNet" {
		t.Fatal("TCP failed", err)
	}
}
