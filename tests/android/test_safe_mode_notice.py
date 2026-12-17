# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions JVM lifecycle replay of the real SafeModeNotice, with compiling old source."""
import argparse
import os
from pathlib import Path
import subprocess

STUBS = {
 'android.Manifest': 'public final class Manifest {public static class permission {public static final String POST_NOTIFICATIONS="post";}}',
 'android.R': 'public final class R {public static class string {public static final int ok=1;}}',
 'android.os.Build': 'public final class Build {public static class VERSION {public static int SDK_INT=33;}}',
 'android.content.pm.PackageManager': 'public final class PackageManager {public static final int PERMISSION_GRANTED=0;}',
 'android.util.Log': 'public final class Log {public static int w(String t,String m,Throwable e){return 0;}}',
 'android.content.Context': '''public class Context {
   public boolean permitted;
   public android.app.NotificationManager notifications=new android.app.NotificationManager();
   public Context getApplicationContext(){return this;}
   public <T> T getSystemService(Class<T> cls){return cls.cast(notifications);}
   public int checkSelfPermission(String p){return permitted?0:-1;}
   public String getString(int id,Object... args){return "notice-"+id+java.util.Arrays.toString(args);}
 }''',
 'android.content.Intent': '''public class Intent {
   public static final int FLAG_ACTIVITY_CLEAR_TOP=1,FLAG_ACTIVITY_SINGLE_TOP=2;
   public Intent(Context c,Class<?> cls){} public Intent addFlags(int f){return this;}
 }''',
 'android.app.Activity': '''public class Activity extends android.content.Context {
   public boolean finishing,destroyed,failShow;
   public int shown;
   public java.util.ArrayDeque<Runnable> tasks=new java.util.ArrayDeque<>();
   public boolean isFinishing(){return finishing;} public boolean isDestroyed(){return destroyed;}
   public void runOnUiThread(Runnable r){tasks.add(r);}
   public void one(){tasks.remove().run();}
   public void drain(){while(!tasks.isEmpty())one();}
 }''',
 'android.app.AlertDialog': '''public final class AlertDialog {
   public static class Builder {
     private final Activity activity;
     public Builder(Activity a){activity=a;}
     public Builder setTitle(String s){return this;} public Builder setMessage(String s){return this;}
     public Builder setPositiveButton(int i,Object cb){return this;}
     public AlertDialog show(){if(activity.failShow||activity.destroyed)throw new IllegalStateException();++activity.shown;return new AlertDialog();}
   }
 }''',
 'android.app.NotificationManager': '''public final class NotificationManager {
   public static final int IMPORTANCE_HIGH=4; public int posted;
   public void cancel(int n){} public void createNotificationChannel(NotificationChannel c){}
   public void notify(int id,Notification n){++posted;}
 }''',
 'android.app.NotificationChannel': 'public final class NotificationChannel {public NotificationChannel(String id,String label,int priority){}}',
 'android.app.PendingIntent': '''public final class PendingIntent {
   public static final int FLAG_IMMUTABLE=1;
   public static PendingIntent getActivity(android.content.Context c,int i,android.content.Intent intent,int f){return new PendingIntent();}
 }''',
 'android.app.Notification': '''public final class Notification {
   public static class Builder {
     public Builder(android.content.Context c,String channel){}
     public Builder setSmallIcon(int i){return this;} public Builder setContentTitle(String s){return this;}
     public Builder setContentText(String s){return this;} public Builder setStyle(BigTextStyle s){return this;}
     public Builder setAutoCancel(boolean b){return this;} public Builder setContentIntent(PendingIntent p){return this;}
     public Notification build(){return new Notification();}
   }
   public static class BigTextStyle {public BigTextStyle bigText(String s){return this;}}
 }''',
 'dev.idroid.panel.R': '''public final class R {
   public static class string {public static final int safemode_title=1,safemode_body_unknown=2,
      safemode_body_culprit=3,safemode_body_loaded=4,safemode_channel=5;}
   public static class drawable {public static final int ic_launcher_monochrome=1;}
 }''',
 'dev.idroid.panel.Kernel': '''public final class Kernel {
   static java.io.File directory;
   static java.io.File home(android.content.Context c){return directory;}
 }''',
 'dev.idroid.panel.MainActivity': 'public final class MainActivity {}',
}

