// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

// Publishing the alert policy needs its original. Finishing already supported
// registrations, preference repair and target validation does not publish it.
func TestAlertStartupLegacyOwnOnlyRegistration(t *testing.T) {
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		for _, readOnly := range []bool{false, true} {
			name := strings.TrimSpace(version) + "/writable"
			if readOnly {
				name = strings.TrimSpace(version) + "/read-only"
			}
			t.Run(name, func(t *testing.T) {
				if readOnly && os.Geteuid() == 0 {
					t.Skip("root ignores directory write permissions")
				}
				root := t.TempDir()
				writeJobProduct(t, root, "iPhone OS")
				xpc := filepath.Join(root, "System/Library/xpc")
				prefs := filepath.Join(root, scPrefsRelPath)
				for _, dir := range []string{xpc, filepath.Dir(prefs)} {
					if err := os.MkdirAll(dir, 0o755); err != nil {
						t.Fatal(err)
					}
				}
				live := filepath.Join(xpc, "launchd.plist")
				installer := installerJob()
				installer["Label"] = "outdated"
				if err := writePlist(live, map[string]any{"LaunchDaemons": map[string]any{installerJobKey: installer}}); err != nil {
					t.Fatal(err)
				}
				if err := writePlist(prefs, map[string]any{"CurrentSet": "/Sets/S", "Sets": map[string]any{"S": map[string]any{}}}); err != nil {
					t.Fatal(err)
				}
				stamp := filepath.Join(xpc, ".launchd.pruned")
				for path, data := range map[string][]byte{live + ".orig": []byte("bplist00"), stamp: []byte(version)} {
					if err := os.WriteFile(path, data, 0o644); err != nil {
						t.Fatal(err)
					}
				}
				original, err := os.ReadFile(live)
				if err != nil {
					t.Fatal(err)
				}
				if readOnly {
					if err := os.Chmod(xpc, 0o555); err != nil {
						t.Fatal(err)
					}
					defer os.Chmod(xpc, 0o755)
				}
				for range 2 {
					err := jobCmd([]string{"-root", root})
					if err == nil || !strings.Contains(err.Error(), "unmarshal launchd.plist.orig") || errors.Is(err, os.ErrPermission) != readOnly {
						t.Errorf("lost source or registration error: %v", err)
					}
					jobs := readDict(t, live)["LaunchDaemons"].(map[string]any)
					if !readOnly && !reflect.DeepEqual(jobs[installerJobKey], installerJob()) {
						t.Errorf("old stamp prevented installer registration: %#v", jobs)
					}
					if readOnly {
						if b, err := os.ReadFile(live); err != nil || !bytes.Equal(b, original) {
							t.Fatal("changed read-only launchd cache")
						}
					}
					services, _ := readDict(t, prefs)["NetworkServices"].(map[string]any)
					svc, _ := services[wifiServiceID].(map[string]any)
					iface, _ := svc["Interface"].(map[string]any)
					if iface["DeviceName"] != "en0" {
						t.Errorf("source failure prevented en0 repair: %#v", services)
					}
					for path, want := range map[string]string{stamp: version, live + ".orig": "bplist00"} {
						if b, err := os.ReadFile(path); err != nil || string(b) != want {
							t.Errorf("published policy or promoted live as original: %s: %q, %v", path, b, err)
						}
					}
				}
			})
		}
	}
}

func TestAlertStartupLegacyCacheMaintenance(t *testing.T) {
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		for _, product := range []string{"iPhone OS", "Watch OS"} {
			t.Run(strings.TrimSpace(version)+"/"+product, func(t *testing.T) {
				checkReadOnlyXPC(t, true, version, product)
			})
		}
	}
}

func TestAlertStartupLegacyDeferredOverlay(t *testing.T) {
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		t.Run(strings.TrimSpace(version), func(t *testing.T) {
			installer := installerJob()
			installer["Label"] = "outdated"
			checkDeferredOverlay(t, iosCacheDir, version,
				map[string]any{installerJobKey: installer}, "write launchd.plist:")
		})
	}
}

func TestAlertStartupWatchBackupMustHaveJobs(t *testing.T) {
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		for _, jobs := range []any{nil, map[string]any{}} {
			t.Run(strings.TrimSpace(version)+"/"+map[bool]string{true: "missing", false: "empty"}[jobs == nil], func(t *testing.T) {
				root := t.TempDir()
				writeJobProduct(t, root, "Watch OS")
				xpc := filepath.Join(root, "System/Library/xpc")
				if err := os.MkdirAll(xpc, 0o755); err != nil {
					t.Fatal(err)
				}
				live := filepath.Join(xpc, "launchd.plist")
				if err := writePlist(live, map[string]any{"LaunchDaemons": map[string]any{
					"carousel": map[string]any{"Label": "com.apple.Carousel", "RunAtLoad": true},
				}}); err != nil {
					t.Fatal(err)
				}
				backup := map[string]any{}
				if jobs != nil {
					backup["LaunchDaemons"] = jobs
				}
				if err := writePlist(live+".orig", backup); err != nil {
					t.Fatal(err)
				}
				stamp := filepath.Join(xpc, ".launchd.pruned")
				if err := os.WriteFile(stamp, []byte(version), 0o644); err != nil {
					t.Fatal(err)
				}
				fixed := map[string][]byte{}
				for _, path := range []string{live, live + ".orig", stamp} {
					var err error
					fixed[path], err = os.ReadFile(path)
					if err != nil {
						t.Fatal(err)
					}
				}
				for range 2 {
					if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), "no usable LaunchDaemons") {
						t.Errorf("working watch jobs accepted empty backup: %v", err)
					}
					for path, want := range fixed {
						if b, err := os.ReadFile(path); err != nil || !bytes.Equal(b, want) {
							t.Errorf("watch migration replaced %s: %q, %v", path, b, err)
						}
					}
				}
			})
		}
	}
}

// A failed atomic cache replacement exposes the point immediately before
// publication. Retiring the old stamp there also covers interruption after it:
// an older fwprep then has no current marker with which to trust the new table.
func TestAlertStartupRetiresOldStampBeforeCacheWrite(t *testing.T) {
	root := t.TempDir()
	writeJobProduct(t, root, "iPhone OS")
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	if err := os.MkdirAll(live, 0o755); err != nil {
		t.Fatal(err)
	}
	original := map[string]any{"LaunchDaemons": map[string]any{
		"reminder": map[string]any{"Label": "com.apple.remindd", "RunAtLoad": true},
	}}
	if err := writePlist(live+".orig", original); err != nil {
		t.Fatal(err)
	}
	stamp := filepath.Join(xpc, ".launchd.pruned")
	if err := os.WriteFile(stamp, []byte("p1-2-v24\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := pruneLaunchdCache(root); err == nil || !strings.Contains(err.Error(), "write launchd.plist") {
		t.Fatalf("cache replacement was not interrupted: %v", err)
	}
	if b, err := os.ReadFile(stamp); !os.IsNotExist(err) {
		t.Fatalf("old binary could trust a stale policy marker: %q, %v", b, err)
	}
	if err := os.Remove(live); err != nil {
		t.Fatal(err)
	}
	if err := jobCmd([]string{"-root", root}); err != nil {
		t.Fatal(err)
	}
	if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
		t.Fatalf("policy retry did not complete: %q, %v", b, err)
	}
}
