// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"reflect"
	"testing"
)

func TestCellularStatusOptIn(t *testing.T) {
	root := t.TempDir()
	write := func(name string) {
		t.Helper()
		path := filepath.Join(root, name)
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, nil, 0o644); err != nil {
			t.Fatal(err)
		}
	}
	write("usr/libexec/idroid-cellular")
	wifi := map[string]any{"Label": "com.apple.wifid", "RunAtLoad": true}
	jobs := map[string]any{"native-wifi": wifi}
	ownJobs(root, jobs)
	if jobs[cellularStatusJobKey] != nil || jobs[cellularJobKey] == nil {
		t.Fatal("ordinary mode changed")
	}
	write(cellularStatusEnabled)
	want := map[string]any{
		"Label":            "dev.idroid.cellular.status",
		"ProgramArguments": []any{"/usr/libexec/idroid-cellular", "--native-ps-status"},
		"UserName":         "mobile",
		"MachServices":     map[string]any{"com.apple.commcenter.xpc": true},
	}
	if !ownJobs(root, jobs) || !reflect.DeepEqual(jobs[cellularStatusJobKey], want) || ownJobs(root, jobs) {
		t.Fatal("opt-in is not on-demand and idempotent")
	}
	if !reflect.DeepEqual(jobs["native-wifi"], wifi) || !hasNativeJobs(jobs) {
		t.Fatal("changed native Wi-Fi service")
	}
	owner := map[string]any{"Label": "native-owner", "MachServices": map[string]any{"com.apple.commcenter.xpc": true}}
	jobs["another-native-path"] = owner
	if !ownJobs(root, jobs) || jobs[cellularStatusJobKey] != nil ||
		!reflect.DeepEqual(jobs["another-native-path"], owner) {
		t.Fatal("stole or changed an existing service owner")
	}
	delete(jobs, "another-native-path")
	if !ownJobs(root, jobs) || !reflect.DeepEqual(jobs[cellularStatusJobKey], want) {
		t.Fatal("did not recover after independent owner removal")
	}
	if err := os.Remove(filepath.Join(root, cellularStatusEnabled)); err != nil {
		t.Fatal(err)
	}
	if !ownJobs(root, jobs) || jobs[cellularStatusJobKey] != nil || jobs[cellularJobKey] == nil {
		t.Fatal("opt-out affected the real-line provider")
	}
	write(cellularStatusEnabled)
	write(filepath.Join(registryDir, identityFile))
	if !ownJobs(root, jobs) || jobs[cellularStatusJobKey] != nil || jobs[cellularJobKey] != nil {
		t.Fatal("enabled phone service for a different guest identity")
	}
	if err := os.Remove(filepath.Join(root, registryDir, identityFile)); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(filepath.Join(root, "usr/libexec/idroid-cellular")); err != nil {
		t.Fatal(err)
	}
	ownJobs(root, jobs)
	if jobs[cellularStatusJobKey] != nil {
		t.Fatal("registered a service without its program")
	}
	own := map[string]any{cellularStatusJobKey: want}
	if hasNativeJobs(own) {
		t.Fatal("project-only cache became a native firmware source")
	}
}

func TestCellularStatusFlags(t *testing.T) {
	root := t.TempDir()
	marker := filepath.Join(root, cellularStatusEnabled)
	if err := jobCmd([]string{"-root", root, "-ct-status", "-no-ct-status"}); err == nil {
		t.Fatal("accepted opposing status options")
	}
	if _, err := os.Lstat(marker); !os.IsNotExist(err) {
		t.Fatal("changed opt-in after invalid options")
	}
	// The unrelated firmware work can fail on this deliberately empty root.
	// The requested opt-in remains an independently reversible preference.
	_ = jobCmd([]string{"-root", root, "-ct-status"})
	if info, err := os.Lstat(marker); err != nil || !info.Mode().IsRegular() {
		t.Fatalf("missing opt-in: %v", err)
	}
	_ = jobCmd([]string{"-root", root, "-no-ct-status"})
	if _, err := os.Lstat(marker); !os.IsNotExist(err) {
		t.Fatal("opt-out did not remove the marker")
	}
}
