#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
O=build/guest-cellular
mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall -fblocks \
  guest/cellular/idroid-cellular.c guest/cellular/ct_status.c guest/cellular/subscribe.c \
  -o "$O/idroid-cellular.new"
codesign -f -s - --entitlements guest/cellular/entitlements.plist "$O/idroid-cellular.new"
mv "$O/idroid-cellular.new" "$O/idroid-cellular"

# Native subscriber, launched explicitly. It has no sysctl access or Apple entitlements.
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall -fblocks -fobjc-arc \
  -framework Foundation -framework CoreTelephony guest/cellular/subscribe.c \
  guest/cellular/idroid-ctwatch.m -o "$O/idroid-ctwatch.new"
codesign -f -s - --entitlements guest/cellular/consumer.plist "$O/idroid-ctwatch.new"
mv "$O/idroid-ctwatch.new" "$O/idroid-ctwatch"
