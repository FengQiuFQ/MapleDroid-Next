// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"errors"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
)

// The process limit fails a real temporary-file write after the old marker is
// retired, while leaving the binary live table and independent cache writable.
func TestAlertStartupCacheWriteFailureMaintenance(t *testing.T) {
	if os.Getenv("FWPREP_ALERT_WRITE_FAILURE") != "1" {
		exe, err := os.Executable()
		if err != nil {
			t.Fatal(err)
		}
		cmd := exec.Command(exe, "-test.v", "-test.run=^TestAlertStartupCacheWriteFailureMaintenance$")
		cmd.Env = append(os.Environ(), "FWPREP_ALERT_WRITE_FAILURE=1")
		out, err := cmd.CombinedOutput()
		t.Logf("%s", out)
		if err != nil {
			t.Fatal(err)
		}
		return
	}
	signal.Ignore(syscall.SIGXFSZ)
	for _, version := range []string{"p1-2-v23\n", "p1-2-v24\n", "p1-2-v25\n"} {
		for _, product := range []string{"iPhone OS", "Watch OS"} {
			for _, native := range []bool{true, false} {
				name := strings.TrimSpace(version) + "/" + product + "/own-only"
				if native {
					name = strings.TrimSpace(version) + "/" + product + "/native"
				}
				t.Run(name, func(t *testing.T) { checkAlertCacheWriteFailure(t, version, product, native) })
			}
		}
	}
}

func checkAlertCacheWriteFailure(t *testing.T, version, product string, native bool) {
	root := t.TempDir()
	writeJobProduct(t, root, product)
	xpc := filepath.Join(root, "System/Library/xpc")
	live := filepath.Join(xpc, "launchd.plist")
	stamp := filepath.Join(xpc, ".launchd.pruned")
	dir := filepath.Join(root, iosCacheDir)
	patchStamp := filepath.Join(root, "System/Library/Caches/idroid/cache-patches.version")
	for _, path := range []string{xpc, dir} {
		if err := os.MkdirAll(path, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	nativeJob := map[string]any{"Label": "com.apple.remindd", "RunAtLoad": true}
	if product == "Watch OS" {
		nativeJob["Label"] = "com.apple.Carousel"
	}
	original := map[string]any{"LaunchDaemons": map[string]any{"native": nativeJob}, "padding": strings.Repeat("x", 128<<10)}
	jobs := map[string]any{}
	if native {
		jobs["native"] = map[string]any{"Label": nativeJob["Label"]}
	}
	if product != "Watch OS" {
		ownJobs(root, jobs)
	}
	for path, doc := range map[string]map[string]any{live: {"LaunchDaemons": jobs}, live + ".orig": original} {
		if err := writePlist(path, doc); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(stamp, []byte(version), 0o644); err != nil {
		t.Fatal(err)
	}
	before, err := os.ReadFile(live)
	if err != nil {
		t.Fatal(err)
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
		var limit syscall.Rlimit
		if err := syscall.Getrlimit(syscall.RLIMIT_FSIZE, &limit); err != nil {
			t.Fatal(err)
		}
		bounded := limit
		bounded.Cur = 64 << 10
		if err := syscall.Setrlimit(syscall.RLIMIT_FSIZE, &bounded); err != nil {
			t.Fatal(err)
		}
		jobErr := jobCmd([]string{"-root", root})
		if err := syscall.Setrlimit(syscall.RLIMIT_FSIZE, &limit); err != nil {
			t.Fatal(err)
		}
		if jobErr == nil || !strings.Contains(jobErr.Error(), "write launchd.plist") || !errors.Is(jobErr, syscall.EFBIG) {
			t.Fatalf("attempt %d lost the real atomic-write error: %v", attempt, jobErr)
		}
		if b, err := os.ReadFile(stamp); !os.IsNotExist(err) {
			t.Errorf("retired marker was restored or advanced: %q, %v", b, err)
		}
		for path, want := range map[string][]byte{live: before, live + ".orig": backup} {
			if b, err := os.ReadFile(path); err != nil || !bytes.Equal(b, want) {
				t.Fatalf("failed replacement changed %s: %v", path, err)
			}
		}
		b, err := os.ReadFile(main)
		if err != nil {
			t.Fatal(err)
		}
		if (le.Uint32(b[0x1040:]) == 0x22222222) != native {
			t.Errorf("attempt %d independent cache maintenance native=%t", attempt, native)
		}
		wantVersion := phoneCachePatchVersion
		if product == "Watch OS" {
			wantVersion = watchCachePatchVersion
		}
		if b, err := os.ReadFile(patchStamp); native {
			if err != nil || string(b) != wantVersion {
				t.Errorf("independent cache stamp = %q, %v", b, err)
			}
		} else if !os.IsNotExist(err) {
			t.Errorf("own-only table allowed cache publication: %q, %v", b, err)
		}
		if files, err := filepath.Glob(live + ".tmp-*"); err != nil || len(files) != 0 {
			t.Fatalf("failed replacement left staging files: %v, %v", files, err)
		}
	}
	if err := jobCmd([]string{"-root", root}); err != nil {
		t.Fatal(err)
	}
	if b, err := os.ReadFile(stamp); err != nil || string(b) != launchdPruneVersion {
		t.Fatalf("writable retry did not complete: %q, %v", b, err)
	}
}
