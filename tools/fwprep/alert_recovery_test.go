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
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n"} {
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
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n"} {
		for _, product := range []string{"iPhone OS", "Watch OS"} {
			t.Run(strings.TrimSpace(version)+"/"+product, func(t *testing.T) {
				checkReadOnlyXPC(t, true, version, product)
			})
		}
	}
}

func TestAlertStartupLegacyDeferredOverlay(t *testing.T) {
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n"} {
		t.Run(strings.TrimSpace(version), func(t *testing.T) {
			installer := installerJob()
			installer["Label"] = "outdated"
			checkDeferredOverlay(t, iosCacheDir, version,
				map[string]any{installerJobKey: installer}, "write launchd.plist:")
		})
	}
}
