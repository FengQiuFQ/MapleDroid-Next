#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
O=build/guest-cellular
mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall -fblocks \
  guest/cellular/idroid-cellular.c -o "$O/idroid-cellular.new"
codesign -f -s - --entitlements guest/cellular/entitlements.plist "$O/idroid-cellular.new"
mv "$O/idroid-cellular.new" "$O/idroid-cellular"
