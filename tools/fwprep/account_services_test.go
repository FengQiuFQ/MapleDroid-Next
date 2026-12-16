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
		{"empty", map[string]any{"LaunchDaemons": map[string]any{}}, plist.BinaryFormat},
		{"own-only", map[string]any{"LaunchDaemons": map[string]any{installerJobKey: installerJob()}}, plist.BinaryFormat},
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

// Android stages the installer before job and can boot even if job fails.
// A failed native rebuild must not stall independent pre-boot work.
func TestAccountAndMediaDegradedRefresh(t *testing.T) {
	for _, name := range []string{"empty", "own-only", "missing-empty", "missing-own", "cache-error"} {
		t.Run(name, func(t *testing.T) {
			root := t.TempDir()
			xpc := filepath.Join(root, "System/Library/xpc")
			cache := filepath.Join(xpc, "launchd.plist")
			stamp := filepath.Join(xpc, ".launchd.pruned")
			dyld := filepath.Join(root, "System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e")
			patches := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
			for _, d := range []string{xpc, filepath.Dir(dyld)} {
				if err := os.MkdirAll(d, 0o755); err != nil {
					t.Fatal(err)
				}
			}
			if name == "cache-error" {
				if err := os.Mkdir(dyld, 0o755); err != nil {
					t.Fatal(err)
				}
			} else if err := os.WriteFile(dyld, make([]byte, 4096), 0o644); err != nil {
				t.Fatal(err)
			}
			jobs := map[string]any{}
			if name == "own-only" || name == "missing-own" {
				jobs[installerJobKey] = map[string]any{"Label": "dev.idroid.installd"}
			}
			if err := writePlist(cache, map[string]any{"LaunchDaemons": jobs, "keep": true}); err != nil {
				t.Fatal(err)
			}
			original := []byte("truncated")
			if name == "own-only" {
				var err error
				original, err = os.ReadFile(cache)
				if err != nil {
					t.Fatal(err)
				}
			}
			missing := strings.HasPrefix(name, "missing-")
			wantError := "launchd.plist.orig"
			if missing {
				wantError = "launchd.plist has no usable LaunchDaemons"
			} else if err := os.WriteFile(cache+".orig", original, 0o644); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(stamp, []byte(launchdPruneVersion), 0o644); err != nil {
				t.Fatal(err)
			}
			stamped, err := os.Stat(stamp)
			if err != nil {
				t.Fatal(err)
			}
			for range 2 {
				err := jobCmd([]string{"-root", root})
				if err == nil || !strings.Contains(err.Error(), wantError) {
					t.Errorf("lost source error: %v", err)
				}
				doc := readDict(t, cache)
				got := doc["LaunchDaemons"].(map[string]any)
				if !reflect.DeepEqual(got[installerJobKey], installerJob()) || doc["keep"] != true {
					t.Error("installer was not reconciled in the live dictionary")
				}
				if name == "cache-error" {
					if err == nil || !strings.Contains(err.Error(), filepath.Base(dyld)) {
						t.Errorf("lost shared-cache error: %v", err)
					}
				} else if b, err := os.ReadFile(patches); err != nil || string(b) != phoneCachePatchVersion {
					t.Errorf("shared-cache refresh skipped: %v", err)
				}
				b, err := os.ReadFile(cache + ".orig")
				if missing && !os.IsNotExist(err) {
					t.Fatal("saved a degraded table as the original")
				}
				if !missing && (err != nil || !bytes.Equal(b, original)) {
					t.Fatal("replaced damaged original")
				}
				if now, err := os.Stat(stamp); err != nil || !os.SameFile(stamped, now) || !stamped.ModTime().Equal(now.ModTime()) {
					t.Fatal("rewrote launchd stamp")
				}
				if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
					t.Fatal("changed launchd stamp")
				}
			}
		})
	}
}

