// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/blacktop/go-plist"
)

// A successful no-op registration doesn't prove that XPC accepts staging.
// The separate cache directory is writable.
func TestJobMissingBackupReadOnly(t *testing.T) {
	checkReadOnlyXPC(t, false, launchdPruneVersion, "")
}

func TestJobInvalidBackupReadOnly(t *testing.T) {
	checkReadOnlyXPC(t, true, launchdPruneVersion, "")
}

func TestJobV23InvalidBackupReadOnly(t *testing.T) {
	for _, product := range []string{"iPhone OS", "Watch OS"} {
		t.Run(product, func(t *testing.T) { checkReadOnlyXPC(t, true, "p1-2-v23\n", product) })
	}
}

func checkReadOnlyXPC(t *testing.T, haveBackup bool, version, product string) {
	if os.Geteuid() == 0 {
		t.Skip("root ignores directory write permissions")
	}
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	dir := filepath.Join(root, iosCacheDir)
	stamp := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
	for _, d := range []string{xpc, dir} {
		if err := os.MkdirAll(d, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	jobs := map[string]any{installerJobKey: installerJob()}
	if version == "p1-2-v23\n" || version == "p1-2-v24\n" || version == "p1-2-v25\n" {
		writeJobProduct(t, root, product)
		jobs["lskdd"] = map[string]any{"Label": "com.apple.lskdd"}
	}
	if err := writePlist(live, map[string]any{"LaunchDaemons": jobs}); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(xpc, ".launchd.pruned"), []byte(version), 0o644); err != nil {
		t.Fatal(err)
	}
	wantFiles := 2
	var backup []byte
	if haveBackup {
		if err := writePlist(live+".orig", map[string]any{"LaunchDaemons": map[string]any{}}); err != nil {
			t.Fatal(err)
		}
		if product == "Watch OS" {
			if err := os.WriteFile(live+".orig", []byte("bplist00"), 0o644); err != nil {
				t.Fatal(err)
			}
		}
		var err error
		backup, err = os.ReadFile(live + ".orig")
		if err != nil {
			t.Fatal(err)
		}
		wantFiles++
	}
	main := filepath.Join(dir, "dyld_shared_cache_arm64e")
	b := patchCacheFile(0x48)
	old, active := codePatches, activePatches
	defer func() { codePatches, activePatches = old, active }()
	codePatches = []codePatch{{addr: 0x10040, expect: []uint32{0x11111111}, words: []uint32{0x22222222}}}
	if err := os.WriteFile(main, b, 0o644); err != nil {
		t.Fatal(err)
	}
	legacyMaintenance := version == "p1-2-v23\n" || version == "p1-2-v24\n" || version == "p1-2-v25\n"
	cacheVersion := phoneCachePatchVersion
	if product == "Watch OS" {
		cacheVersion = watchCachePatchVersion
	}
	if err := os.Chmod(xpc, 0o555); err != nil {
		t.Fatal(err)
	}
	defer os.Chmod(xpc, 0o755)
	wantError := "no usable LaunchDaemons"
	if product == "Watch OS" {
		wantError = "unmarshal launchd.plist.orig"
	}
	run := func() {
		t.Helper()
		if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), wantError) {
			t.Fatalf("lost source error: %v", err)
		}
		if got, err := os.ReadFile(filepath.Join(xpc, ".launchd.pruned")); err != nil || string(got) != version {
			t.Fatalf("advanced launchd stamp on source failure: %q, %v", got, err)
		}
		if version == "p1-2-v23\n" && readDict(t, live)["LaunchDaemons"].(map[string]any)["lskdd"] == nil {
			t.Fatal("modified the old live table despite invalid original")
		}
		if haveBackup {
			if got, err := os.ReadFile(live + ".orig"); err != nil || !bytes.Equal(got, backup) {
				t.Fatal("changed invalid original")
			}
		} else if _, err := os.Stat(live + ".orig"); !os.IsNotExist(err) {
			t.Fatal("saved own jobs as the original")
		}
	}
	run()
	if got, err := os.ReadFile(main); err != nil ||
		(!legacyMaintenance && !bytes.Equal(got, b)) ||
		(legacyMaintenance && (len(got) < 0x1044 || le.Uint32(got[0x1040:]) != 0x22222222)) {
		t.Errorf("unexpected shared-cache maintenance with read-only XPC: %v", err)
	}
	if got, err := os.ReadFile(stamp); legacyMaintenance {
		if err != nil || string(got) != cacheVersion {
			t.Fatalf("v23 cache maintenance stamp = %q, %v", got, err)
		}
	} else if _, err := os.Stat(stamp); !os.IsNotExist(err) {
		t.Fatal("updated shared cache despite failed current migration")
	}
	if err := os.Chmod(xpc, 0o755); err != nil {
		t.Fatal(err)
	}
	run()
	if got, err := os.ReadFile(main); err != nil || le.Uint32(got[0x1040:]) != 0x22222222 {
		t.Errorf("did not update shared cache on retry: %v", err)
	}
	if b, err := os.ReadFile(stamp); err != nil || string(b) != cacheVersion {
		t.Fatalf("cache did not resume: %q, %v", b, err)
	}
	if entries, err := os.ReadDir(xpc); err != nil || len(entries) != wantFiles {
		t.Fatalf("unexpected XPC files after retry: %v, %v", entries, err)
	}
}

