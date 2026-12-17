// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"os"
	"path/filepath"
	"slices"
	"testing"
)

// Override ownership is decided before pruning removes the evidence of a user
// choice. Java may later rebuild jobs, but does not edit these overrides.
func TestAppleServiceOverrideOwnership(t *testing.T) {
	for _, kind := range []string{"legacy", "existing", "watch", "missing-live"} {
		t.Run(kind, func(t *testing.T) {
			root := t.TempDir()
			product := "iPhone OS"
			if kind == "watch" {
				product = "Watch OS"
			}
			writeJobProduct(t, root, product)
			xpc := filepath.Join(root, "System/Library/xpc")
			flags := filepath.Join(root, "private/var/db/com.apple.xpc.launchd/disabled.plist")
			for _, dir := range []string{xpc, filepath.Dir(flags)} {
				if err := os.MkdirAll(dir, 0o755); err != nil {
					t.Fatal(err)
				}
			}
			original := map[string]any{"native": map[string]any{"Label": "com.apple.chronod"}}
			live := map[string]any{"native": original["native"]}
			choices := map[string]any{"test.unrelated": true}
			for i, label := range appleServiceLabels {
				if !slices.Contains(launchdReenabledLabels, label) || slices.Contains(disabledLabels(false), label) {
					t.Fatalf("phone policy would undo Java recovery: %s", label)
				}
				if !slices.Contains(disabledLabels(true), label) {
					t.Fatalf("watch policy lost %s", label)
				}
				original[label] = map[string]any{"Label": label, "MachServices": map[string]any{label: true}}
				choices[label] = true
				if kind == "existing" {
					live[label] = original[label]
					choices[label] = i%2 == 0
				}
			}
			if err := writePlist(filepath.Join(xpc, "launchd.plist.orig"), map[string]any{"LaunchDaemons": original}); err != nil {
				t.Fatal(err)
			}
			if kind != "missing-live" {
				if err := writePlist(filepath.Join(xpc, "launchd.plist"), map[string]any{"LaunchDaemons": live}); err != nil {
					t.Fatal(err)
				}
			}
			if err := writePlist(flags, choices); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(filepath.Join(xpc, ".launchd.pruned"), []byte("p1-2-v23\n"), 0o644); err != nil {
				t.Fatal(err)
			}
			err := syncLaunchdOverrides(root)
			if (err != nil) != (kind == "missing-live") {
				t.Fatalf("migration: %v", err)
			}
			got := readDict(t, flags)
			for _, label := range appleServiceLabels {
				want := choices[label]
				if kind == "legacy" {
					want = nil
				}
				if got[label] != want {
					t.Fatalf("%s: got %v, want %v", label, got[label], want)
				}
			}
			if got["test.unrelated"] != true {
				t.Fatal("unrelated choice lost")
			}
		})
	}
}
