// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"github.com/blacktop/go-plist"
)

// Synthetic jobs only. The AMS lookup is documented in launchd.go; test.*
// endpoints are not claims about the services present on any given firmware.
func TestAccountAndMediaCacheRetry(t *testing.T) {
	for _, tc := range []struct {
		name   string
		bad    map[string]any
		format int
	}{
		{"missing", map[string]any{}, plist.XMLFormat},
		{"wrong-type", map[string]any{"LaunchDaemons": []any{}}, plist.BinaryFormat},
	} {
		t.Run(tc.name, func(t *testing.T) { checkAccountRetry(t, tc.bad, tc.format) })
	}
}

func checkAccountRetry(t *testing.T, bad map[string]any, format int) {
	root := t.TempDir()
	dir := filepath.Join(root, "System/Library/xpc")
	cache := filepath.Join(dir, "launchd.plist")
	if err := os.MkdirAll(dir, 0o755); err != nil {
		t.Fatal(err)
	}
	// A parseable but incomplete first input must not become the source for
	// future prunes. Retry with the corrected input, not a new root.
	if err := writePlist(cache, bad); err != nil {
		t.Fatal(err)
	}
	if err := pruneLaunchdCache(root); err == nil || !strings.Contains(err.Error(), "LaunchDaemons") {
		t.Errorf("expected a LaunchDaemons error, got %v", err)
	}
	for _, path := range []string{cache + ".orig", filepath.Join(dir, ".launchd.pruned")} {
		if _, err := os.Stat(path); !os.IsNotExist(err) {
			t.Errorf("bad input left %s: %v", path, err)
		}
	}

	jobs := map[string]any{}
	for service, label := range map[string]string{
		"test.accounts":              "com.apple.accountsd",
		"test.apple-account":         "com.apple.appleaccountd",
		"test.setup":                 "com.apple.appleidsetupd",
		"test.account-request":       "com.apple.akd",
		"com.apple.xpc.amsaccountsd": "com.apple.amsaccountsd",
		"test.store":                 "com.apple.appstored",
		"test.itunes":                "com.apple.itunesstored",
		"test.storekit":              "com.apple.storekitd",
		"test.music":                 "com.apple.itunescloudd",
		"test.assets":                "com.apple.jetpackassetd",
	} {
		services := map[string]any{service: true}
		if label == "com.apple.amsaccountsd" {
			services["test.media.secondary"] = map[string]any{"ResetAtClose": true}
		}
		jobs["/System/Library/LaunchDaemons/"+service+".plist"] = map[string]any{
			"Label": label, "ProgramArguments": []any{"/fixture/" + label},
			"MachServices": services,
			"RunAtLoad":    true, "KeepAlive": true, "LaunchEvents": map[string]any{},
		}
	}
	fixed, err := plist.Marshal(map[string]any{"LaunchDaemons": jobs}, format)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cache, fixed, 0o644); err != nil {
		t.Fatal(err)
	}
	if err := pruneLaunchdCache(root); err != nil {
		t.Fatal(err)
	}

	// Inspect every owner, not just the expected job: a second claimant is a conflict.
	active, ok := readDict(t, cache)["LaunchDaemons"].(map[string]any)
	if !ok {
		t.Fatal("corrected input lost its entire LaunchDaemons table on retry")
	}
	owners := map[string][]string{}
	for key, raw := range active {
		services, _ := raw.(map[string]any)["MachServices"].(map[string]any)
		for name := range services {
			owners[name] = append(owners[name], key)
		}
	}
	for key, raw := range jobs {
		want := raw.(map[string]any)
		for name := range want["MachServices"].(map[string]any) {
			if got := owners[name]; len(got) != 1 || got[0] != key {
				t.Errorf("%s: owners %v, want only %s", name, got, key)
			}
		}
		for _, eager := range []string{"RunAtLoad", "KeepAlive", "LaunchEvents"} {
			delete(want, eager)
		}
		if !reflect.DeepEqual(active[key], want) {
			t.Errorf("%s: on-demand job = %#v, want %#v", key, active[key], want)
		}
	}
}

// A separate guest deny must neither be erased nor spill over to the other group.
func TestAccountAndMediaIndependentOverrides(t *testing.T) {
	const account = "com.apple.appleaccountd"
	const media = "com.apple.amsaccountsd"
	for _, denied := range []string{"", account, media} {
		db := t.TempDir()
		path := filepath.Join(db, "disabled.plist")
		if denied != "" {
			if err := writePlist(path, map[string]any{denied: true}); err != nil {
				t.Fatal(err)
			}
		}
		if err := disableDaemons(db, false, nil); err != nil {
			t.Fatal(err)
		}
		flags := readDict(t, path)
		for _, label := range []string{account, media} {
			if (flags[label] == true) != (label == denied) {
				t.Errorf("deny %q: %s override = %v", denied, label, flags[label])
			}
		}
	}
}