TEST = r'''
package dev.idroid.panel;
import android.app.Activity;
import java.io.File;
import java.nio.file.Files;
import java.nio.charset.StandardCharsets;
public final class SafeModeNoticeTest {
  static File marker;
  static void check(boolean ok,String why){if(!ok)throw new AssertionError(why);}
  static void put(String data)throws Exception{Files.write(marker.toPath(),data.getBytes(StandardCharsets.UTF_8));}
  public static void main(String[] args)throws Exception{
    Kernel.directory=new File(args[1]);
    marker=new File(Kernel.directory,"root/private/var/idroid/safe-mode.txt");
    check(marker.getParentFile().mkdirs(),"new fixture");
    Activity a=new Activity();put("culprit=first\nexact=1\n");
    SafeModeNotice.checkAndShow(a);
    if("destroy".equals(args[0])){
      check(marker.isFile(),"queued notice must remain until visible");
      SafeModeNotice.checkAndShow(a);check(a.tasks.size()==1,"queued notice has one delivery");
      a.destroyed=true;a.drain();check(marker.isFile(),"destroyed activity retains notice");
      Activity b=new Activity();SafeModeNotice.checkAndShow(b);b.drain();
      check(b.shown==1&&!marker.exists(),"new activity delivers retained notice");
    }else if("denied".equals(args[0])){
      a.failShow=true;a.drain();
      check(marker.isFile(),"failed dialog and denied notification retain notice");
      check(a.notifications.posted==0,"notification permission remains denied");
      a.failShow=false;SafeModeNotice.checkAndShow(a);a.drain();
      check(a.shown==1&&!marker.exists(),"successful retry consumes notice");
    }else if("replacement".equals(args[0])){
      put("culprit=second\nexact=0\n");a.drain();
      check(marker.isFile(),"old callback must retain replacement notice");
      SafeModeNotice.checkAndShow(a);
      check(marker.isFile(),"replacement waits until visible");a.drain();
      check(a.shown==2&&!marker.exists(),"replacement delivered once");
    }else{
      SafeModeNotice.forget(a);put("culprit=new-boot\n");SafeModeNotice.checkAndShow(a);
      a.one();check(a.shown==0,"forgotten boot must not show an old notice");
      SafeModeNotice.checkAndShow(a);check(a.tasks.size()==1,"stale callback cannot clear new inflight delivery");
      a.drain();check(a.shown==1&&!marker.exists(),"new boot notice delivered");
    }
    System.out.println("PASS safe-mode notice "+args[0]);
  }
}
'''


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    assert os.environ.get('GITHUB_ACTIONS')=='true'
    output=args.output.resolve();output.mkdir(parents=True,exist_ok=True)
    panel=Path('app/src/dev/idroid/panel')
    # Actual old implementation, fetched once by this Actions job.
    old=subprocess.check_output(['git','show','6dd92ebac6878d9c8e14bd0d325df637e8490551:'+str(panel/'SafeModeNotice.java')])
    expected={'destroy':'queued notice must remain until visible',
              'denied':'java.lang.IllegalStateException',
              'replacement':'replacement waits until visible',
              'forget':'forgotten boot must not show an old notice'}
    for variant in ('candidate','before'):
        root=output/variant;root.mkdir()
        sources=[]
        for name,body in STUBS.items():
            package,cls=name.rsplit('.',1);p=root/Path(*name.split('.')).with_suffix('.java')
            p.parent.mkdir(parents=True,exist_ok=True);p.write_text('package '+package+';\n'+body+'\n');sources.append(str(p))
        source=root/'dev/idroid/panel/SafeModeNotice.java'
        source.write_bytes((panel/'SafeModeNotice.java').read_bytes() if variant=='candidate' else old)
        sources.append(str(source))
        test=root/'dev/idroid/panel/SafeModeNoticeTest.java';test.write_text(TEST);sources.append(str(test))
        subprocess.run(['javac','--release','8','-Xlint:all','-Xlint:-options','-Werror','-d',str(root),*sources],check=True)
        for case,failure in expected.items():
            result=subprocess.run(['java','-ea','-cp',str(root),'dev.idroid.panel.SafeModeNoticeTest',case,str(root/case)],capture_output=True,text=True,timeout=15)
            log=result.stdout+result.stderr;(output/(variant+'-'+case+'.log')).write_text(log)
            print(variant,case,result.returncode,log,flush=True)
            assert (result.returncode==0 and 'PASS safe-mode notice' in log) if variant=='candidate' else (result.returncode!=0 and failure in log)
    print('safe-mode lifecycle and four exact old-source controls passed')


if __name__=='__main__':main()
