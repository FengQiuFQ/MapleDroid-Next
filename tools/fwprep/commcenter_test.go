// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"maps"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

// Inspect the guest job's actual phone installation before the isolated
// bootstrap test. Count declarations regardless of label or plist filename.
func TestInstalledCommCenterOwners(t *testing.T) {
	root := os.Getenv("IDROID_TEST_INSTALLED_ROOT")
	if root == "" {
		t.Skip("requires the prepared phone firmware")
	}
	cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
	flags := readDict(t, filepath.Join(root, "private/var/db/com.apple.xpc.launchd/disabled.plist"))
	const cc = "com.apple.CommCenter"
	const ctService = "com.apple.commcenter.coretelephony.xpc"
	const ccService = "com.apple.commcenter.xpc"
	for _, suffix := range []string{".orig", ""} {
		jobs := readDict(t, cache+suffix)["LaunchDaemons"].(map[string]any)
		var ct, legacy, both, wifi int
		for _, raw := range jobs {
			job, _ := raw.(map[string]any)
			services, _ := job["MachServices"].(map[string]any)
			_, hasCT := services[ctService]
			_, hasCC := services[ccService]
			if hasCT {
				ct++
			}
			if hasCC {
				legacy++
			}
			if hasCT && hasCC && job["Label"] == cc {
				both++
			}
			if job["Label"] == "com.apple.wifid" {
				wifi++
			}
		}
		want := 0
		if suffix == ".orig" {
			want = 2 // Mutually exclusive device-tree variants in the pinned phone image.
		}
		t.Logf("launchd.plist%s CT=%d CC=%d shared-label=%d wifid=%d", suffix, ct, legacy, both, wifi)
		if ct != want || legacy != want || both != want || wifi == 0 {
			t.Errorf("unexpected phone service declarations in launchd.plist%s", suffix)
		}
	}
	if flags[cc] != true {
		t.Error("missing CommCenter Data override")
	}
}

