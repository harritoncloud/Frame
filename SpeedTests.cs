using System;
using System.IO;
using System.Linq;
using System.Threading;
using System.Diagnostics;
using System.Collections.Generic;

// How long things take. Takes a film.
static partial class Tests {
 static double Often(int times,Action what){
  what();var watch=Stopwatch.StartNew();
  for(int i=0;i<times;i++)what();
  return watch.Elapsed.TotalMilliseconds/times;
 }
 [System.Runtime.InteropServices.DllImport("user32.dll")] static extern int GetGuiResources(IntPtr process,int kind);
 // From the start to the first picture, then what the player costs while it plays and while it rests, and whether anything
 // is left behind when films are opened one after the other. Takes a film without sound.
 static void Load(string file){
  var me=Process.GetCurrentProcess();var born=me.StartTime;
  Func<double> since=()=>(DateTime.Now-born).TotalMilliseconds;
  double main=since();
  var f=Player(file,true);double made=since();
  Wait(8,()=>sight.Last>=0);double seen=since();
  Console.WriteLine("   the program itself {0:0} ms, the window {1:0}, the first picture {2:0}",main,made,seen);
  Action<string,double> cost=(what,seconds)=>{
   me.Refresh();var before=me.TotalProcessorTime;var watch=Stopwatch.StartNew();
   Wait(seconds);me.Refresh();
   Console.WriteLine("   {0}: {1:0.0} % of one core",what,(me.TotalProcessorTime-before).TotalSeconds/watch.Elapsed.TotalSeconds*100);
  };
  f.Show(f.film.Count/3);Wait(1);
  cost("resting",2);
  Call(f,"PlayParts");Wait(.3);cost("playing",3);Call(f,"PlayParts");
  for(int i=0;i<36;i++){
   Call(f,"LoadFile",file,i%2==0);Wait(5,()=>!(bool)Peek(f,"busy")&&sight.Last>=0);Wait(.25);
   if(i%7==0){
    GC.Collect();GC.WaitForPendingFinalizers();me.Refresh();
    Console.WriteLine("   film {0,2}: {1:0} MB, {2} handles, {3} threads, {4} GDI, {5} USER",i+1,me.PrivateMemorySize64/1e6,me.HandleCount,me.Threads.Count,GetGuiResources(me.Handle,0),GetGuiResources(me.Handle,1));
   }
  }
  sight.Owner=null;f.Close();Wait(.3);
 }
 static void Speed(string file){
  var watch=Stopwatch.StartNew();
  var film=Film.Read(file);
  Console.WriteLine("   {0} pictures, {1}x{2} {3}, {4:0.#} a second, {5:0} Mbit/s: read in {6:0.0} ms",film.Count,film.Width,film.Height,film.Kind,film.Speed,film.Megabits,watch.Elapsed.TotalMilliseconds);
  Console.WriteLine("   read again in {0:0.0} ms",Often(5,()=>Film.Read(file)));
  Board b;Canvas c;Action draw;var f=Editor(file,720,1.1667f,out b,out c,out draw);int n=film.Count,at=0,x=0;
  Put(f,"editing",false);Settle(b,draw);
  double closed=Often(200,draw);
  Put(f,"editing",true);f.cut.Split(n/4);f.cut.Split(3*n/4);f.cut.Remove(1);Settle(b,draw);
  double still=Often(200,draw),playing=Often(200,()=>{f.at=at=(at+7)%n;draw();});
  var r=b.Places["time"];double moving=Often(200,()=>{b.Move(r.X+x++%(int)r.Width,r.Y+r.Height/2);draw();});
  b.Leave();
  for(int i=1;i<60;i++)f.cut.Split(i*n/60);
  Settle(b,draw);double many=Often(200,draw);
  Put(f,"busy",true);
  for(int i=0;i<3;i++){draw();Thread.Sleep(90);}      // the bar has come
  double saving=Often(200,draw);
  Console.WriteLine("   one picture of the bar ({0}x{1}): closed {2:0.00} ms, the editor {3:0.00}, playing {4:0.00}, under the mouse {5:0.00}, with sixty pieces {6:0.00}, saving {7:0.00}",c.Width,c.Height,closed,still,playing,moving,many,saving);
  f.Dispose();
 }
}