// Android may still boot an older root after a failed rebuild. Its live
// jobs are not a backup, but preference and overlay checks do not need one.
func TestJobOldStampIndependentMaintenance(t *testing.T) {
	for _, kind := range []string{"empty", "truncated", "unreadable", "no-stamp", "blank-stamp"} {
		t.Run(kind, func(t *testing.T) { checkIndependentMaintenance(t, kind) })
	}
}

func checkIndependentMaintenance(t *testing.T, kind string) {
	if kind == "unreadable" && os.Geteuid() == 0 {
		t.Skip("root ignores file read permissions")
	}
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	stamp := filepath.Join(xpc, ".launchd.pruned")
	prefs := filepath.Join(root, scPrefsRelPath)
	name := filepath.Join(root, lockdownNamePath)
	dir := filepath.Join(root, "private/preboot/Cryptexes/OS", iosCacheDir)
	main := filepath.Join(dir, "dyld_shared_cache_arm64e")
	patches := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
	write := func(path string, b []byte) {
		t.Helper()
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, b, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	read := func(path string) []byte {
		t.Helper()
		b, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		return b
	}
	version := "p1-2-v19\n"
	if kind == "blank-stamp" {
		version = ""
	}
	if kind != "no-stamp" {
		write(stamp, []byte(version))
	}
	write(patches, []byte(phoneCachePatchVersion))
	write(filepath.Join(filepath.Dir(patches), "soft-pacga.version"), []byte(softPacgaVersion))
	for path, doc := range map[string]map[string]any{
		live:           {"LaunchDaemons": map[string]any{"native": map[string]any{"Label": "com.apple.amsaccountsd"}}},
		live + ".orig": {"LaunchDaemons": map[string]any{}},
		name:           {"-DeviceName": "Fixture"},
		prefs:          {"CurrentSet": "/Sets/A", "Sets": map[string]any{"A": map[string]any{}}},
	} {
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := writePlist(path, doc); err != nil {
			t.Fatal(err)
		}
	}
	orig := live + ".orig"
	if kind == "truncated" {
		write(orig, []byte("bplist00"))
	}
	original, backup := read(live), read(orig)
	if kind == "unreadable" {
		if err := os.Chmod(orig, 0); err != nil {
			t.Fatal(err)
		}
		defer os.Chmod(orig, 0o644)
		if _, err := os.ReadFile(orig); !os.IsPermission(err) {
			t.Fatalf("expected an unreadable backup, got %v", err)
		}
	}
	id, err := hex.DecodeString(phoneCacheUUID)
	if err != nil {
		t.Fatal(err)
	}
	write(main, append(make([]byte, 0x58), id...))
	b := patchCacheFile(0x48)
	le.PutUint32(b[0x40+28:], 5)
	sum := sha256.Sum256(b[0x1040:0x1044])
	old := codePatches
	defer func() { codePatches = old }()
	codePatches = []codePatch{{cpuSubcache: ".17", addr: 0x10040, sum: hex.EncodeToString(sum[:]), words: []uint32{0x11110000}}}
	write(main+".17", b)
	if err := saveCPUOverlay(dir); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(dir, cpuFile)); err != nil {
		t.Fatal(err)
	}
	b[0x1040]++
	write(main+".17", b)
	for _, opt := range []bool{false, true} {
		args := []string{"-root", root}
		wantStamp := phoneCachePatchVersion
		var wantName any
		if opt {
			args = append(args, "-bluetooth-name")
			wantName = "Fixture"
			wantStamp = "old"
			write(patches, []byte(wantStamp))
		}
		err := jobCmd(args)
		if err == nil || !strings.Contains(err.Error(), "launchd.plist.orig") ||
			!strings.Contains(err.Error(), "restore the matching firmware") ||
			!strings.Contains(err.Error(), "unexpected CPU patch target") {
			t.Errorf("expected source and target errors, got %v", err)
		}
		if !bytes.Equal(read(live), original) {
			t.Fatal("changed live jobs")
		}
		if kind == "no-stamp" {
			if _, err := os.Stat(stamp); !os.IsNotExist(err) {
				t.Fatal("created launchd stamp")
			}
		} else if string(read(stamp)) != version {
			t.Fatal("changed launchd stamp")
		}
		if kind == "unreadable" {
			if !errors.Is(err, os.ErrPermission) {
				t.Errorf("lost permission error: %v", err)
			}
			if _, err := os.ReadFile(orig); !os.IsPermission(err) {
				t.Fatal("changed backup permissions")
			}
		} else if !bytes.Equal(read(orig), backup) {
			t.Fatal("changed backup")
		}
		if _, err := os.Stat(filepath.Join(dir, cpuFile)); !os.IsNotExist(err) {
			t.Error("stale CPU overlay survived")
		}
		if string(read(patches)) != wantStamp || !bytes.Equal(read(main+".17"), b) {
			t.Fatal("unexpected in-place cache maintenance")
		}
		doc := readDict(t, prefs)
		services, _ := doc["NetworkServices"].(map[string]any)
		svc, _ := services[wifiServiceID].(map[string]any)
		iface, _ := svc["Interface"].(map[string]any)
		system, _ := doc["System"].(map[string]any)
		names, _ := system["System"].(map[string]any)
		if iface["DeviceName"] != "en0" || names["ComputerName"] != wantName {
			t.Errorf("preference repair (opt=%v): en0=%v name=%v", opt, iface["DeviceName"], names["ComputerName"])
		}
	}
	if kind == "unreadable" {
		if err := os.Chmod(orig, 0o644); err != nil || !bytes.Equal(read(orig), backup) {
			t.Fatal("changed unreadable backup")
		}
	}
}

