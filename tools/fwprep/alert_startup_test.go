// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"

	"github.com/blacktop/go-plist"
)

// Only preserve the firmware's choice, never manufacture an enabled startup flag.
func TestAlertStartupPreservesFirmwareChoice(t *testing.T) {
	for _, label := range []string{"com.apple.remindd", "com.apple.mobiletimerd"} {
		for _, value := range []any{nil, false, true} {
			job := map[string]any{"Label": label, "MachServices": map[string]any{"example": true}}
			if value != nil {
				job["RunAtLoad"] = value
			}
			pruneLaunchdDocFor(map[string]any{"LaunchDaemons": map[string]any{label: job}}, false)
			if job["RunAtLoad"] != value {
				t.Errorf("%s RunAtLoad = %v, firmware chose %v", label, job["RunAtLoad"], value)
			}
		}
	}
}

// A healthy prepared v23, lskdd-only v24 or Apple-services v25 table must migrate too.
// An empty/damaged table would rebuild without a new stamp and miss this regression.
func TestAlertStartupUpgradesHealthyPreparedRoot(t *testing.T) {
	for _, oldStamp := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		t.Run(oldStamp, func(t *testing.T) {
			root := t.TempDir()
			writeJobProduct(t, root, "iPhone OS")
			xpc := filepath.Join(root, "System/Library/xpc")
			db := filepath.Join(root, "private/var/db/com.apple.xpc.launchd")
			for _, dir := range []string{xpc, db} {
				if err := os.MkdirAll(dir, 0o755); err != nil {
					t.Fatal(err)
				}
			}
			original, live := map[string]any{}, map[string]any{installerJobKey: installerJob()}
			labels := []string{"com.apple.remindd", "com.apple.mobiletimerd"}
			for _, label := range labels {
				key := "/System/Library/LaunchDaemons/" + label + ".plist"
				original[key] = map[string]any{"Label": label, "RunAtLoad": true,
					"KeepAlive": true, "LaunchEvents": map[string]any{"example": true},
					"MachServices": map[string]any{label: true}}
				live[key] = map[string]any{"Label": label, "MachServices": map[string]any{label: true}}
			}
			cache := filepath.Join(xpc, "launchd.plist")
			orig := cache + ".orig"
			stamp := filepath.Join(xpc, ".launchd.pruned")
			disabled := filepath.Join(db, "disabled.plist")
			for path, doc := range map[string]any{
				orig:     map[string]any{"LaunchDaemons": original},
				cache:    map[string]any{"LaunchDaemons": live},
				disabled: map[string]any{labels[0]: true, "com.example.user-disabled": true},
			} {
				if err := writePlist(path, doc); err != nil {
					t.Fatal(err)
				}
			}
			if err := os.WriteFile(stamp, []byte(oldStamp), 0o644); err != nil {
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
			backup := read(orig)
			if err := jobCmd([]string{"-root", root}); err != nil {
				t.Fatal(err)
			}
			var doc, overrides map[string]any
			if _, err := plist.Unmarshal(read(cache), &doc); err != nil {
				t.Fatal(err)
			}
			jobs := doc["LaunchDaemons"].(map[string]any)
			for _, label := range labels {
				job := jobs["/System/Library/LaunchDaemons/"+label+".plist"].(map[string]any)
				if job["RunAtLoad"] != true || job["KeepAlive"] != nil || job["LaunchEvents"] != nil || job["MachServices"] == nil {
					t.Errorf("%s not restored from firmware: %#v", label, job)
				}
			}
			if _, err := plist.Unmarshal(read(disabled), &overrides); err != nil {
				t.Fatal(err)
			}
			if overrides[labels[0]] != true || overrides["com.example.user-disabled"] != true {
				t.Errorf("explicit user disables lost: %#v", overrides)
			}
			if !bytes.Equal(read(orig), backup) || string(read(stamp)) != launchdPruneVersion {
				t.Error("source backup or migration stamp incorrect")
			}
			before, err := os.Stat(cache)
			if err != nil {
				t.Fatal(err)
			}
			if err := jobCmd([]string{"-root", root}); err != nil {
				t.Fatal(err)
			}
			after, err := os.Stat(cache)
			if err != nil || !os.SameFile(before, after) || !before.ModTime().Equal(after.ModTime()) {
				t.Error("unchanged second startup rewrote launchd cache")
			}
		})
	}
}
