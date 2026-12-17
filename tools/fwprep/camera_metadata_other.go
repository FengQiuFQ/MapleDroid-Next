// SPDX-License-Identifier: GPL-3.0-or-later
//go:build !linux && !darwin

package main

import (
	"fmt"
	"os"
)

// A host without the metadata copier may seed a new preference. Preserve an
// existing file rather than replacing it with incomplete ownership information.
func writeCameraPreference(path string, data []byte) error {
	if _, err := os.Lstat(path); os.IsNotExist(err) {
		return writeFileAtomic(path, data)
	} else if err != nil {
		return err
	}
	return fmt.Errorf("camera preference metadata preservation is unsupported on this host: %s", path)
}
