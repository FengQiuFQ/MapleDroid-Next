// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
)

func posterFixture(t *testing.T, root, store, name string) string {
	t.Helper()
	rel := filepath.Join("private/var/mobile/Library/Application Support/PRBPosterExtensionDataStore",
		store, "Extensions", clockPosterID, "configurations", name)
	dir := filepath.Join(root, rel)
	if err := os.MkdirAll(filepath.Join(dir, "versions/0"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, posterRoleFile), []byte(ambientPosterRole), 0o644); err != nil {
		t.Fatal(err)
	}
	return rel
}

func TestPosterBackupRestoresExactBytes(t *testing.T) {
	root := t.TempDir()
	rel := posterFixture(t, root, "61", "BROKEN")
	payload := []byte{0, 1, 2, 0xff, '\n'}
	content := filepath.Join("versions", "0", "saved-data")
	if err := os.WriteFile(filepath.Join(root, rel, content), payload, 0o640); err != nil {
		t.Fatal(err)
	}
	// An explicitly empty identifier has the same identified defect as a missing one.
	if err := os.WriteFile(filepath.Join(root, rel, posterDescIDFile), nil, 0o600); err != nil {
		t.Fatal(err)
	}
	if err := quarantineBrokenPosters(root); err != nil {
		t.Fatal(err)
	}
	backup := filepath.Join(root, brokenPostersDir, "BROKEN")
	origin, err := os.ReadFile(filepath.Join(backup, "origin.path"))
	if err != nil || string(origin) != filepath.ToSlash(rel)+"\n" {
		t.Fatalf("lost original store path: %q, %v", origin, err)
	}
	if _, err := os.Lstat(filepath.Join(root, rel)); !os.IsNotExist(err) {
		t.Fatalf("original still present: %v", err)
	}
	if err := os.Rename(filepath.Join(backup, "configuration"), filepath.Join(root, rel)); err != nil {
		t.Fatal(err)
	}
	got, err := os.ReadFile(filepath.Join(root, rel, content))
	if err != nil || !bytes.Equal(got, payload) {
		t.Fatalf("restored bytes = %v, %v", got, err)
	}
	if info, err := os.Stat(filepath.Join(root, rel, content)); err != nil || info.Mode().Perm() != 0o640 {
		t.Fatalf("restored permissions: %v, %v", info, err)
	}
}

func TestPosterUnknownConfigurationIsKept(t *testing.T) {
	for _, kind := range []string{"nonempty", "no-versions", "descriptor-link", "configuration-link", "parent-link"} {
		t.Run(kind, func(t *testing.T) {
			root := t.TempDir()
			rel := posterFixture(t, root, "61", "KEEP")
			dir := filepath.Join(root, rel)
			switch kind {
			case "nonempty":
				if err := os.WriteFile(filepath.Join(dir, posterDescIDFile), []byte(" "), 0o644); err != nil {
					t.Fatal(err)
				}
			case "no-versions":
				if err := os.Rename(filepath.Join(dir, "versions"), filepath.Join(dir, "saved-versions")); err != nil {
					t.Fatal(err)
				}
			case "descriptor-link":
				if err := os.Symlink("missing", filepath.Join(dir, posterDescIDFile)); err != nil {
					t.Fatal(err)
				}
			case "configuration-link", "parent-link":
				aliased := dir
				if kind == "parent-link" {
					aliased = filepath.Dir(dir)
				}
				target := filepath.Join(root, "unrelated")
				if err := os.Rename(aliased, target); err != nil {
					t.Fatal(err)
				}
				if err := os.Symlink(target, aliased); err != nil {
					t.Fatal(err)
				}
			}
			err := quarantineBrokenPosters(root)
			if kind == "descriptor-link" && err == nil {
				t.Fatal("unknown descriptor not reported")
			}
			if kind != "descriptor-link" && err != nil {
				t.Fatal(err)
			}
			if _, err := os.Lstat(dir); err != nil {
				t.Fatalf("unknown configuration moved: %v", err)
			}
			if _, err := os.Stat(filepath.Join(root, brokenPostersDir)); !os.IsNotExist(err) {
				t.Fatalf("unknown configuration reserved a backup: %v", err)
			}
		})
	}
}

func TestPosterFailedMovePreservesSource(t *testing.T) {
	root := t.TempDir()
	rel := posterFixture(t, root, "61", "BROKEN")
	if err := os.WriteFile(filepath.Join(root, brokenPostersDir), []byte("existing-data"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := quarantineBrokenPosters(root); err == nil {
		t.Fatal("unwritable backup path not reported")
	}
	if _, err := os.Stat(filepath.Join(root, rel, posterRoleFile)); err != nil {
		t.Fatal("failed backup lost the original", err)
	}
	if got, err := os.ReadFile(filepath.Join(root, brokenPostersDir)); err != nil || string(got) != "existing-data" {
		t.Fatalf("overwrote existing backup obstacle: %q, %v", got, err)
	}
}

func TestPosterConcurrentBackupsDoNotReplace(t *testing.T) {
	root := t.TempDir()
	r, err := os.OpenRoot(root)
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	const count = 8
	var wg sync.WaitGroup
	failures := make(chan error, count)
	for i := 0; i < count; i++ {
		rel := posterFixture(t, root, fmt.Sprint(i), "SAME")
		wg.Add(1)
		go func() {
			defer wg.Done()
			failures <- moveAsideBrokenPoster(r, rel)
		}()
	}
	wg.Wait()
	close(failures)
	for err := range failures {
		if err != nil {
			t.Fatal(err)
		}
	}
	entries, err := os.ReadDir(filepath.Join(root, brokenPostersDir))
	if err != nil || len(entries) != count {
		t.Fatalf("backups = %d, %v", len(entries), err)
	}
	seen := make(map[string]bool)
	for _, entry := range entries {
		dir := filepath.Join(root, brokenPostersDir, entry.Name())
		b, err := os.ReadFile(filepath.Join(dir, "origin.path"))
		origin := strings.TrimSuffix(string(b), "\n")
		if err != nil || seen[origin] {
			t.Fatalf("lost or duplicate origin: %q, %v", origin, err)
		}
		seen[origin] = true
		if _, err := os.Stat(filepath.Join(dir, "configuration", posterRoleFile)); err != nil {
			t.Fatal("lost configuration", err)
		}
	}
}
