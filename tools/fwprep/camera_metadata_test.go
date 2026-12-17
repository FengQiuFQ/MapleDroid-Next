// SPDX-License-Identifier: GPL-3.0-or-later
//go:build linux || darwin

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"syscall"
	"testing"

	"github.com/blacktop/go-plist"
	"golang.org/x/sys/unix"
)

func TestPanoramaPreferencePreservesMetadata(t *testing.T) {
	root := t.TempDir()
	const file = "com.apple.act.plist"
	path := filepath.Join(root, "private/var/mobile/Library/Preferences", file)
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		t.Fatal(err)
	}
	if err := writePlist(path, map[string]any{"other": true}); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(path, 0600); err != nil {
		t.Fatal(err)
	}
	attrs := map[string][]byte{
		"user.idroid.owner": {0xf5, 1, 0, 0, 0xf5, 1, 0, 0},
		"user.idroid.mode":  {0, 1},
		"user.idroid.flags": {1, 0, 0, 0},
		"user.custom":       {7, 0, 9},
	}
	for name, value := range attrs {
		if err := unix.Setxattr(path, name, value, 0); err != nil {
			t.Fatal(err)
		}
	}
	before, err := os.Stat(path)
	if err != nil {
		t.Fatal(err)
	}
	if err := seedCameraPreference(root, file, "robustPano.enable", false); err != nil {
		t.Fatal(err)
	}
	after, err := os.Stat(path)
	if err != nil {
		t.Fatal(err)
	}
	if before.Mode() != after.Mode() {
		t.Fatalf("preference mode changed: %v -> %v", before.Mode(), after.Mode())
	}
	oldOwner := before.Sys().(*syscall.Stat_t)
	newOwner := after.Sys().(*syscall.Stat_t)
	if oldOwner.Uid != newOwner.Uid || oldOwner.Gid != newOwner.Gid {
		t.Fatalf("preference owner changed: %d:%d -> %d:%d", oldOwner.Uid, oldOwner.Gid, newOwner.Uid, newOwner.Gid)
	}
	for name, want := range attrs {
		got := make([]byte, 128)
		n, err := unix.Getxattr(path, name, got)
		if err != nil || !bytes.Equal(got[:n], want) {
			t.Fatalf("preference attribute %s changed: %x, error %v", name, got, err)
		}
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	// The other key must survive and the new default must actually be published.
	var prefs map[string]any
	if _, err := plist.Unmarshal(raw, &prefs); err != nil || prefs["other"] != true || prefs["robustPano.enable"] != false {
		t.Fatalf("preference values: %v, error %v", prefs, err)
	}
}

func TestPanoramaPreferencePreservesSymlink(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, "private/var/mobile/Library/Preferences/com.apple.act.plist")
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		t.Fatal(err)
	}
	target := filepath.Join(root, "target.plist")
	if err := writePlist(target, map[string]any{"other": true}); err != nil {
		t.Fatal(err)
	}
	want, err := os.ReadFile(target)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(target, path); err != nil {
		t.Fatal(err)
	}
	if err := seedCameraPreference(root, "com.apple.act.plist", "robustPano.enable", false); err == nil {
		t.Fatal("replaced a symlink without preserving its metadata")
	}
	got, err := os.ReadFile(target)
	if err != nil || !bytes.Equal(got, want) {
		t.Fatalf("symlink target changed: %x, error %v", got, err)
	}
	if got, err := os.Readlink(path); err != nil || got != target {
		t.Fatalf("symlink changed: %s, error %v", got, err)
	}
}
