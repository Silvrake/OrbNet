package main

import (
	"bytes"
	"context"
	"encoding/binary"
	"gvisor.dev/gvisor/pkg/buffer"
	"gvisor.dev/gvisor/pkg/tcpip"
	"gvisor.dev/gvisor/pkg/tcpip/adapters/gonet"
	"gvisor.dev/gvisor/pkg/tcpip/link/channel"
	"gvisor.dev/gvisor/pkg/tcpip/network/ipv4"
	"gvisor.dev/gvisor/pkg/tcpip/stack"
	"gvisor.dev/gvisor/pkg/tcpip/transport/tcp"
	"gvisor.dev/gvisor/pkg/tcpip/transport/udp"
	"io"
	"net"
	"net/netip"
	"testing"
	"time"
)

func TestGateway(t *testing.T) {
	var lan netip.Addr
	addrs, _ := net.InterfaceAddrs()
	for _, addr := range addrs {
		prefix, e := netip.ParsePrefix(addr.String())
		if e == nil && prefix.Addr().Is4() && prefix.Addr().IsPrivate() {
			lan = prefix.Addr()
			break
		}
	}
	if !lan.IsValid() {
		t.Skip("requires a private IPv4 interface")
	}
	host := lan
	out := make(chan []byte, 1024)
	g := newGateway(lan, 1380, out)
	defer g.close()
	s := stack.New(stack.Options{NetworkProtocols: []stack.NetworkProtocolFactory{ipv4.NewProtocol}, TransportProtocols: []stack.TransportProtocolFactory{tcp.NewProtocol, udp.NewProtocol}})
	defer s.Destroy()
	link := channel.New(512, 1380, "")
	if e := s.CreateNIC(1, link); e != nil {
		t.Fatal(e)
	}
	if e := s.AddProtocolAddress(1, tcpip.ProtocolAddress{Protocol: ipv4.ProtocolNumber, AddressWithPrefix: netip.MustParsePrefix("100.96.0.1/16")}, stack.AddressProperties{}); e != nil {
		t.Fatal(e)
	}
	s.SetRouteTable([]tcpip.Route{{Destination: netip.MustParsePrefix("0.0.0.0/0"), NIC: 1}})
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	go func() {
		for {
			pkt := link.ReadContext(ctx)
			if pkt == nil {
				return
			}
			v := pkt.ToView()
			pkt.DecRef()
			g.inject(bytes.Clone(v.AsSlice()))
			v.Release()
		}
	}()
	go func() {
		for {
			select {
			case p := <-out:
				pkt := stack.NewPacketBuffer(stack.PacketBufferOptions{Payload: buffer.MakeWithData(p)})
				link.InjectInbound(ipv4.ProtocolNumber, pkt)
				pkt.DecRef()
			case <-ctx.Done():
				return
			}
		}
	}()
	t.Run("TCP", func(t *testing.T) {
		srv, e := net.Listen("tcp4", host.String()+":0")
		if e != nil {
			t.Fatal(e)
		}
		defer srv.Close()
		go func() {
			c, e := srv.Accept()
			if e != nil {
				return
			}
			defer c.Close()
			if c.RemoteAddr().(*net.TCPAddr).AddrPort().Addr() != lan {
				return
			}
			io.Copy(c, c)
		}()
		c, e := gonet.DialContextTCP(ctx, s, tcpip.FullAddress{Addr: host, Port: uint16(srv.Addr().(*net.TCPAddr).Port)}, ipv4.ProtocolNumber)
		if e != nil {
			t.Fatal(e)
		}
		defer c.Close()
		c.SetDeadline(time.Now().Add(5 * time.Second))
		msg := bytes.Repeat([]byte("orb"), 32000)
		if _, e = c.Write(msg); e != nil {
			t.Fatal(e)
		}
		c.CloseWrite()
		got, e := io.ReadAll(c)
		if e != nil || !bytes.Equal(got, msg) {
			t.Fatalf("read %d: %v", len(got), e)
		}
	})
	t.Run("UDP", func(t *testing.T) {
		srv, e := net.ListenPacket("udp4", host.String()+":0")
		if e != nil {
			t.Fatal(e)
		}
		defer srv.Close()
		go func() {
			b := make([]byte, 2048)
			for {
				n, a, e := srv.ReadFrom(b)
				if e != nil {
					return
				}
				if a.(*net.UDPAddr).AddrPort().Addr() == lan {
					srv.WriteTo(b[:n], a)
				}
			}
		}()
		c, e := gonet.DialUDP(s, nil, &tcpip.FullAddress{Addr: host, Port: uint16(srv.LocalAddr().(*net.UDPAddr).Port)}, ipv4.ProtocolNumber)
		if e != nil {
			t.Fatal(e)
		}
		defer c.Close()
		c.SetDeadline(time.Now().Add(3 * time.Second))
		for _, size := range []int{12, 1200, 31} {
			msg := bytes.Repeat([]byte{5}, size)
			if _, e = c.Write(msg); e != nil {
				t.Fatal(e)
			}
			b := make([]byte, 2048)
			n, e := c.Read(b)
			if e != nil || !bytes.Equal(b[:n], msg) {
				t.Fatalf("read %d: %v", n, e)
			}
		}
	})
}
func TestEcho(t *testing.T) {
	out := make(chan []byte, 1)
	g := newGateway(netip.MustParseAddr("10.0.16.100"), 1380, out)
	defer g.close()
	g.echo = func(lan, dst netip.Addr, data []byte, ttl byte) bool {
		return lan.String() == "10.0.16.100" && dst.String() == "10.0.16.1" && ttl == 127 && string(data) == "hello"
	}
	p := []byte{69, 0, 0, 33, 0, 0, 0, 0, 128, 1, 0, 0, 100, 96, 0, 1, 10, 0, 16, 1, 8, 0, 0, 0, 2, 1, 3, 4, 'h', 'e', 'l', 'l', 'o'}
	seal := func() { p[10] = 0; p[11] = 0; binary.BigEndian.PutUint16(p[10:], checksum(p[:20])) }
	seal()
	binary.BigEndian.PutUint16(p[22:], checksum(p[20:]))
	if !g.inject(bytes.Clone(p)) {
		t.Fatal("rejected echo")
	}
	select {
	case b := <-out:
		if checksum(b[:20]) != 0 || checksum(b[20:]) != 0 || !bytes.Equal(b[24:], p[24:]) || b[20] != 0 || !bytes.Equal(b[12:16], p[16:20]) {
			t.Fatal(b)
		}
	case <-time.After(time.Second):
		t.Fatal("no reply")
	}
	p[19] = 2
	seal()
	g.inject(bytes.Clone(p))
	select {
	case <-out:
		t.Fatal("false positive")
	case <-time.After(100 * time.Millisecond):
	}
	p[6] = 32
	seal()
	if g.inject(p) {
		t.Fatal("fragment accepted")
	}
}
