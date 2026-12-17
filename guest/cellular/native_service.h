// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#import <Foundation/Foundation.h>
#include "subscription.h"

// Next-owned subscription identities, never SIM or equipment identities. One
// serial owner binds the authenticated source lifetime to native CT objects.
@interface IDroidCTService : NSObject
+ (BOOL)available;
- (void)updateSource:(const struct IDroidSubscription *)source;
- (void)expire;
- (BOOL)listener:(id)listener shouldAcceptNewConnection:(id)connection;
@end

