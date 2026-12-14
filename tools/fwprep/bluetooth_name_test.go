// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"

	"github.com/blacktop/go-plist"
)

func TestBluetoothComputerName(t *testing.T) {
	root := t.TempDir()
	write := func(rel string, v any) {
		t.Helper()
		p := filepath.Join(root, rel)
		if err := os.MkdirAll(filepath.Dir(p), 0755); err != nil {
			t.Fatal(err)
		}
		raw, err := plist.Marshal(v, plist.BinaryFormat)
		if err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(p, raw, 0600); err != nil {
			t.Fatal(err)
		}
	}
	read := func() []byte {
		t.Helper()
		raw, err := os.ReadFile(filepath.Join(root, scPrefsRelPath))
		if err != nil {
			t.Fatal(err)
		}
		return raw
	}
	sync := func(on bool) {
		t.Helper()
		if err := syncNetworkPreferences(root, true, on); err != nil {
			t.Fatal(err)
		}
	}

	sync(true) // No SystemConfiguration file yet.
	if _, err := os.Stat(filepath.Join(root, scPrefsRelPath)); !os.IsNotExist(err) {
		t.Fatal("unexpected preferences on first boot")
	}
	write(scPrefsRelPath, map[string]any{"System": map[string]any{"Network": "keep"}})
	initial := read()
	sync(true) // No name yet.
	write(lockdownNamePath, map[string]any{"-DeviceName": "客体 📱", "Other": "private"})
	sync(false)
	if !bytes.Equal(initial, read()) {
		t.Fatal("no name or no opt-in must not write preferences")
	}
	sync(true)
	seeded := read()
	var doc map[string]any
	if _, err := plist.Unmarshal(seeded, &doc); err != nil {
		t.Fatal(err)
	}
	system := doc["System"].(map[string]any)
	names := system["System"].(map[string]any)
	if names["ComputerName"] != "客体 📱" || names["ComputerNameEncoding"] != uint64(0x08000100) ||
		system["Network"] != "keep" || bytes.Contains(seeded, []byte("private")) {
		t.Fatal("wrong name, encoding or unrelated data changed")
	}
	sync(true)
	if !bytes.Equal(seeded, read()) {
		t.Fatal("second boot changed preferences")
	}
	names["ComputerName"] = "custom"
	write(scPrefsRelPath, doc)
	existing := read()
	sync(true)
	if !bytes.Equal(existing, read()) {
		t.Fatal("custom name changed")
	}
}

func TestBluetoothNameMissingSystem(t *testing.T) {
	for _, name := range []string{"", "  ", "(null)", "iPhone"} {
		d := map[string]any{}
		changed := seedComputerName(d, name)
		if changed != (name == "iPhone") || (!changed && len(d) != 0) {
			t.Fatal("unexpected SystemConfiguration mutation")
		}
	}
	for _, v := range []any{nil, 1, map[string]any{"System": "bad"}} {
		if seedComputerName(map[string]any{"System": v}, "iPhone") {
			t.Fatal("rewrote malformed SystemConfiguration")
		}
	}
}
