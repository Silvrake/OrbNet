// OrbNet IPv4 subnet gateway. Only the daemon thread calls inject, read and
// reset. Socket workers own no C pointers and never touch mesh session keys.
package main

import (
	"context"
	"encoding/binary"
	"io"
	"net"
	"net/netip"
	"sync"
	"time"

	"gvisor.dev/gvisor/pkg/buffer"
	"gvisor.dev/gvisor/pkg/tcpip"
	"gvisor.dev/gvisor/pkg/tcpip/adapters/gonet"
	"gvisor.dev/gvisor/pkg/tcpip/link/channel"
	"gvisor.dev/gvisor/pkg/tcpip/network/ipv4"
	"gvisor.dev/gvisor/pkg/tcpip/stack"
	"gvisor.dev/gvisor/pkg/tcpip/transport/tcp"
	"gvisor.dev/gvisor/pkg/tcpip/transport/udp"
	"gvisor.dev/gvisor/pkg/waiter"
)

type gateway struct {
	ctx    context.Context
	cancel context.CancelFunc
	lan    netip.Addr
	link   *channel.Endpoint
	stack  *stack.Stack
	slots  chan struct{}
	probes chan struct{}
	output chan []byte
	echo   func(netip.Addr, netip.Addr, []byte, byte) bool
}