// Data can still be writable when registering the staged installer fails.
// A missing subcache is not evidence of a target-code mismatch.
func TestJobPreferencesAfterRegistrationWriteFailure(t *testing.T) {
	if os.Geteuid() == 0 {
		t.Skip("root ignores directory write permissions")
	}
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	stamp := filepath.Join(xpc, ".launchd.pruned")
	prefs := filepath.Join(root, scPrefsRelPath)
	name := filepath.Join(root, lockdownNamePath)
	dir := filepath.Join(root, "private/preboot/Cryptexes/OS", iosCacheDir)
	keep := filepath.Join(root, "private/var/dirs_cleaner/keep")
	patches := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
	for _, path := range []string{xpc, filepath.Dir(prefs), filepath.Dir(name), dir, filepath.Dir(keep)} {
		if err := os.MkdirAll(path, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	installer := installerJob()
	installer["Label"] = "outdated"
	for path, doc := range map[string]map[string]any{
		live:  {"LaunchDaemons": map[string]any{installerJobKey: installer}},
		name:  {"-DeviceName": "Fixture"},
		prefs: {"CurrentSet": "/Sets/S", "Sets": map[string]any{"S": map[string]any{}}},
	} {
		if err := writePlist(path, doc); err != nil {
			t.Fatal(err)
		}
	}
	id, err := hex.DecodeString(phoneCacheUUID)
	if err != nil {
		t.Fatal(err)
	}
	// The missing subcache would invalidate the overlay if checked.
	fixed := map[string][]byte{
		live + ".orig": []byte("bplist00"),
		stamp:          []byte(launchdPruneVersion),
		keep:           []byte("kept"),
		filepath.Join(dir, "dyld_shared_cache_arm64e"): append(make([]byte, 0x58), id...),
		filepath.Join(dir, cpuFile):                    []byte("overlay"),
	}
	for path, data := range fixed {
		if err := os.WriteFile(path, data, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	fixed[live], err = os.ReadFile(live)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(xpc, 0o555); err != nil {
		t.Fatal(err)
	}
	defer os.Chmod(xpc, 0o755)
	for range 2 {
		err := jobCmd([]string{"-root", root, "-bluetooth-name"})
		if !errors.Is(err, os.ErrPermission) || !strings.Contains(err.Error(), "unmarshal launchd.plist.orig") ||
			!strings.Contains(err.Error(), "write launchd.plist:") {
			t.Fatalf("lost source or registration error: %v", err)
		}
		for path, want := range fixed {
			if got, err := os.ReadFile(path); err != nil || !bytes.Equal(got, want) {
				t.Fatalf("unexpected change to %s: %v", path, err)
			}
		}
		if _, err := os.Stat(patches); !os.IsNotExist(err) {
			t.Fatal("unexpected cache refresh")
		}
		doc := readDict(t, prefs)
		services, _ := doc["NetworkServices"].(map[string]any)
		svc, _ := services[wifiServiceID].(map[string]any)
		iface, _ := svc["Interface"].(map[string]any)
		system, _ := doc["System"].(map[string]any)
		names, _ := system["System"].(map[string]any)
		if iface["DeviceName"] != "en0" || names["ComputerName"] != "Fixture" {
			t.Error("independent preferences not repaired")
		}
	}
}

func TestJobV23ReadOnlyOverrides(t *testing.T) {
	for _, product := range []string{"iPhone OS", "Watch OS"} {
		for _, missing := range []bool{false, true} {
			name := product + "/current-jobs"
			if missing {
				name = product + "/missing-installer"
			}
			t.Run(name, func(t *testing.T) { checkV23ReadOnlyOverrides(t, product, missing) })
		}
	}
}

func checkV23ReadOnlyOverrides(t *testing.T, product string, missingInstaller bool) {
	if os.Geteuid() == 0 {
		t.Skip("root ignores directory write permissions")
	}
	root := t.TempDir()
	writeJobProduct(t, root, product)
	xpc := filepath.Join(root, "System/Library/xpc")
	db := filepath.Join(root, "private/var/db/com.apple.xpc.launchd")
	prefs := filepath.Join(root, scPrefsRelPath)
	stamp := filepath.Join(xpc, ".launchd.pruned")
	cache := filepath.Join(root, iosCacheDir, "dyld_shared_cache_arm64e")
	for _, dir := range []string{xpc, db, filepath.Dir(prefs), filepath.Dir(cache)} {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	for _, file := range []string{"launchd.plist", "launchd.plist.orig"} {
		jobs := map[string]any{
			"lskdd":    map[string]any{"Label": "com.apple.lskdd"},
			"playback": map[string]any{"Label": "com.apple.mediaplaybackd"},
		}
		if file == "launchd.plist" && !missingInstaller {
			jobs[installerJobKey] = installerJob()
		}
		if err := writePlist(filepath.Join(xpc, file), map[string]any{"LaunchDaemons": jobs}); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(stamp, []byte("p1-2-v23\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	// The v23 overrides were complete. Only the new lskdd entry needs a write.
	old := map[string]any{}
	for _, label := range disabledLabels(product == "Watch OS") {
		if label != "com.apple.lskdd" {
			old[label] = true
		}
	}
	data, err := plist.MarshalIndent(old, plist.XMLFormat, "\t")
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(db, "disabled.plist"), data, 0o644); err != nil {
		t.Fatal(err)
	}
	if err := touch(filepath.Join(db, "disabled.migrated")); err != nil {
		t.Fatal(err)
	}
	if err := writePlist(prefs, map[string]any{"CurrentSet": "/Sets/S", "Sets": map[string]any{"S": map[string]any{}}}); err != nil {
		t.Fatal(err)
	}
	saved, active := codePatches, activePatches
	defer func() { codePatches, activePatches = saved, active }()
	codePatches = []codePatch{{addr: 0x10040, expect: []uint32{0x11111111}, words: []uint32{0x22222222}}}
	if err := os.WriteFile(cache, patchCacheFile(0x48), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(db, 0o555); err != nil {
		t.Fatal(err)
	}
	defer os.Chmod(db, 0o755)
	if err := jobCmd([]string{"-root", root}); !errors.Is(err, os.ErrPermission) {
		t.Fatalf("expected override write failure: %v", err)
	}
	if b, err := os.ReadFile(stamp); err != nil || string(b) != "p1-2-v23\n" {
		t.Fatalf("changed stamp: %q, %v", b, err)
	}
	services, _ := readDict(t, prefs)["NetworkServices"].(map[string]any)
	svc, _ := services[wifiServiceID].(map[string]any)
	iface, _ := svc["Interface"].(map[string]any)
	if product == "iPhone OS" && iface["DeviceName"] != "en0" {
		t.Error("override failure prevented independent en0 repair")
	}
	if product == "Watch OS" && len(services) != 0 {
		t.Error("phone network repair applied to watch")
	}
	jobs := readDict(t, filepath.Join(xpc, "launchd.plist"))["LaunchDaemons"].(map[string]any)
	if jobs["lskdd"] == nil || (product == "iPhone OS" && jobs[installerJobKey] == nil) {
		t.Fatal("failed to preserve native jobs and old registration handoff")
	}
	if b, err := os.ReadFile(cache); err != nil || len(b) < 0x1044 || le.Uint32(b[0x1040:]) != 0x22222222 {
		t.Errorf("override failure prevented pending cache work: %v", err)
	}
	if err := os.Chmod(db, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := jobCmd([]string{"-root", root}); err != nil {
		t.Fatal(err)
	}
	if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
		t.Fatalf("upgrade not retried: %q, %v", b, err)
	}
}

// A pending refresh used to validate these targets before registration.
// A failed write must not publish either overlay or advance the cache stamp.
func TestJobPendingOverlayAfterRegistrationWriteFailure(t *testing.T) {
	installer := installerJob()
	installer["Label"] = "outdated"
	checkDeferredOverlay(t, filepath.Join("private/preboot/Cryptexes/OS", iosCacheDir), launchdPruneVersion,
		map[string]any{installerJobKey: installer}, "write launchd.plist:")
}

// Without a cryptex, a deferred refresh must still check the System cache.
// Neither a no-op registration nor an older native table needs a job write.
func TestJobPendingSystemOverlay(t *testing.T) {
	t.Run("read-only", func(t *testing.T) {
		checkDeferredOverlay(t, iosCacheDir, launchdPruneVersion,
			map[string]any{installerJobKey: installerJob()}, "launchd.plist.orig.tmp-")
	})
	t.Run("old-stamp", func(t *testing.T) {
		checkDeferredOverlay(t, iosCacheDir, "old",
			map[string]any{"native": map[string]any{"Label": "com.apple.amsaccountsd"}}, "restore the matching firmware")
	})
}

func checkDeferredOverlay(t *testing.T, cacheDir, launchdVersion string, jobs map[string]any, wantErr string) {
	t.Helper()
	readOnly := launchdVersion == launchdPruneVersion || launchdVersion == "p1-2-v23\n" || launchdVersion == "p1-2-v24\n" || launchdVersion == "p1-2-v25\n"
	if readOnly && os.Geteuid() == 0 {
		t.Skip("root ignores directory write permissions")
	}
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	dir := filepath.Join(root, cacheDir)
	main := filepath.Join(dir, "dyld_shared_cache_arm64e")
	stamp := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
	for _, d := range []string{xpc, dir, filepath.Dir(stamp)} {
		if err := os.MkdirAll(d, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	write := func(path string, data []byte) {
		t.Helper()
		if err := os.WriteFile(path, data, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	if err := writePlist(live, map[string]any{"LaunchDaemons": jobs}); err != nil {
		t.Fatal(err)
	}
	write(live+".orig", []byte("bplist00"))
	write(filepath.Join(xpc, ".launchd.pruned"), []byte(launchdVersion))
	if readOnly {
		if err := os.Chmod(xpc, 0o555); err != nil {
			t.Fatal(err)
		}
		defer os.Chmod(xpc, 0o755)
	}

	id, err := hex.DecodeString(phoneCacheUUID)
	if err != nil {
		t.Fatal(err)
	}
	write(main, append(make([]byte, 0x58), id...))
	b := patchCacheFile(0x48)
	le.PutUint32(b[0x40+28:], 5)
	sum := sha256.Sum256(b[0x1040:0x1044])
	old := codePatches
	defer func() { codePatches = old }()
	codePatches = []codePatch{{cpuSubcache: ".17", addr: 0x10040, sum: hex.EncodeToString(sum[:]), words: []uint32{0x11110000}}}
	b[0x1040]++
	write(main+".17", b)
	overlay := filepath.Join(dir, cpuFile)
	write(overlay, []byte("uuid "+phoneCacheUUID+"\n10040 11110000\nend\n"))
	for _, version := range []string{phoneCachePatchVersion, "old"} {
		write(stamp, []byte(version))
		pending := version != phoneCachePatchVersion
		for range 2 {
			err := jobCmd([]string{"-root", root})
			if err == nil || errors.Is(err, os.ErrPermission) != readOnly || !strings.Contains(err.Error(), "unmarshal launchd.plist.orig") ||
				!strings.Contains(err.Error(), wantErr) || strings.Contains(err.Error(), "unexpected CPU patch target") != pending {
				t.Errorf("pending=%v: unexpected errors: %v", pending, err)
			}
			if _, err := os.Stat(overlay); (pending && !os.IsNotExist(err)) || (!pending && err != nil) {
				t.Errorf("pending=%v: unexpected overlay state: %v", pending, err)
			}
			if _, err := os.Stat(filepath.Join(dir, cpuAppsFile)); !os.IsNotExist(err) {
				t.Fatal("published app overlay while refresh was deferred")
			}
			for path, want := range map[string][]byte{stamp: []byte(version), main + ".17": b} {
				if got, err := os.ReadFile(path); err != nil || !bytes.Equal(got, want) {
					t.Fatalf("unexpected cache update: %s: %v", path, err)
				}
			}
		}
	}
}

// A newly staged DNS binary still needs the legacy handoff if the firmware
// backup cannot be rebuilt. Only our entries change; migration stays pending.
func TestJobV23DNSRegistrationWithInvalidBackup(t *testing.T) {
	root := t.TempDir()
	writeJobProduct(t, root, "iPhone OS")
	xpc := filepath.Join(root, "System/Library/xpc")
	bin := filepath.Join(root, "usr/libexec/idroid-dns")
	if err := os.MkdirAll(xpc, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(filepath.Dir(bin), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(bin, []byte("fixture"), 0o755); err != nil {
		t.Fatal(err)
	}
	const service = "com.apple.dnssd.service"
	live := filepath.Join(xpc, "launchd.plist")
	if err := writePlist(live, map[string]any{"LaunchDaemons": map[string]any{
		"lskdd": map[string]any{"Label": "com.apple.lskdd"},
		mdnsJobKey: map[string]any{
			"Label":        "com.apple.mDNSResponder",
			"MachServices": map[string]any{service: true, "other": true},
		},
	}}); err != nil {
		t.Fatal(err)
	}
	backup := []byte("bplist00")
	if err := os.WriteFile(live+".orig", backup, 0o644); err != nil {
		t.Fatal(err)
	}
	stamp := filepath.Join(xpc, ".launchd.pruned")
	if err := os.WriteFile(stamp, []byte("p1-2-v23\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	for range 2 {
		if err := jobCmd([]string{"-root", root}); err == nil || !strings.Contains(err.Error(), "unmarshal launchd.plist.orig") {
			t.Fatalf("lost migration error: %v", err)
		}
		jobs := readDict(t, live)["LaunchDaemons"].(map[string]any)
		dns, _ := jobs[dnsJobKey].(map[string]any)
		services, _ := dns["MachServices"].(map[string]any)
		mdns := jobs[mdnsJobKey].(map[string]any)["MachServices"].(map[string]any)
		if jobs["lskdd"] == nil || jobs[installerJobKey] == nil ||
			services[service] != true || mdns[service] != nil || mdns["other"] != true {
			t.Fatalf("incorrect legacy registration handoff: %#v", jobs)
		}
		for path, want := range map[string][]byte{live + ".orig": backup, stamp: []byte("p1-2-v23\n")} {
			if got, err := os.ReadFile(path); err != nil || !bytes.Equal(got, want) {
				t.Fatalf("changed migration source or stamp: %s, %v", path, err)
			}
		}
	}
}
