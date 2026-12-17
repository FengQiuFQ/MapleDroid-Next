// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;

public final class SileoActivationTest {
    private SileoActivationTest() { }
    public static void main(String[] args) throws Exception {
        boolean failed = false;
        try {
            if (args.length > 3 && "final".equals(args[3])) {
                if (SileoBootstrap.syncBootPackageJobs(new File(args[0]), new File(args[1]), true))
                    throw new AssertionError("unavailable runtime remained active");
            } else {
                SileoBootstrap.enablePackageJobs(new File(args[0]), new File(args[1]));
                if (args.length < 4 || !"packages-only".equals(args[3]))
                    SileoBootstrap.enableTweakDaemons(new File(args[0]), new File(args[1]));
            }
        } catch (IOException expected) {
            failed = true;
            System.out.println("activation rejected: " + expected.getMessage());
        }
        boolean want = Boolean.parseBoolean(args[2]);
        if (failed != want) throw new AssertionError(want ? "failed activation allowed boot" : "healthy activation failed");
        System.out.println("PASS rootless activation decision");
    }
}
