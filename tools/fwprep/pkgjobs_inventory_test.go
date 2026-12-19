// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"

	"github.com/blacktop/go-plist"
)

func TestSyncPackageInventoryFailure(t *testing.T) {
	for _, mode := range []string{"not-directory", "directory-denied", "file-denied"} {
		t.Run(mode, func(t *testing.T) {
			if mode != "not-directory" && os.Geteuid() == 0 {
				t.Skip("permission fixture requires an unprivileged user")
			}
			root := t.TempDir()
			cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
			jobs := filepath.Join(root, "private/var/jb/Library/LaunchDaemons")
			if err := os.MkdirAll(filepath.Dir(cache), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(filepath.Dir(jobs), 0o755); err != nil {
				t.Fatal(err)
			}
			old := map[string]any{"LaunchDaemons": map[string]any{
				"native":                    map[string]any{"Label": "native", "Program": "/native"},
				packageJobKey + "old.plist": map[string]any{"Label": "old", "Program": "/var/jb/old"},
			}}
			raw, err := plist.Marshal(old, plist.BinaryFormat)
			if err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(cache, raw, 0o644); err != nil {
				t.Fatal(err)
			}
			switch mode {
			case "not-directory":
				if err := os.WriteFile(jobs, []byte("not a directory"), 0o644); err != nil {
					t.Fatal(err)
				}
			case "directory-denied":
				if err := os.Mkdir(jobs, 0o000); err != nil {
					t.Fatal(err)
				}
				defer os.Chmod(jobs, 0o755)
			case "file-denied":
				if err := os.Mkdir(jobs, 0o755); err != nil {
					t.Fatal(err)
				}
				if err := os.WriteFile(filepath.Join(jobs, "owned.plist"), []byte("unreadable"), 0o000); err != nil {
					t.Fatal(err)
				}
			}
			if err := syncPackageJobsRequired(root, true, true); err == nil {
				t.Fatal("inventory I/O failure must not acknowledge activation")
			}
			after, err := os.ReadFile(cache)
			if err != nil || !bytes.Equal(after, raw) {
				t.Fatalf("inventory I/O failure altered the cached jobs: %v", err)
			}
		})
	}
}
