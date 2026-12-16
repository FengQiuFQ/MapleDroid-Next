// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestJobBrokenPosterAfterIndependentFailure(t *testing.T) {
	root := t.TempDir()
	rel := posterFixture(t, root, "61", "BROKEN")
	// A malformed launchd source fails independently; the app still boots then.
	source := filepath.Join(root, "System/Library/xpc/launchd.plist")
	if err := os.MkdirAll(filepath.Dir(source), 0o755); err != nil {
		t.Fatal(err)
	}
	const malformed = "not a property list"
	if err := os.WriteFile(source, []byte(malformed), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), "unmarshal launchd.plist:") {
		t.Fatalf("original launchd error not preserved: %v", err)
	}
	if got, err := os.ReadFile(source); err != nil || string(got) != malformed {
		t.Fatalf("independent launchd source changed: %q, %v", got, err)
	}
	if _, err := os.Stat(filepath.Join(root, rel)); !os.IsNotExist(err) {
		t.Fatalf("independent failure skipped the broken poster: %v", err)
	}
	if _, err := os.Stat(filepath.Join(root, brokenPostersDir, "BROKEN", "configuration", posterRoleFile)); err != nil {
		t.Fatal("broken poster not preserved", err)
	}
}
