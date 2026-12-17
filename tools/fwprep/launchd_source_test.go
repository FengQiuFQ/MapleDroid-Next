// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
)

func TestUpgradeLaunchdSource(t *testing.T) {
	native := map[string]any{"LaunchDaemons": map[string]any{"native": map[string]any{"Label": "fixture.native"}}}
	own := map[string]any{"LaunchDaemons": map[string]any{installerJobKey: installerJob()}}
	for _, kind := range []string{"empty-live", "own-live", "bad-original", "missing-original"} {
		t.Run(kind, func(t *testing.T) {
			root := t.TempDir()
			xpc := filepath.Join(root, "System/Library/xpc")
			if err := os.MkdirAll(xpc, 0o755); err != nil {
				t.Fatal(err)
			}
			live := filepath.Join(xpc, "launchd.plist")
			orig := live + ".orig"
			stamp := filepath.Join(xpc, ".launchd.pruned")
			liveDoc := native
			if kind == "empty-live" {
				liveDoc = map[string]any{}
			}
			if kind == "own-live" {
				liveDoc = own
			}
			if err := writePlist(live, liveDoc); err != nil {
				t.Fatal(err)
			}
			version := launchdPruneVersion
			if kind == "bad-original" {
				version = "old"
			}
			if err := os.WriteFile(stamp, []byte(version), 0o644); err != nil {
				t.Fatal(err)
			}
			if kind != "missing-original" {
				doc := native
				if kind == "bad-original" {
					doc = own
				}
				if err := writePlist(orig, doc); err != nil {
					t.Fatal(err)
				}
			}
			before, _ := os.ReadFile(live)
			backup, _ := os.ReadFile(orig)
			err := pruneLaunchdCache(root)
			if kind == "empty-live" || kind == "own-live" {
				if err != nil {
					t.Fatal(err)
				}
				jobs, ok := binaryLaunchdJobs(live)
				if !ok || !hasNativeJobs(jobs) {
					t.Fatal("stamped incomplete cache did not rebuild from original")
				}
			} else {
				if err == nil {
					t.Fatal("invalid upgrade source accepted")
				}
				if got, e := os.ReadFile(live); e != nil || !bytes.Equal(got, before) {
					t.Fatal("live cache changed after source error")
				}
				if got, e := os.ReadFile(stamp); e != nil || string(got) != version {
					t.Fatal("source error changed stamp")
				}
			}
			got, e := os.ReadFile(orig)
			if kind == "missing-original" {
				if !os.IsNotExist(e) {
					t.Fatal("promoted a pruned live cache to original")
				}
			} else if e != nil || !bytes.Equal(got, backup) {
				t.Fatal("original source changed")
			}
		})
	}
}
