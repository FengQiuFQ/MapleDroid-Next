# SPDX-License-Identifier: GPL-3.0-or-later
"""Test physical keyboard routing without a radio or actual user input."""
from pathlib import Path
import subprocess
import tempfile

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"
STUBS = {
    "InputManager": """package android.hardware.input;
        public class InputManager {
            public interface InputDeviceListener {
                void onInputDeviceAdded(int id);
                void onInputDeviceRemoved(int id);
                void onInputDeviceChanged(int id);
            }
        }""",
    "InputDevice": """package android.view;
        public class InputDevice {
            public static final int SOURCE_KEYBOARD=257, KEYBOARD_TYPE_ALPHABETIC=2;
            public boolean external=true, virtual;
            public int type=2;
            public boolean isVirtual(){return virtual;}
            public boolean isExternal(){return external;}
            public int getKeyboardType(){return type;}
        }""",
    "KeyEvent": """package android.view;
        public class KeyEvent {
            public static final int ACTION_DOWN=0, ACTION_UP=1;
            public InputDevice device=new InputDevice();
            public int id=1,code=29,action,repeat,source=257;
            public InputDevice getDevice(){return device;}
            public int getDeviceId(){return id;}
            public int getAction(){return action;}
            public int getRepeatCount(){return repeat;}
            public int getKeyCode(){return code;}
            public boolean isFromSource(int s){return source==s;}
        }""",
    "Build": """package android.os;
        public class Build { public static class VERSION {public static int SDK_INT=37;} }""",
    "Test": """package dev.idroid.panel;
        import android.view.KeyEvent;
        class PanelLink {
            static final int PAGE_KEYBOARD=7;
            String out="";
            void hidKey(int page,int usage,boolean down){
                if(page!=7)throw new AssertionError();
                out+=(down?"+":"-")+usage;
            }
        }
        public class Test {
            static void check(boolean b){if(!b)throw new AssertionError();}
            public static void main(String[] args){
                GuestKeyboard k=new GuestKeyboard();
                PanelLink p=new PanelLink();
                KeyEvent e=new KeyEvent();
                e.device.virtual=true;check(!k.handle(e,p));e.device.virtual=false;
                e.device.external=false;check(!k.handle(e,p));e.device.external=true;
                e.device.type=1;check(!k.handle(e,p));e.device.type=2;
                e.source=1025;check(!k.handle(e,p));e.source=257;
                e.code=24;check(!k.handle(e,p));
                e.code=59;check(k.handle(e,p));
                e.code=29;check(k.handle(e,p));e.repeat=1;check(k.handle(e,p));
                e.action=1;e.repeat=0;check(k.handle(e,p));
                k.onInputDeviceRemoved(2);check(p.out.equals("+225+4-4"));
                k.onInputDeviceRemoved(1);check(p.out.equals("+225+4-4-225"));
                e.action=0;e.code=30;check(k.handle(e,p));
                k.release();k.release();check(p.out.endsWith("+5-5"));
                e.action=1;check(!k.handle(e,p));
                e.action=0;e.code=113;check(k.handle(e,p)); // Ctrl
                e.code=66;check(k.handle(e,p)); // Return
                e.action=1;e.code=113;check(k.handle(e,p));
                e.code=66;check(k.handle(e,p));
                check(p.out.endsWith("+224+40-224-40"));
                e.action=0;e.code=160;check(k.handle(e,p));
                k.release();check(p.out.endsWith("+40-40"));
                e.device=null;check(!k.handle(e,p));
                System.out.println("Physical keyboard gating, releases and repeat passed");
            }
        }""",
}


def test_keyboard():
    with tempfile.TemporaryDirectory() as tmp:
        for name, body in STUBS.items():
            (Path(tmp) / (name + ".java")).write_text(body, encoding="utf8")
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", tmp,
                        *Path(tmp).glob("*.java"), PANEL / "MacKeyMap.java", PANEL / "GuestKeyboard.java"],
                       check=True)
        subprocess.run(["java", "-cp", tmp, "dev.idroid.panel.Test"], check=True)


if __name__ == "__main__":
    test_keyboard()
