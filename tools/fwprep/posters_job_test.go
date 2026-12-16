// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestJobBrokenPosterAfterIndependentFailure(t *testing.T) {
	root := t.TempDir()
	rel := posterFixture(t, root, "61", "BROKEN")
	// No launchd source: the app still boots when fwprep job reports this error.
	if err := jobCmd([]string{"-root", root}); err == nil {
		t.Fatal("missing launchd source did not fail")
	}
	if _, err := os.Stat(filepath.Join(root, rel)); !os.IsNotExist(err) {
		t.Fatalf("independent failure skipped the broken poster: %v", err)
	}
	if _, err := os.Stat(filepath.Join(root, brokenPostersDir, "BROKEN", "configuration", posterRoleFile)); err != nil {
		t.Fatal("broken poster not preserved", err)
	}
}
