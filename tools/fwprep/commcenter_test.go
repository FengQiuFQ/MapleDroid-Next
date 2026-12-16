// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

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
