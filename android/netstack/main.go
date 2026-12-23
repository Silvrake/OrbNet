package main

import "C"
import (
	"context"
	"io"
	"net"
	"os"
	"sync"
	"time"
	"unsafe"

	"github.com/noisysockets/netstack/pkg/buffer"
	"github.com/noisysockets/netstack/pkg/tcpip"
	"github.com/noisysockets/netstack/pkg/tcpip/adapters/gonet"
	"github.com/noisysockets/netstack/pkg/tcpip/header"
	"github.com/noisysockets/netstack/pkg/tcpip/link/channel"
	"github.com/noisysockets/netstack/pkg/tcpip/network/ipv4"
	"github.com/noisysockets/netstack/pkg/tcpip/stack"
	"github.com/noisysockets/netstack/pkg/tcpip/transport/icmp"
	"github.com/noisysockets/netstack/pkg/tcpip/transport/tcp"
)

type mesh struct {
	s        *stack.Stack
	link     *channel.Endpoint
	subnet   net.IPNet
	routesMu sync.RWMutex
	shares   []net.IPNet
}

var mu sync.RWMutex
var current *mesh

func create(ip net.IP, prefix, mtu int) *mesh {
	mask := net.CIDRMask(prefix, 32)
	if ip.To4() == nil || prefix < 10 || prefix > 32 || ip.To4()[0] != 100 || ip.To4()[1]&192 != 64 || mtu < 576 || mtu > 65535 {
		return nil
	}
	m := &mesh{subnet: net.IPNet{IP: ip.Mask(mask), Mask: mask}}
	m.s = stack.New(stack.Options{NetworkProtocols: []stack.NetworkProtocolFactory{ipv4.NewProtocol}, TransportProtocols: []stack.TransportProtocolFactory{tcp.NewProtocol, icmp.NewProtocol4}})
	m.link = channel.New(512, uint32(mtu), "")
	addr := tcpip.ProtocolAddress{Protocol: ipv4.ProtocolNumber, AddressWithPrefix: tcpip.AddressWithPrefix{Address: tcpip.AddrFromSlice(ip.To4()), PrefixLen: prefix}}
	if m.s.CreateNIC(1, m.link) != nil || m.s.AddProtocolAddress(1, addr, stack.AddressProperties{}) != nil {
		m.s.Close()
		return nil
	}
	m.s.SetRouteTable([]tcpip.Route{{Destination: header.IPv4EmptySubnet, NIC: 1}})
	return m
}
func (m *mesh) inject(b []byte) {
	p := stack.NewPacketBuffer(stack.PacketBufferOptions{Payload: buffer.MakeWithData(b)})
	defer p.DecRef()
	m.link.InjectInbound(ipv4.ProtocolNumber, p)
}

// Each entry is a network-order IPv4 address followed by its prefix length.
// The core omits unapproved and locally conflicting raw routes.
func (m *mesh) replaceShares(data []byte) {
	var routes []net.IPNet
	for len(data) >= 5 {
		ip, bits := net.IPv4(data[0], data[1], data[2], data[3]).To4(), int(data[4])
		data = data[5:]
		if bits < 1 || bits > 32 {
			continue
		}
		mask := net.CIDRMask(bits, 32)
		block := net.IPNet{IP: ip.Mask(mask), Mask: mask}
		if (bits >= 8 && ip[0] == 10) || (bits >= 12 && ip[0] == 172 && ip[1]&240 == 16) ||
			(bits >= 16 && ip[0] == 192 && ip[1] == 168) || (bits >= 10 && ip[0] == 100 && ip[1]&192 == 64) {
			routes = append(routes, block)
		}
	}
	m.routesMu.Lock()
	m.shares = routes
	m.routesMu.Unlock()
}

func (m *mesh) routed(ip net.IP) bool {
	if ip.To4() == nil {
		return false
	}
	if m.subnet.Contains(ip) {
		return true
	}
	m.routesMu.RLock()
	defer m.routesMu.RUnlock()
	for _, block := range m.shares {
		if block.Contains(ip) {
			return true
		}
	}
	return false
}

//export meshRoutes
func meshRoutes(buf unsafe.Pointer, size C.int) {
	mu.RLock()
	defer mu.RUnlock()
	if current != nil {
		current.replaceShares(C.GoBytes(buf, size))
	}
}

//export meshRouted
func meshRouted(addr *C.char) C.int {
	mu.RLock()
	defer mu.RUnlock()
	if current != nil && current.routed(net.ParseIP(C.GoString(addr))) {
		return 1
	}
	return 0
}

func (m *mesh) dial(ip net.IP, port int) (net.Conn, error) {
	if !m.routed(ip) || port < 1 || port > 65535 {
		return nil, net.InvalidAddrError("outside mesh")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	return gonet.DialContextTCP(ctx, m.s, tcpip.FullAddress{NIC: 1, Addr: tcpip.AddrFromSlice(ip.To4()), Port: uint16(port)}, ipv4.ProtocolNumber)
}

//export meshOpen
func meshOpen(ip *C.char, prefix, mtu C.int) C.int {
	mu.Lock()
	defer mu.Unlock()
	if current != nil {
		return 0
	}
	current = create(net.ParseIP(C.GoString(ip)), int(prefix), int(mtu))
	if current == nil {
		return 0
	}
	return 1
}

//export meshClose
func meshClose() {
	mu.Lock()
	m := current
	current = nil
	mu.Unlock()
	if m != nil {
		m.s.Close()
		m.link.Close()
	}
}

//export meshRead
func meshRead(buf unsafe.Pointer, size C.int) C.int {
	mu.RLock()
	defer mu.RUnlock()
	if current == nil {
		return 0
	}
	p := current.link.Read()
	if p == nil {
		return 0
	}
	defer p.DecRef()
	v := p.ToView()
	defer v.Release()
	if v.Size() > int(size) {
		return 0
	}
	return C.int(copy(unsafe.Slice((*byte)(buf), int(size)), v.AsSlice()))
}

//export meshWrite
func meshWrite(buf unsafe.Pointer, size C.int) {
	mu.RLock()
	defer mu.RUnlock()
	if current != nil {
		current.inject(C.GoBytes(buf, size))
	}
}

//export meshDial
func meshDial(addr *C.char, port, fd C.int) C.int {
	file := os.NewFile(uintptr(fd), "private-stream")
	sock, err := net.FileConn(file)
	file.Close()
	if err != nil {
		return 0
	}
	mu.RLock()
	m := current
	mu.RUnlock()
	if m == nil {
		sock.Close()
		return 0
	}
	c, err := m.dial(net.ParseIP(C.GoString(addr)), int(port))
	if err != nil {
		sock.Close()
		return 0
	}
	go func() { defer sock.Close(); defer c.Close(); io.Copy(sock, c) }()
	go func() { defer c.Close(); defer sock.Close(); io.Copy(c, sock) }()
	return 1
}
func main() {}
