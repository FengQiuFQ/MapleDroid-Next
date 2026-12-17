// SPDX-License-Identifier: GPL-3.0-or-later
//go:build linux || darwin

package main

import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"syscall"

	"golang.org/x/sys/unix"
)

// The camera is offline while fwprep runs. Publish the optional default only
// if the replacement can retain the existing host and guest metadata.
func writeCameraPreference(path string, data []byte) error {
	st, err := os.Lstat(path)
	if os.IsNotExist(err) {
		return writeFileAtomic(path, data)
	}
	if err != nil {
		return err
	}
	if !st.Mode().IsRegular() {
		return fmt.Errorf("camera preference is not a regular file: %s", path)
	}
	tmp, err := os.CreateTemp(filepath.Dir(path), filepath.Base(path)+".tmp-*")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	defer tmp.Close()
	old := st.Sys().(*syscall.Stat_t)
	made, err := tmp.Stat()
	if err != nil {
		return err
	}
	owner := made.Sys().(*syscall.Stat_t)
	if owner.Uid != old.Uid || owner.Gid != old.Gid {
		if err := tmp.Chown(int(old.Uid), int(old.Gid)); err != nil {
			return err
		}
	}
	if _, err := tmp.Write(data); err != nil {
		return err
	}
	if err := tmp.Chmod(st.Mode()); err != nil {
		return err
	}
	n, err := unix.Listxattr(path, nil)
	if err != nil {
		return err
	}
	names := make([]byte, n)
	n, err = unix.Listxattr(path, names)
	if err != nil {
		return err
	}
	for _, attr := range bytes.Split(names[:n], []byte{0}) {
		if len(attr) == 0 {
			continue
		}
		name := string(attr)
		n, err := unix.Getxattr(path, name, nil)
		if err != nil {
			return err
		}
		value := make([]byte, n)
		n, err = unix.Getxattr(path, name, value)
		if err != nil {
			return err
		}
		// Retain user.idroid.owner/mode/flags and unrelated guest attributes.
		if err := unix.Setxattr(tmp.Name(), name, value[:n], 0); err != nil {
			return err
		}
	}
	if err := tmp.Sync(); err != nil {
		return err
	}
	if err := tmp.Close(); err != nil {
		return err
	}
	current, err := os.Lstat(path)
	if err != nil {
		return err
	}
	if !os.SameFile(st, current) {
		return fmt.Errorf("camera preference changed during preparation: %s", path)
	}
	return os.Rename(tmp.Name(), path)
}
