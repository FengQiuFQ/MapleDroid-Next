#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the unmodified downloader with only its Android surroundings stubbed."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, default=ROOT/'app/src/dev/idroid/panel/FirmwareDownload.java')
args = parser.parse_args()

STUBS = {
    'android/content/Context.java': '''package android.content;
public class Context {
    private final java.io.File home;
    public Context(java.io.File home) { this.home = home; }
    public Context getApplicationContext() { return this; }
    public java.io.File getFilesDir() { return home; }
    public String getString(int id) { return "HTTP 501"; }
}''',
    'android/util/Log.java': '''package android.util;
public class Log {
    public static int i(String t, String m) { return 0; }
    public static int w(String t, String m) { return 0; }
    public static int w(String t, String m, Throwable e) { return 0; }
    public static int e(String t, String m, Throwable e) { return 0; }
}''',
    'dev/idroid/panel/Fixture.java': '''package dev.idroid.panel;
import android.content.Context;
class Device {
    static final Device CURRENT = new Device();
    String ipswUrl;
    long ipswSize = 80L << 20;
    String[] members = {};
    long[] sizes = {};
    static Device current(Context c) { return CURRENT; }
    long downloadTotal() { return 0; }
}
class Kernel { static java.io.File home(Context c) { return c.getFilesDir(); } }
class Setup { static long freeStorage(Context c) { return Long.MAX_VALUE; } }
class FirmwareConnectionChooser { static int get(Context c) { return 1; } }
class R { static class string { static final int firmware_http_501 = 1; } }
''',
}

with tempfile.TemporaryDirectory(prefix='firmware-transfer-') as temp:
    directory = Path(temp)
    files = []
    for name, source in STUBS.items():
        path = directory/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('// SPDX-License-Identifier: GPL-3.0-or-later\n'+source, encoding='utf8')
        files.append(str(path))
    package = ROOT/'app/src/dev/idroid/panel'
    files += [str(args.source), str(package/'FirmwareRange.java'), str(package/'FirmwareChunkLog.java'),
              str(ROOT/'tests/host/FirmwareTransferTest.java')]
    output = directory/'classes'
    output.mkdir()
    subprocess.run(['javac', '--add-modules', 'jdk.httpserver', '-d', str(output), *files], check=True)
    subprocess.run(['java', '--add-modules', 'jdk.httpserver', '-cp', str(output),
                    'dev.idroid.panel.FirmwareTransferTest'], check=True, timeout=90)