func newGateway(lan netip.Addr, mtu uint32, out chan []byte) *gateway {
	ctx, cancel := context.WithCancel(context.Background())
	g := &gateway{ctx: ctx, cancel: cancel, lan: lan, link: channel.New(512, mtu, ""), output: out, slots: make(chan struct{}, 512), probes: make(chan struct{}, 32)}
	s := stack.New(stack.Options{NetworkProtocols: []stack.NetworkProtocolFactory{ipv4.NewProtocol}, TransportProtocols: []stack.TransportProtocolFactory{tcp.NewProtocol, udp.NewProtocol}})
	g.stack = s
	if s.CreateNIC(1, g.link) != nil || s.SetPromiscuousMode(1, true) != nil || s.SetSpoofing(1, true) != nil {
		g.close()
		return nil
	}
	s.SetRouteTable([]tcpip.Route{{Destination: netip.MustParsePrefix("0.0.0.0/0"), NIC: 1}})
	s.SetTransportProtocolHandler(tcp.ProtocolNumber, tcp.NewForwarder(s, 0, 128, g.startTCP).HandlePacket)
	s.SetTransportProtocolHandler(udp.ProtocolNumber, udp.NewForwarder(s, g.startUDP).HandlePacket)
	go func() {
		for {
			pkt := g.link.ReadContext(ctx)
			if pkt == nil {
				return
			}
			v := pkt.ToView()
			pkt.DecRef()
			g.send(append([]byte(nil), v.AsSlice()...))
			v.Release()
		}
	}()
	return g
}
func (g *gateway) send(p []byte) {
	select {
	case g.output <- p:
	default:
	}
}
func (g *gateway) close() { g.cancel(); g.stack.Close(); g.link.Close(); go g.stack.Wait() }
func (g *gateway) dial(proto string, id stack.TransportEndpointID) (net.Conn, error) {
	ip := net.IP(g.lan.AsSlice())
	d := net.Dialer{Timeout: 6 * time.Second, LocalAddr: &net.TCPAddr{IP: ip}}
	if proto == "udp4" {
		d.LocalAddr = &net.UDPAddr{IP: ip}
	}
	return d.DialContext(g.ctx, proto, id.Local.String())
}
func (g *gateway) startTCP(r *tcp.ForwarderRequest) {
	select {
	case g.slots <- struct{}{}:
	default:
		r.Complete(true)
		return
	}
	defer func() { <-g.slots }()
	// Delay SYN-ACK until the real LAN connection succeeds.
	remote, err := g.dial("tcp4", r.ID())
	if err != nil {
		r.Complete(true)
		return
	}
	defer remote.Close()
	var q waiter.Queue
	ep, e := r.CreateEndpoint(&q)
	r.Complete(e != nil)
	if e != nil {
		return
	}
	local := gonet.NewTCPConn(&q, ep)
	defer local.Close()
	g.bridge(local, remote, false)
}
func (g *gateway) startUDP(r *udp.ForwarderRequest) bool {
	select {
	case g.slots <- struct{}{}:
	default:
		return false
	}
	id := r.ID()
	var q waiter.Queue
	ep, e := r.CreateEndpoint(&q)
	if e != nil {
		<-g.slots
		return true
	}
	go func() {
		defer func() { <-g.slots }()
		local := gonet.NewUDPConn(&q, ep)
		defer local.Close()
		remote, err := g.dial("udp4", id)
		if err != nil {
			return
		}
		defer remote.Close()
		g.bridge(local, remote, true)
	}()
	return true
}
func (g *gateway) bridge(a, b net.Conn, datagrams bool) {
	var once sync.Once
	stop := func() { once.Do(func() { a.Close(); b.Close() }) }
	defer context.AfterFunc(g.ctx, stop)()
	idle := 30 * time.Minute
	size := 32768
	if datagrams {
		idle = 90 * time.Second
		size = 65535
	}
	pipe := func(dst, src net.Conn) {
		buf := make([]byte, size)
		for {
			src.SetReadDeadline(time.Now().Add(idle))
			n, err := src.Read(buf)
			if n > 0 || (err == nil && datagrams) {
				dst.SetWriteDeadline(time.Now().Add(time.Minute))
				if nw, werr := dst.Write(buf[:n]); werr != nil || nw != n {
					stop()
					return
				}
				dst.SetReadDeadline(time.Now().Add(idle))
			}
			if err != nil {
				if err == io.EOF && !datagrams {
					dst.(interface{ CloseWrite() error }).CloseWrite()
				} else {
					stop()
				}
				return
			}
		}
	}
	done := make(chan struct{})
	go func() { pipe(a, b); close(done) }()
	pipe(b, a)
	<-done
}
func checksum(p []byte) uint16 {
	var sum uint32
	for len(p) >= 2 {
		sum += uint32(binary.BigEndian.Uint16(p))
		p = p[2:]
	}
	if len(p) > 0 {
		sum += uint32(p[0]) << 8
	}
	for sum > 65535 {
		sum = sum&65535 + sum>>16
	}
	return ^uint16(sum)
}
func (g *gateway) inject(p []byte) bool {
	if len(p) < 20 || p[0]>>4 != 4 || int(binary.BigEndian.Uint16(p[2:])) != len(p) || p[8] <= 1 || binary.BigEndian.Uint16(p[6:])&0x3fff != 0 {
		return false
	}
	switch p[9] {
	case 6, 17:
		pkt := stack.NewPacketBuffer(stack.PacketBufferOptions{Payload: buffer.MakeWithData(p)})
		g.link.InjectInbound(ipv4.ProtocolNumber, pkt)
		pkt.DecRef()
	case 1:
		if g.echo == nil || len(p) < 28 || p[0] != 0x45 || p[20] != 8 || p[21] != 0 || checksum(p[:20]) != 0 || checksum(p[20:]) != 0 {
			return false
		}
		select {
		case g.probes <- struct{}{}:
		default:
			return false
		}
		go func() {
			defer func() { <-g.probes }()
			dst := netip.AddrFrom4([4]byte(p[16:20]))
			if !g.echo(g.lan, dst, p[28:], p[8]-1) || g.ctx.Err() != nil {
				return
			}
			copy(p[16:20], p[12:16])
			copy(p[12:16], dst.AsSlice())
			p[8] = 64
			p[10] = 0
			p[11] = 0
			p[20] = 0
			p[22] = 0
			p[23] = 0
			binary.BigEndian.PutUint16(p[10:], checksum(p[:20]))
			binary.BigEndian.PutUint16(p[22:], checksum(p[20:]))
			g.send(p)
		}()
	default:
		return false
	}
	return true
}
func main() {}
