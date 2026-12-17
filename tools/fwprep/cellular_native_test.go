// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"reflect"
	"testing"
)

func TestCellularNativeOptIn(t *testing.T) {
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
	write("usr/libexec/idroid-ctservice")
	wifi := map[string]any{"Label": "com.apple.wifid", "RunAtLoad": true}
	jobs := map[string]any{"native-wifi": wifi}
	ownJobs(root, jobs)
	if jobs[cellularNativeJobKey] != nil || jobs[cellularJobKey] == nil {
		t.Fatal("ordinary mode changed")
	}
	write(cellularNativeEnabled)
	want := map[string]any{
		"Label":            "dev.idroid.cellular.native",
		"ProgramArguments": []any{"/usr/libexec/idroid-ctservice"},
		"UserName":         "mobile",
		"MachServices":     map[string]any{"com.apple.commcenter.coretelephony.xpc": true},
	}
	if !ownJobs(root, jobs) || !reflect.DeepEqual(jobs[cellularNativeJobKey], want) || ownJobs(root, jobs) {
		t.Fatal("opt-in is not on-demand and idempotent")
	}
	if !reflect.DeepEqual(jobs["native-wifi"], wifi) || !hasNativeJobs(jobs) {
		t.Fatal("changed native Wi-Fi service")
	}
	// The separate raw endpoint can coexist, and opting native out must leave it.
	write(cellularStatusEnabled)
	ownJobs(root, jobs)
	if jobs[cellularStatusJobKey] == nil {
		t.Fatal("changed raw receiver opt-in")
	}
	owner := map[string]any{"Label": "native-owner", "MachServices": map[string]any{"com.apple.commcenter.coretelephony.xpc": true}}
	jobs["another-native-path"] = owner
	if !ownJobs(root, jobs) || jobs[cellularNativeJobKey] != nil ||
		!reflect.DeepEqual(jobs["another-native-path"], owner) {
		t.Fatal("stole or changed an existing service owner")
	}
	delete(jobs, "another-native-path")
	if !ownJobs(root, jobs) || !reflect.DeepEqual(jobs[cellularNativeJobKey], want) {
		t.Fatal("did not recover after independent owner removal")
	}
	if err := os.Remove(filepath.Join(root, cellularNativeEnabled)); err != nil {
		t.Fatal(err)
	}
	if !ownJobs(root, jobs) || jobs[cellularNativeJobKey] != nil || jobs[cellularJobKey] == nil || jobs[cellularStatusJobKey] == nil {
		t.Fatal("opt-out affected the real-line provider")
	}
	write(cellularNativeEnabled)
	write(filepath.Join(registryDir, identityFile))
	if !ownJobs(root, jobs) || jobs[cellularNativeJobKey] != nil || jobs[cellularJobKey] != nil {
		t.Fatal("enabled phone service for a different guest identity")
	}
	if err := os.Remove(filepath.Join(root, registryDir, identityFile)); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(filepath.Join(root, "usr/libexec/idroid-ctservice")); err != nil {
		t.Fatal(err)
	}
	ownJobs(root, jobs)
	if jobs[cellularNativeJobKey] != nil {
		t.Fatal("registered a service without its program")
	}
	own := map[string]any{cellularNativeJobKey: want}
	if hasNativeJobs(own) {
		t.Fatal("project-only cache became a native firmware source")
	}
}

func TestCellularNativeFlags(t *testing.T) {
	root := t.TempDir()
	marker := filepath.Join(root, cellularNativeEnabled)
	if err := jobCmd([]string{"-root", root, "-ct-native", "-no-ct-native"}); err == nil {
		t.Fatal("accepted opposing status options")
	}
	if _, err := os.Lstat(marker); !os.IsNotExist(err) {
		t.Fatal("changed opt-in after invalid options")
	}
	// The unrelated firmware work can fail on this deliberately empty root.
	// The requested opt-in remains an independently reversible preference.
	_ = jobCmd([]string{"-root", root, "-ct-native"})
	if info, err := os.Lstat(marker); err != nil || !info.Mode().IsRegular() {
		t.Fatalf("missing opt-in: %v", err)
	}
	_ = jobCmd([]string{"-root", root, "-no-ct-native"})
	if _, err := os.Lstat(marker); !os.IsNotExist(err) {
		t.Fatal("opt-out did not remove the marker")
	}
}

// An unrelated override failure must not leave either opted-out receiver in
// the live binary table. The independent provider and other opt-in survive.
func TestCellularNativeOptOutOnUnrelatedFailure(t *testing.T) {
	for _, flag := range []string{"-no-ct-native", "-no-ct-status"} {
		t.Run(flag, func(t *testing.T) {
			root := t.TempDir()
			writeJobProduct(t, root, "iPhone OS")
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
			for _, name := range []string{"usr/libexec/idroid-cellular", "usr/libexec/idroid-ctservice", cellularNativeEnabled, cellularStatusEnabled} {
				write(name)
			}
			wifi := map[string]any{"Label": "com.apple.wifid", "RunAtLoad": true}
			jobs := map[string]any{"native-wifi": wifi}
			ownJobs(root, jobs)
			if jobs[cellularNativeJobKey] == nil || jobs[cellularStatusJobKey] == nil {
				t.Fatal("missing initial opt-ins")
			}
			cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
			if err := os.MkdirAll(filepath.Dir(cache), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := writePlist(cache, map[string]any{"LaunchDaemons": jobs}); err != nil {
				t.Fatal(err)
			}
			// An actual read error before the normal final ensureOwnJobs call.
			flags := filepath.Join(root, "private/var/db/com.apple.xpc.launchd/disabled.plist")
			if err := os.MkdirAll(flags, 0o755); err != nil {
				t.Fatal(err)
			}
			if err := jobCmd([]string{"-root", root, flag}); err == nil {
				t.Fatal("lost unrelated maintenance error")
			}
			got, ok := binaryLaunchdJobs(cache)
			if !ok {
				t.Fatal("lost live table")
			}
			removed, kept := cellularNativeJobKey, cellularStatusJobKey
			if flag == "-no-ct-status" {
				removed, kept = kept, removed
			}
			if got[removed] != nil {
				t.Fatal("opted-out job survived unrelated failure")
			}
			if got[kept] == nil || got[cellularJobKey] == nil || !reflect.DeepEqual(got["native-wifi"], wifi) {
				t.Fatal("opt-out changed independent receiver, provider or Wi-Fi")
			}
		})
	}
}
