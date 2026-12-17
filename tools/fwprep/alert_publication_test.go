// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

// A blocked final marker is a real publication failure after cache replacement.
// Preserve the error, independent maintenance and the fwprep-owned native jobs.
func TestAlertStartupMarkerFailureMaintenance(t *testing.T) {
	for _, product := range []string{"iPhone OS", "Watch OS"} {
		t.Run(product, func(t *testing.T) {
			root := t.TempDir()
			writeJobProduct(t, root, product)
			xpc := filepath.Join(root, "System/Library/xpc")
			live := filepath.Join(xpc, "launchd.plist")
			stamp := filepath.Join(xpc, ".launchd.pruned")
			dir := filepath.Join(root, iosCacheDir)
			patchStamp := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
			for _, path := range []string{stamp, dir} {
				if err := os.MkdirAll(path, 0o755); err != nil {
					t.Fatal(err)
				}
			}
			native := "com.apple.remindd"
			if product == "Watch OS" {
				native = "com.apple.Carousel"
			}
			firmware := map[string]any{"native": map[string]any{"Label": native, "RunAtLoad": true}}
			for _, label := range appleServiceLabels {
				firmware[label] = map[string]any{"Label": label, "RunAtLoad": true,
					"KeepAlive": true, "LaunchEvents": map[string]any{"example": true},
					"MachServices": map[string]any{label: true}}
			}
			firmware["lskdd"] = map[string]any{"Label": "com.apple.lskdd", "RunAtLoad": true}
			original := map[string]any{"LaunchDaemons": firmware}
			for _, path := range []string{live, live + ".orig"} {
				if err := writePlist(path, original); err != nil {
					t.Fatal(err)
				}
			}
			backup, err := os.ReadFile(live + ".orig")
			if err != nil {
				t.Fatal(err)
			}
			old, active := codePatches, activePatches
			defer func() { codePatches, activePatches = old, active }()
			codePatches = []codePatch{{addr: 0x10040, expect: []uint32{0x11111111}, words: []uint32{0x22222222}}}
			main := filepath.Join(dir, "dyld_shared_cache_arm64e")
			for attempt := range 2 {
				if err := os.WriteFile(main, patchCacheFile(0x48), 0o644); err != nil {
					t.Fatal(err)
				}
				if err := os.Remove(patchStamp); err != nil && !os.IsNotExist(err) {
					t.Fatal(err)
				}
				if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), ".launchd.pruned") {
					t.Fatalf("lost final marker error: %v", err)
				}
				if info, err := os.Stat(stamp); err != nil || !info.IsDir() {
					t.Fatalf("invalid marker was removed or replaced: %v, %v", info, err)
				}
				if b, err := os.ReadFile(live + ".orig"); err != nil || !bytes.Equal(b, backup) {
					t.Fatalf("marker failure changed original: %v", err)
				}
				jobs := readDict(t, live)["LaunchDaemons"].(map[string]any)
				if jobs["native"].(map[string]any)["RunAtLoad"] != true || jobs["lskdd"] != nil {
					t.Errorf("lost firmware startup or lskdd denial: %#v", jobs)
				}
				for _, label := range appleServiceLabels {
					job, exists := jobs[label].(map[string]any)
					if product == "Watch OS" {
						if exists {
							t.Errorf("enabled phone service on watch: %s", label)
						}
					} else if !exists || job["MachServices"] == nil || job["RunAtLoad"] != nil || job["KeepAlive"] != nil || job["LaunchEvents"] != nil {
						t.Errorf("marker failure lost on-demand Apple service %s: %#v", label, job)
					}
				}
				if b, err := os.ReadFile(main); err != nil || le.Uint32(b[0x1040:]) != 0x22222222 {
					t.Errorf("attempt %d marker failure skipped independent cache maintenance: %v", attempt, err)
				}
				wantVersion := phoneCachePatchVersion
				if product == "Watch OS" {
					wantVersion = watchCachePatchVersion
				}
				if b, err := os.ReadFile(patchStamp); err != nil || string(b) != wantVersion {
					t.Errorf("marker failure skipped independent cache stamp: %q, %v", b, err)
				}
			}
			if err := os.Remove(stamp); err != nil {
				t.Fatal(err)
			}
			if err := jobCmd([]string{"-root", root}); err != nil {
				t.Fatal(err)
			}
			if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
				t.Fatalf("unblocked marker did not complete migration: %q, %v", b, err)
			}
		})
	}
}

// A failed migration cannot ask Java to add jobs. Preserve only its existing
// optional registration, without promoting live jobs to the firmware original.
func TestAlertStartupSapdPublication(t *testing.T) {
	const key = "/System/Library/LaunchDaemons/org.idroid.sapd.plist"
	for _, product := range []string{"iPhone OS", "Watch OS"} {
		for _, state := range []string{"registered", "absent", "other-label"} {
			for _, blocked := range []bool{true, false} {
				name := product + "/" + state + "/healthy"
				if blocked {
					name = product + "/" + state + "/marker-error"
				}
				t.Run(name, func(t *testing.T) {
					root := t.TempDir()
					writeJobProduct(t, root, product)
					xpc := filepath.Join(root, "System/Library/xpc")
					if err := os.MkdirAll(xpc, 0o755); err != nil {
						t.Fatal(err)
					}
					live := filepath.Join(xpc, "launchd.plist")
					stamp := filepath.Join(xpc, ".launchd.pruned")
					firmware := map[string]any{"LaunchDaemons": map[string]any{
						"native": map[string]any{"Label": "com.apple.Carousel"},
					}}
					if err := writePlist(live+".orig", firmware); err != nil {
						t.Fatal(err)
					}
					original, err := os.ReadFile(live + ".orig")
					if err != nil {
						t.Fatal(err)
					}
					jobs := firmware["LaunchDaemons"].(map[string]any)
					job := map[string]any{
						"Label": "org.idroid.sapd",
						"ProgramArguments": []any{"/usr/libexec/sapd-ios", "serve"},
						"EnvironmentVariables": map[string]any{"HOME": "/private/var/tmp/sapd-home", "SAPD_HOME": "/private/var/tmp/sapd-home"},
						"RunAtLoad": true, "KeepAlive": true,
					}
					if state == "other-label" {
						job["Label"] = "org.example.unrelated"
					}
					if state != "absent" {
						jobs[key] = job
					}
					if err := writePlist(live, firmware); err != nil {
						t.Fatal(err)
					}
					if blocked {
						if err := os.Mkdir(stamp, 0o755); err != nil {
							t.Fatal(err)
						}
					}
					check := func() {
						t.Helper()
						current := readDict(t, live)["LaunchDaemons"].(map[string]any)
						want := product == "iPhone OS" && state == "registered"
						if got := current[key]; (want && !reflect.DeepEqual(got, job)) || (!want && got != nil) {
							t.Errorf("sapd registration changed across policy publication: want=%v, got=%#v", want, got)
						}
						if b, err := os.ReadFile(live + ".orig"); err != nil || !bytes.Equal(b, original) {
							t.Fatalf("promoted live sapd to firmware original: %v", err)
						}
					}
					for range 2 {
						err := pruneLaunchdCache(root)
						if blocked != (err != nil) || (blocked && !strings.Contains(err.Error(), ".launchd.pruned")) {
							t.Fatalf("unexpected publication result: %v", err)
						}
						check()
					}
					if blocked {
						if err := os.Remove(stamp); err != nil {
							t.Fatal(err)
						}
						if err := pruneLaunchdCache(root); err != nil {
							t.Fatal(err)
						}
						check()
					}
				})
			}
		}
	}
}