// Exercise the same directory across upgrades. A current job table is not
// necessarily a complete firmware backup: earlier prunes may have removed jobs.
func TestAccountAndMediaExistingBackup(t *testing.T) {
	const account, media = "com.apple.appleaccountd", "com.apple.amsaccountsd"
	job := func(label, service string) map[string]any {
		return map[string]any{"Label": label, "MachServices": map[string]any{service: true}}
	}
	live := map[string]any{"LaunchDaemons": map[string]any{
		"account": job(account, "test.account"),
	}}
	source := map[string]any{"LaunchDaemons": map[string]any{
		"account": job(account, "test.account"),
		"media":   job(media, "com.apple.xpc.amsaccountsd"),
	}}
	missing := map[string]any{"AppExtensions": map[string]any{}}
	wrong := map[string]any{"LaunchDaemons": []any{}}
	empty := map[string]any{"LaunchDaemons": map[string]any{}}
	// Older fwprep added its own job even after pruning an empty original.
	onlyOwn := map[string]any{"LaunchDaemons": map[string]any{installerJobKey: installerJob()}}
	const old = "p1-2-v19\n"
	for _, tc := range []struct {
		name            string
		stamp           string
		backup, current map[string]any
		repairBackup    bool
	}{
		{"upgrade", old, source, live, false},
		{"missing-original-table", old, missing, live, true},
		{"invalid-original-table", old, wrong, source, true},
		{"empty-original-table", old, empty, source, true},
		{"both-invalid", old, wrong, missing, true},
		{"stamped-both-invalid", launchdPruneVersion, wrong, missing, true},
		{"stamped-malformed-job", launchdPruneVersion, wrong, map[string]any{"LaunchDaemons": map[string]any{"account": false}}, true},
		{"stamped-empty-table", launchdPruneVersion, source, empty, false},
		{"stamped-only-own-job", launchdPruneVersion, source, onlyOwn, false},
		{"stamped-missing-table", launchdPruneVersion, source, missing, false},
		{"stamped-invalid-table", launchdPruneVersion, source, wrong, false},
		{"stamped-healthy-live-table", launchdPruneVersion, wrong, source, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			root := t.TempDir()
			xpc := filepath.Join(root, "System/Library/xpc")
			db := filepath.Join(root, "private/var/db/com.apple.xpc.launchd")
			cache := filepath.Join(xpc, "launchd.plist")
			orig, stamp := cache+".orig", filepath.Join(xpc, ".launchd.pruned")
			flags := filepath.Join(db, "disabled.plist")
			for _, dir := range []string{xpc, db} {
				if err := os.MkdirAll(dir, 0o755); err != nil {
					t.Fatal(err)
				}
			}
			for path, doc := range map[string]any{
				cache: tc.current,
				orig:  tc.backup,
				flags: map[string]any{account: true, "test.keep": true},
			} {
				if err := writePlist(path, doc); err != nil {
					t.Fatal(err)
				}
			}
			if err := os.WriteFile(stamp, []byte(tc.stamp), 0o644); err != nil {
				t.Fatal(err)
			}
			read := func(path string) []byte {
				t.Helper()
				b, err := os.ReadFile(path)
				if err != nil {
					t.Fatal(err)
				}
				return b
			}
			run := func() error { return jobCmd([]string{"-root", root}) }
			if tc.repairBackup {
				wantLive, backup := read(cache), read(orig)
				if tc.name == "stamped-malformed-job" {
					// Expect exactly the input plus the installer, not a rebuilt table.
					want := readDict(t, cache)
					want["LaunchDaemons"].(map[string]any)[installerJobKey] = installerJob()
					var err error
					wantLive, err = plist.Marshal(want, plist.BinaryFormat)
					if err != nil {
						t.Fatal(err)
					}
				}
				for range 2 {
					if err := run(); err == nil || !strings.Contains(err.Error(), "launchd.plist.orig") {
						t.Errorf("expected a backup error, got %v", err)
					}
					if !bytes.Equal(read(cache), wantLive) || !bytes.Equal(read(orig), backup) || string(read(stamp)) != tc.stamp {
						t.Error("unexpected change to live cache, original or stamp")
					}
				}
				if d := readDict(t, flags); d[account] != true || d["test.keep"] != true || d[media] != nil {
					t.Error("bad backup changed independent overrides")
				}
				// Model replacement with a good original, not automatic repair.
				if err := writePlist(orig, source); err != nil {
					t.Fatal(err)
				}
			}
			backup := read(orig)
			for i := 0; i < 2; i++ {
				if err := run(); err != nil {
					t.Fatal(err)
				}
				got := readDict(t, cache)["LaunchDaemons"].(map[string]any)
				for key, want := range source["LaunchDaemons"].(map[string]any) {
					if !reflect.DeepEqual(got[key], want) {
						t.Fatalf("run %d: wrong provider for %s: %#v", i, key, got[key])
					}
				}
				d := readDict(t, flags)
				if d[account] != true || d["test.keep"] != true || d[media] != nil ||
					!bytes.Equal(backup, read(orig)) || string(read(stamp)) != launchdPruneVersion {
					t.Fatalf("run %d: changed overrides, backup or policy version", i)
				}
			}
		})
	}
}
