# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[2]
def block(source, signature):
    start=source.index(signature); end=source.index("{",start)+1; depth=1
    while depth:
        depth+=(source[end]=="{")-(source[end]=="}"); end+=1
    return source[start:end]

JAVA = 'import java.nio.ByteBuffer;\nimport java.util.concurrent.*;\nimport java.util.concurrent.atomic.*;\npublic class PanelFrames {\n final Object lock=new Object(), drawLock=new Object();\n final CountDownLatch observed=new CountDownLatch(1);\n volatile boolean gpu, painting;\n Bitmap frame=new Bitmap(); long linkFrames; int externalWidth,externalHeight;\n Object externalHolder;\n static class Bitmap {\n  static PanelFrames owner;\n  static Bitmap createBitmap(int w,int h,Config c){throw new AssertionError("unexpected allocation");}\n  enum Config { ARGB_8888 }\n  int getWidth(){return 1;} int getHeight(){return 1;}\n  void copyPixelsFromBuffer(ByteBuffer p){ if(owner.painting) throw new AssertionError("frame mutated before canvas post"); }\n }\n static class DisplayLink {\n  static boolean onScreen(PanelFrames p){p.observed.countDown();return p.gpu;}\n }\n int getWidth(){return 1;} int getHeight(){return 1;}\n void layoutScreen(int w,int h){}\n void draw(){synchronized(drawLock) {}}\n __METHODS__\n static void waitFor(CountDownLatch l) {\n  try {if(!l.await(2,TimeUnit.SECONDS)) throw new AssertionError("fixture deadline");}\n  catch(InterruptedException e){throw new AssertionError(e);}\n }\n public static void main(String[] args) throws Exception {\n  for(boolean takeover:new boolean[]{false,true}) {\n   PanelFrames p=new PanelFrames();Bitmap.owner=p; CountDownLatch entered=new CountDownLatch(1), release=new CountDownLatch(1), touched=new CountDownLatch(1);\n   AtomicReference<Throwable> error=new AtomicReference<>();\n   Thread canvas=new Thread(()->{synchronized(p.drawLock){p.painting=true;entered.countDown();waitFor(release);p.painting=false;}});\n   canvas.start(); waitFor(entered);\n   Thread writer=new Thread(()->{try { boolean copied=p.onFrame(1,1,ByteBuffer.allocate(4));if(copied==takeover)throw new AssertionError("GPU handoff return");}catch(Throwable e){error.set(e);}});\n   writer.start(); waitFor(p.observed);\n   Thread touch=new Thread(()->{synchronized(p.lock){touched.countDown();}}); touch.start();\n   try {waitFor(touched);if(p.linkFrames!=0)throw new AssertionError("queued frame changed early");p.gpu=takeover;}\n   finally {release.countDown();}\n   writer.join(3000);canvas.join(3000);touch.join(3000);\n   if(writer.isAlive()||canvas.isAlive()||touch.isAlive())throw new AssertionError("thread deadline");\n   if(error.get()!=null)throw new AssertionError(error.get());\n   if(p.linkFrames!=1 || (takeover && p.frame!=null))throw new AssertionError("packet counted or restored twice");\n  }\n  System.out.println("fallback frame waits for post; input and late GPU handoff: OK");\n }\n}\n'

class PanelFallbackPublicationTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("javac") and shutil.which("java"), "requires JDK")
    def test_real_on_frame_wait_and_handoff(self):
        source=(ROOT/"app/src/dev/idroid/panel/PanelView.java").read_text()
        methods=block(source,"private boolean skipLinkFrame(")+"\n"+block(source,"public boolean onFrame(")
        with tempfile.TemporaryDirectory() as d:
            p=Path(d); (p/"PanelFrames.java").write_text(JAVA.replace("__METHODS__",methods))
            subprocess.run(["javac","--release","8","-d",d,str(p/"PanelFrames.java")],check=True,timeout=30)
            subprocess.run(["java","-cp",d,"PanelFrames"],check=True,timeout=20)
if __name__=="__main__": unittest.main()
