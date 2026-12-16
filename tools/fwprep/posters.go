// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
)

// PosterBoard keeps each poster as a directory
// PRBPosterExtensionDataStore/<n>/Extensions/<provider>/configurations/<UUID>, with its role
// in one file and the identifier of the descriptor it was made from in another. It takes
// every StandBy (ambient role) Clock configuration to have the second: PBFAmbientRoleCoordinator
// makes a PRPosterDescriptor from the configuration's path when it finalizes a change, and
// -[PRPosterDescriptor _initWithPath:] asserts on a path without a descriptorIdentifier
// ("descriptors must have descriptorIdentifiers"). PosterBoard then dies each time it starts,
// for as long as iOS runs, and the configuration stays for the next boot.
//
// quarantineBrokenPosters (`fwprep job`, before every boot) moves such a configuration out of
// the store into brokenPostersDir; PosterBoard passes over a poster it no longer finds.
// Nothing is deleted, and only an ambient Clock configuration with no identifier is touched.
const (
	brokenPostersDir  = "private/var/mobile/Library/iDroidBrokenPosters"
	clockPosterID     = "com.apple.ClockPoster.ClockPosterExtension"
	ambientPosterRole = "PRPosterRoleAmbient"
	posterRoleFile    = "com.apple.posterkit.role.identifier"
	posterDescIDFile  = "com.apple.posterkit.provider.descriptor.identifier"
)

func quarantineBrokenPosters(root string) error {
	r, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer r.Close()
	// Globbed inside the root, so that nothing in its own path is read as a pattern.
	found, err := fs.Glob(r.FS(), "private/var/mobile/Library/Application Support/"+
		"PRBPosterExtensionDataStore/*/Extensions/"+clockPosterID+"/configurations/*")
	if err != nil {
		return err
	}
	// One configuration that cannot be read or moved must not leave the ones after it in the
	// store, where PosterBoard would meet them at every boot: go on, and report all failures.
	var failed []error
	for _, rel := range found {
		dir := filepath.FromSlash(rel)
		// An alias into another store is not an identified broken Clock configuration.
		regularPath := true
		for p := dir; p != "."; p = filepath.Dir(p) {
			if info, err := r.Lstat(p); err != nil || !info.IsDir() {
				regularPath = false
				break
			}
		}
		if !regularPath {
			continue
		}
		if info, err := r.Lstat(filepath.Join(dir, posterRoleFile)); err != nil || !info.Mode().IsRegular() {
			continue
		}
		role, err := r.ReadFile(filepath.Join(dir, posterRoleFile))
		if err != nil || strings.TrimSpace(string(role)) != ambientPosterRole {
			continue
		}
		// Only a configuration that is there to be loaded: one with its versions.
		if info, err := r.Lstat(filepath.Join(dir, "versions")); err != nil || !info.IsDir() {
			continue
		}
		id, err := r.Lstat(filepath.Join(dir, posterDescIDFile))
		if err == nil {
			if !id.Mode().IsRegular() {
				failed = append(failed, fmt.Errorf("%s: descriptor identifier is not a regular file", rel))
				continue
			}
			if id.Size() > 0 {
				continue
			}
		}
		if err != nil && !os.IsNotExist(err) {
			failed = append(failed, err)
			continue
		}
		if err := moveAsideBrokenPoster(r, dir); err != nil {
			failed = append(failed, err)
			continue
		}
		fmt.Println("moved aside StandBy poster without a descriptor identifier:", filepath.Base(dir))
	}
	return errors.Join(failed...)
}

// Reserve a backup container exclusively. Its origin.path and untouched configuration/
// make recovery unambiguous even when two stores use the same UUID. Never replace a backup.
func moveAsideBrokenPoster(root *os.Root, dir string) error {
	if err := root.MkdirAll(brokenPostersDir, 0o700); err != nil {
		return err
	}
	base := filepath.Join(brokenPostersDir, filepath.Base(dir))
	dst := base
	for n := 2; ; n++ {
		if err := root.Mkdir(dst, 0o700); err == nil {
			break
		} else if !os.IsExist(err) {
			return err
		}
		dst = fmt.Sprintf("%s.%d", base, n)
	}
	origin := filepath.Join(dst, "origin.path")
	moved := false
	defer func() {
		if !moved {
			// These are only our metadata and an empty reservation, never user contents.
			root.Remove(origin)
			root.Remove(dst)
		}
	}()
	f, err := root.OpenFile(origin, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0o600)
	if err != nil {
		return err
	}
	_, writeErr := f.WriteString(filepath.ToSlash(dir) + "\n")
	if err := errors.Join(writeErr, f.Close()); err != nil {
		return err
	}
	if err := root.Rename(dir, filepath.Join(dst, "configuration")); err != nil {
		return err
	}
	moved = true
	return nil
}