// 24B156 has two paths with the same label and overlapping MachServices. This
// exercises fwprep's cache and overrides only, not launchd or a running modem.
func TestJobCommCenterRollback(t *testing.T) {
	const cc = "com.apple.CommCenter"
	const mobile, helper = cc + "MobileHelper", cc + "RootHelper"
	const dir = "/System/Library/LaunchDaemons/"
	const noncell = dir + cc + "-noncellular.plist"
	const ct, xpc = "com.apple.commcenter.coretelephony.xpc", "com.apple.commcenter.xpc"
	services := map[string]any{ct: true, xpc: true}
	original := map[string]any{
		dir + cc + ".plist":     map[string]any{"Label": cc, "_LimitLoadToDeviceTree": "baseband", "MachServices": services},
		noncell:                 map[string]any{"Label": cc, "_LimitLoadFromDeviceTree": "baseband", "MachServices": services},
		dir + mobile + ".plist": map[string]any{"Label": mobile},
		dir + helper + ".plist": map[string]any{"Label": helper},
	}
	// Isolate the first point at which both service declarations disappear.
	t.Run("cache stages", func(t *testing.T) {
		root := t.TempDir()
		cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
		db := filepath.Join(root, "private/var/db/com.apple.xpc.launchd")
		must := func(err error) {
			t.Helper()
			if err != nil {
				t.Fatal(err)
			}
		}
		must(os.MkdirAll(filepath.Dir(cache), 0o755))
		const wifi = dir + "com.apple.wifid.plist"
		firmware := maps.Clone(original)
		firmware[wifi] = map[string]any{"Label": "com.apple.wifid", "RunAtLoad": true}
		must(writePlist(cache, map[string]any{"LaunchDaemons": firmware}))
		jobs := func(path string) map[string]any {
			return readDict(t, path)["LaunchDaemons"].(map[string]any)
		}
		for _, stage := range []string{"install", "upgrade", "current-own-only"} {
			if stage == "upgrade" {
				// The old live cache has just one variant. Rebuild from .orig.
				must(writePlist(filepath.Join(db, "disabled.plist"), map[string]any{cc: false}))
				must(os.WriteFile(filepath.Join(filepath.Dir(cache), ".launchd.pruned"), []byte("older"), 0o644))
				must(writePlist(cache, map[string]any{"LaunchDaemons": map[string]any{noncell: original[noncell]}}))
			} else if stage == "current-own-only" {
				// A current stamp can survive a cache containing only our jobs.
				stamp, err := os.ReadFile(filepath.Join(filepath.Dir(cache), ".launchd.pruned"))
				if err != nil || string(stamp) != launchdPruneVersion {
					t.Fatal("missing current stamp")
				}
				bin := filepath.Join(root, "usr/libexec/idroid-cellular")
				must(os.MkdirAll(filepath.Dir(bin), 0o755))
				must(os.WriteFile(bin, nil, 0o755))
				own := map[string]any{}
				ownJobs(root, own)
				if len(own) != 2 || own[installerJobKey] == nil || own[cellularJobKey] == nil {
					t.Fatal("expected only installer and cellular jobs")
				}
				must(writePlist(cache, map[string]any{"LaunchDaemons": own}))
			}
			before := jobs(cache)
			must(syncLaunchdOverrides(root))
			if readDict(t, filepath.Join(db, "disabled.plist"))[cc] != true ||
				!reflect.DeepEqual(jobs(cache), before) {
				t.Fatalf("%s: expected only a Data override", stage)
			}
			must(pruneLaunchdCache(root))
			live := jobs(cache)
			if !reflect.DeepEqual(jobs(cache+".orig"), firmware) {
				t.Fatalf("%s: lost original firmware declarations", stage)
			}
			if !reflect.DeepEqual(live[wifi], firmware[wifi]) {
				t.Fatalf("%s: did not restore the native Wi-Fi job", stage)
			}
			if stage == "current-own-only" && !reflect.DeepEqual(live[cellularJobKey], before[cellularJobKey]) {
				t.Fatal("recovery changed the on-demand cellular job")
			}
			for path, raw := range live {
				job := raw.(map[string]any)
				m, _ := job["MachServices"].(map[string]any)
				if job["Label"] == cc || m[ct] != nil || m[xpc] != nil {
					t.Fatalf("%s: still in cache after pruning: %s", stage, path)
				}
			}
			must(ensureOwnJobs(root))
			if !reflect.DeepEqual(jobs(cache), live) {
				t.Fatalf("%s: registration changed the already-pruned cache", stage)
			}
		}
	})

	root := t.TempDir()
	cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
	stamp := filepath.Join(filepath.Dir(cache), ".launchd.pruned")
	flags := filepath.Join(root, "private/var/db/com.apple.xpc.launchd/disabled.plist")
	// Block only the final stamp write. Neither the cache nor the overrides
	// should still expose the old selection when the command reports failure.
	for _, path := range []string{stamp, filepath.Dir(flags)} {
		if err := os.MkdirAll(path, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	for path, doc := range map[string]map[string]any{
		cache + ".orig": {"LaunchDaemons": original},
		cache:           {"LaunchDaemons": map[string]any{noncell: original[noncell]}},
		flags:           {"test.keep": true},
	} {
		if err := writePlist(path, doc); err != nil {
			t.Fatal(err)
		}
	}

	check := func(step string) {
		t.Helper()
		err := jobCmd([]string{"-root", root})
		if step == "interrupted" {
			if err == nil || !strings.Contains(err.Error(), ".launchd.pruned") {
				t.Fatalf("expected a stamp error, got %v", err)
			}
		} else if err != nil {
			t.Fatal(err)
		} else if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
			t.Fatalf("%s: stamp %q, err %v", step, b, err)
		}
		if !reflect.DeepEqual(readDict(t, cache+".orig")["LaunchDaemons"], original) {
			t.Fatalf("%s: lost the original mutually exclusive jobs", step)
		}
		jobs := readDict(t, cache)["LaunchDaemons"].(map[string]any)
		for path, raw := range jobs {
			job := raw.(map[string]any)
			m, _ := job["MachServices"].(map[string]any)
			if job["Label"] == cc || job["Label"] == mobile || m[ct] != nil || m[xpc] != nil {
				t.Fatalf("%s: unexpected provider in %s", step, path)
			}
		}
		d := readDict(t, flags)
		key := dir + helper + ".plist"
		if !reflect.DeepEqual(jobs[key], original[key]) || d[helper] != nil {
			t.Fatalf("%s: changed RootHelper", step)
		}
		if d[cc] != true || d[mobile] != true || d["test.keep"] != true {
			t.Fatalf("%s: wrong disabled overrides", step)
		}
	}
	check("interrupted")
	if err := os.Remove(stamp); err != nil {
		t.Fatal(err)
	}
	check("retry")

	// The Data volume may need repair even when System is current.
	if err := writePlist(flags, map[string]any{"test.keep": true}); err != nil {
		t.Fatal(err)
	}
	check("current")
}
