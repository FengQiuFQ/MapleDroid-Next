// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;

/** Execute the production preflight and a real fwprep child on synthetic roots. */
public final class SileoDisableTest {
    private SileoDisableTest() { }

    public static void main(String[] args) throws Exception {
        boolean rejected = false;
        try {
            SileoBootstrap.disablePackageJobs(new File(args[0]), new File(args[1]));
        } catch (IOException expected) {
            rejected = true;
            System.out.println("cleanup rejected: " + expected.getMessage());
        }
        boolean want = Boolean.parseBoolean(args[2]);
        if (rejected != want)
            throw new AssertionError(want ? "failed cleanup allowed boot" : "ordinary cleanup blocked boot");
        System.out.println("PASS rootless-off decision");
    }
}
