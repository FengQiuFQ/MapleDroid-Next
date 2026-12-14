// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"os"
	"strings"

	"github.com/blacktop/go-plist"
)

const lockdownNamePath = "private/var/root/Library/Lockdown/data_ark.plist"

// bluetoothd also reads SystemConfiguration's ComputerName. The guest can
// already have a name in Settings > About while this key is still absent.
// Do not consult the Android adapter or write back to lockdown.
func syncComputerName(root string, prefs map[string]any) bool {
	system, _ := prefs["System"].(map[string]any)
	names, _ := system["System"].(map[string]any)
	if _, exists := names["ComputerName"]; exists {
		return false
	}
	guest, err := os.OpenRoot(root)
	if err != nil {
		return false
	}
	defer guest.Close()
	raw, err := guest.ReadFile(lockdownNamePath)
	if err != nil {
		return false // First boot: retry after lockdownd has initialized.
	}
	var ark map[string]any
	if _, err := plist.Unmarshal(raw, &ark); err != nil {
		return false
	}
	name, _ := ark["-DeviceName"].(string)
	if name == "" {
		name, _ = ark["DeviceName"].(string)
	}
	return seedComputerName(prefs, name)
}

func seedComputerName(prefs map[string]any, name string) bool {
	if strings.TrimSpace(name) == "" || name == "(null)" || strings.ContainsRune(name, 0) {
		return false
	}
	for i := 0; i < 2; i++ {
		v, exists := prefs["System"]
		next, _ := v.(map[string]any)
		if !exists {
			next = map[string]any{}
			prefs["System"] = next
		} else if next == nil {
			return false
		}
		prefs = next
	}
	if _, exists := prefs["ComputerName"]; exists {
		return false
	}
	prefs["ComputerName"] = name
	prefs["ComputerNameEncoding"] = uint64(0x08000100) // kCFStringEncodingUTF8
	return true
}
