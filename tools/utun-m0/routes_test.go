package main

import "testing"

func TestLifecycle(t *testing.T) {
	const table = "Routing tables\nInternet:\nDestination Gateway Flags Netif Expire\ndefault 10.1.1.1 UGScg en0\n127 localhost UCS lo0\n"
	base, e := parse(table)
	if e != nil {
		t.Fatal(e)
	}
	for _, c := range []struct {
		row, name string
		valid     bool
	}{
		{"", "", true},
		{"192.0.2 link#1 UCS en0", "", false},
		{"192/8 link#1 UCS en0", "", false},
		{local + " link#1 UH lo0", "", false},
		{peer + " link#5 UH utun5", "", false},
		{"", "utun5", false},
		{peer + " link#5 UH utun4", "utun5", false},
		{local + " link#1 UH lo0\n" + peer + " link#5 UH utun5", "utun5", true},
		{"default link#3 UG en1", "", false},
		{"192.0.2.128/26 link#1 UCS en0", "", true},
	} {
		s, e := parse(table + c.row)
		if e != nil {
			t.Fatal(e)
		}
		if (s.check(base, c.name) == nil) != c.valid {
			t.Errorf("%+v", c)
		}
	}
	for _, bad := range []string{"", table + "unknown", table + "garbage link#1 UCS en0"} {
		if _, e := parse(bad); e == nil {
			t.Error("accepted malformed snapshot")
		}
	}
}
