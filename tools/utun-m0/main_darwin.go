package main

import (
	"context"
	"errors"
	"fmt"
	"net"
	"os"
	"os/exec"
	"os/signal"
	"regexp"
	"syscall"
	"time"

	"golang.org/x/sys/unix"
)

func command(path string, args ...string) (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	c := exec.CommandContext(ctx, path, args...)
	c.Env = []string{"LC_ALL=C", "PATH=/usr/bin:/bin:/usr/sbin:/sbin"}
	b, e := c.Output()
	return string(b), e
}
func read() (snapshot, error) {
	s, e := command("/usr/sbin/netstat", "-rn", "-f", "inet")
	if e != nil {
		return snapshot{}, e
	}
	return parse(s)
}
func verify(base snapshot, name string) error {
	s, e := read()
	if e != nil {
		return e
	}
	return s.check(base, name)
}
func run(ctx context.Context) (err error) {
	if os.Geteuid() != 0 {
		return errors.New("administrator required")
	}
	lock, e := os.OpenFile("/var/run/orbnet-m0.lock", os.O_CREATE|os.O_RDWR|unix.O_NOFOLLOW, 0600)
	if e != nil {
		return e
	}
	defer lock.Close()
	if e = unix.Flock(int(lock.Fd()), unix.LOCK_EX|unix.LOCK_NB); e != nil {
		return e
	}
	base, e := read()
	if e != nil {
		return e
	}
	if e = base.check(base, ""); e != nil {
		return e
	}
	fmt.Println("before: IPv4 default captured, test routes absent")
	const control = 2 // SYSPROTO_CONTROL
	fd, e := unix.Socket(unix.AF_SYSTEM, unix.SOCK_DGRAM, control)
	if e != nil {
		return e
	}
	unix.CloseOnExec(fd)
	var name string
	defer func() {
		closeErr := unix.Close(fd)
		deadline := time.Now().Add(5 * time.Second)
		for {
			interfaces, checkErr := net.Interfaces()
			if checkErr == nil {
				for _, i := range interfaces {
					if i.Name == name {
						checkErr = errors.New("utun still present")
					}
				}
			}
			if checkErr == nil {
				checkErr = verify(base, "")
			}
			if checkErr == nil {
				fmt.Println("after: IPv4 default unchanged, test routes absent, named interface absent")
				break
			}
			if time.Now().After(deadline) {
				err = errors.Join(err, fmt.Errorf("rollback: %w", checkErr))
				break
			}
			time.Sleep(200 * time.Millisecond)
		}
		err = errors.Join(err, closeErr)
	}()
	var info unix.CtlInfo
	copy(info.Name[:], "com.apple.net.utun_control")
	if e = unix.IoctlCtlInfo(fd, &info); e != nil {
		return e
	}
	if e = unix.Connect(fd, &unix.SockaddrCtl{ID: info.Id}); e != nil {
		return e
	}
	name, e = unix.GetsockoptString(fd, control, 2) // UTUN_OPT_IFNAME
	if e != nil {
		return e
	}
	if !regexp.MustCompile("^utun[0-9]+$").MatchString(name) {
		return errors.New("invalid utun name")
	}
	fmt.Println("created", name)
	if e = verify(base, ""); e != nil {
		return e
	}
	if ctx.Err() != nil {
		return ctx.Err()
	}
	if _, e = command("/sbin/ifconfig", name, "inet", local, peer, "netmask", "255.255.255.255", "mtu", "1280", "up"); e != nil {
		return fmt.Errorf("ifconfig: %w", e)
	}
	i, e := net.InterfaceByName(name)
	if e != nil {
		return e
	}
	addrs, e := i.Addrs()
	if e != nil {
		return e
	}
	ok := false
	for _, a := range addrs {
		if a.String() == local+"/32" {
			ok = true
		}
	}
	if !ok || i.MTU != 1280 || i.Flags&net.FlagUp == 0 {
		return errors.New("interface configuration mismatch")
	}
	for n := 0; n <= 10; n++ {
		if e = verify(base, name); e != nil {
			return e
		}
		if n == 0 {
			fmt.Println("active:", local+"/32", "peer", peer, "via", name, "MTU 1280, IPv4 default unchanged")
		}
		if n == 10 {
			return nil
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(500 * time.Millisecond):
		}
	}
	return nil
}
func main() {
	if len(os.Args) != 2 || os.Args[1] != "--run" {
		fmt.Println("usage: utun-m0 --run (isolated Mac only)")
		return
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM, syscall.SIGHUP)
	defer stop()
	if e := run(ctx); e != nil {
		fmt.Fprintln(os.Stderr, e)
		os.Exit(1)
	}
}
