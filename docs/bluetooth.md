# Guest Bluetooth on Android

The iPhone guest uses its own Settings, CoreBluetooth and `/usr/sbin/bluetoothd`.
Panel settings control access only. A listener is not a peripheral connection.

* Off by default even with a pre-existing Nearby devices grant. In the panel's
  iPhone settings, explicitly opt in on Android 12+ with BLE. Only
  `BLUETOOTH_SCAN` and `BLUETOOTH_CONNECT` are requested, separately from location,
  Wi-Fi and camera. The bridge can operate while iOS runs in the background.
  Scans do not derive location; Android may filter beacons with `neverForLocation`.
* Enable Bluetooth in Android and fully restart the guest. Only a successful
  bind after permission and power checks passes a fresh abstract socket name in
  the host environment. Both ends check peer UID. Rebuild panel and kernel together.
* Stop the bridge to release the listener and session. Detected permission loss
  clears opt-in. Power loss or guest exit ends the session. Enabling again needs
  a full guest restart. Stopping does not hot-remove the boot-time IOKit nodes.
* Uses Android's BLE scanner and GATT client only. No classic inquiry, physical
  controller access, adapter power, explicit pairing or USB.
  Native Settings may filter BLE peripherals. Verify discovery in CoreBluetooth,
  not by the presence of a panel permission row or a Settings list.
* One BLE central GATT client, virtual ATT handles local to the connection, ATT
  MTU up to 185 and sequential long writes to one characteristic up to 512 bytes.
  No advertising, classic data profiles, guest A2DP, AWDL or AirDrop.
  The controller reports LE establishment separately from GATT discovery.
  An unsupported SMP Pairing Request receives Pairing Failed, not a simulated bond.

## Local name in iOS Settings

With the phone bridge opted in and Nearby devices access granted, the panel
passes `-bluetooth-name` to the existing pre-boot `fwprep job`. It fills a
missing `System/System/ComputerName` in SystemConfiguration from the guest's
lockdownd DeviceName, preserving an existing name and all unrelated keys.
Missing guest files are retried at a later boot. No Android adapter name is
copied. The label does not imply advertising or pairing support.

On V2505A, the HCI Read Local Name fallback alone left the label at
`(null)`. Seeding the missing field on the same cec83bc9 build and restarting
showed the guest name. Automatic seeding is covered by fwprep tests.

## Android-connected input

On Android 10+, an external alphabetic keyboard can use the same HID key
mapping as the desktop guest while the phone or tablet panel has focus.
Losing focus or disconnecting the keyboard releases held keys. A mouse uses
the existing click/drag path and forwards wheel events to the guest. This
does not pair a device in iOS, or translate a gamepad into a keyboard.
Test with `python3 tests/android/test_guest_keyboard.py` and then check text,
modifiers, focus changes and scrolling on a real device.

## Headphones

The iOS media stream plays on Android's current media output, independently of
the BLE bridge. On Android 14+, choose **Audio output** from Next quick actions
while playing, or from the bridge dialog. Android displays its own output picker;
availability depends on the system and headset. A saved pairing does not imply
the headset is connected or selected. This is not pairing in iOS Settings.
Keep the headset at a comfortable level before playback. Changing available
outputs no longer copies the previous iOS speaker setting onto a new headset.

## Implementation and checks

Adapted under GPL-3.0-or-later from [tiann/iDroid #1684](https://github.com/tiann/iDroid/pull/1684)
by 李正达 (starfire-lzd), [2aaee3d](https://github.com/tiann/iDroid/commit/2aaee3d41213a0a5bb4239a68b4bc71a82fe14cc),
reviewed through `f6eac311d96d767556428f1a62f72efc5bfea4c1`. The latter's workqueue
test global is not needed without the separate TCP bridge. Consent and socket
lifecycle come from FengQiuFQ's Next series (`b3eb2b4`, `727e0a1`).

Only bluetoothd gets the added VIRT transport and can open the two virtual
endpoints. IOKit models the chip interfaces observed by the upstream author
on iPhone14,7 / 24B156. Protocols: Bluetooth Core Vol 3 Parts A/F and
[Vol 4 Part E](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-60/out/en/host-controller-interface/host-controller-interface-functional-specification.html).
See [permissions](https://developer.android.com/develop/connectivity/bluetooth/bt-permissions)
and [discovery](https://developer.android.com/reference/android/bluetooth/BluetoothAdapter#startDiscovery()).

Offline: run `python3 tests/android/test_bluetooth_link.py` and
`python3 tests/android/test_gatt_link.py`, the AttRead, AttWrite and BluetoothReports
JVM tests and the C++20 compile-time checks in `tests/host/bluetooth_acl_test.cpp`.

Link `tests/host/bluetooth_controller_test.cpp` with `kernel/bluetooth.cpp` for a
standalone arm64 Android socket test with assertions enabled and no radio.
Exercise canceled connects, late results, unsupported pairing and link loss.

On V2505A with d8770621, opting in, the guest switch and discovery worked;
selecting an input peripheral reportedly stalled and the switch cycled. Retest
cancel, disconnect, retry and actual input separately. Check headphone playback
and return to speaker with BLE off and on. Controlled GATT read/write/notification,
revocation and two full boots still need device checks. Do not record peer identifiers.
