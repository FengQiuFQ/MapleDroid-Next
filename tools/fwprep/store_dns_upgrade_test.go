// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"github.com/blacktop/go-plist"
)

// GuestFiles can add the bridge on a later boot than the Store job migration.
// Unrelated staging and shared-cache errors must survive, but not freeze service ownership.
func TestStoreDNSUpgrade(t *testing.T) {
	t.Run("staging", func(t *testing.T) {
		checkStoreDNSUpgrade(t, "private/var/staged_system_apps/Broken.app")
	})
	t.Run("shared-cache", func(t *testing.T) {
		// A directory at the cache path makes patchCache fail to open it for writing.
		checkStoreDNSUpgrade(t, "System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e")
	})
}

func checkStoreDNSUpgrade(t *testing.T, failurePath string) {
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	cache := filepath.Join(xpc, "launchd.plist")
	stamp := filepath.Join(xpc, ".launchd.pruned")
	disabled := filepath.Join(root, "private/var/db/com.apple.xpc.launchd/disabled.plist")
	dns := filepath.Join(root, "usr/libexec/idroid-dns")
	data := filepath.Join(root, "private/var/mobile/Containers/Data/Application/Fixture/Documents/keep")
	broken := filepath.Join(root, failurePath)
	for _, dir := range []string{xpc, filepath.Dir(disabled), filepath.Dir(dns), filepath.Dir(data), broken} {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	put := func(path, value string) {
		t.Helper()
		if err := os.WriteFile(path, []byte(value), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	read := func(path string) []byte {
		t.Helper()
		b, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		return b
	}
	doc := func(path string) map[string]any {
		t.Helper()
		var d map[string]any
		if _, err := plist.Unmarshal(read(path), &d); err != nil {
			t.Fatal(err)
		}
		return d
	}

	const service = "com.apple.dnssd.service"
	const control = "com.apple.mDNSResponder.control"
	jobs := map[string]any{mdnsJobKey: map[string]any{
		"Label": "com.apple.mDNSResponder", "MachServices": map[string]any{service: true, control: true},
	}}
	overrides := map[string]any{"test.keep": true}
	store := []string{"com.apple.amsaccountsd", "com.apple.appstored", "com.apple.itunesstored", "com.apple.jetpackassetd"}
	for _, label := range store {
		jobs[label] = map[string]any{"Label": label, "MachServices": map[string]any{label + ".test": true}, "RunAtLoad": true}
		overrides[label] = true
	}
	for path, d := range map[string]map[string]any{
		cache + ".orig": {"LaunchDaemons": jobs},
		cache:           {"LaunchDaemons": map[string]any{}},
		disabled:        overrides,
	} {
		if err := writePlist(path, d); err != nil {
			t.Fatal(err)
		}
	}
	original := read(cache + ".orig")
	put(stamp, "p1-2-v14\n")
	put(data, "existing application data")

	var previous []byte
	for i, step := range []string{"upgrade", "install", "repeat", "remove", "reinstall", "repeat", "missing-owner"} {
		switch step {
		case "missing-owner":
			current := doc(cache)
			entries := current["LaunchDaemons"].(map[string]any)
			delete(entries, dnsJobKey)
			delete(entries[mdnsJobKey].(map[string]any)["MachServices"].(map[string]any), service)
			if err := writePlist(cache, current); err != nil {
				t.Fatal(err)
			}
		case "install", "reinstall":
			put(dns, "fixture")
		case "remove":
			if err := os.Remove(dns); err != nil {
				t.Fatal(err)
			}
		}
		if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), filepath.Base(broken)) {
			t.Fatalf("%s lost the error for %s: %v", step, failurePath, err)
		}
		active := doc(cache)["LaunchDaemons"].(map[string]any)
		flags := doc(disabled)
		for _, label := range store {
			want := map[string]any{"Label": label, "MachServices": map[string]any{label + ".test": true}}
			if _, exists := flags[label]; exists || !reflect.DeepEqual(active[label], want) {
				t.Fatalf("%s changed Store policy for %s", step, label)
			}
		}
		if flags["test.keep"] != true || !bytes.Equal(original, read(cache+".orig")) ||
			string(read(stamp)) != launchdPruneVersion || string(read(data)) != "existing application data" {
			t.Fatalf("%s damaged overrides, backup, stamp or app data", step)
		}
		if step == "repeat" && !bytes.Equal(previous, read(cache)) {
			t.Fatalf("%s changed stable cache", step)
		}
		previous = read(cache)
		m := active[mdnsJobKey].(map[string]any)["MachServices"].(map[string]any)
		b, present := active[dnsJobKey].(map[string]any)
		claims, _ := b["MachServices"].(map[string]any)
		installed := step != "upgrade" && step != "remove"
		t.Logf("%d %s: store=4 data=kept mdns=%v bridge=%v", i, step, m[service] == true, claims[service] == true)
		if m[control] != true || present != installed || (m[service] == true) == installed ||
			(claims[service] == true) != installed || (installed && (b["RunAtLoad"] != true || b["KeepAlive"] != true)) {
			t.Errorf("%s: wrong DNS-SD owner or startup policy", step)
		}
	}
}
