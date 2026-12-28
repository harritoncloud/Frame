using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Diagnostics;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Windows.Forms;

// The player and its editor with a film, but without a window that anybody could see. Nothing may be heard either: the films
// have a sound track in which there is nothing, and whatever has more than that is not opened.
static partial class Tests {
 delegate IntPtr Lock(IntPtr opaque,IntPtr planes);
 delegate void Unlock(IntPtr opaque,IntPtr picture,IntPtr planes);
 delegate void Shown(IntPtr opaque,IntPtr picture);
 [DllImport("libvlc.dll")] static extern void libvlc_video_set_callbacks(IntPtr player,Lock take,Unlock give,Shown show,IntPtr opaque);
 [DllImport("libvlc.dll")] static extern void libvlc_video_set_format(IntPtr player,byte[] chroma,uint width,uint height,uint pitch);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern bool SetDllDirectory(string path);

 struct Seen {public double At;public int Number,Mark;}
 // Everything that is to be seen, whoever shows it.
 delegate void Log(IntPtr data,int level,IntPtr context,IntPtr format,IntPtr args);
 [DllImport("libvlc.dll",CallingConvention=CallingConvention.Cdecl)] static extern void libvlc_log_set(IntPtr v,Log log,IntPtr data);
 [DllImport("msvcrt.dll",CallingConvention=CallingConvention.Cdecl)] static extern int _vsnprintf(byte[] b,IntPtr n,IntPtr format,IntPtr args);
 static Log Logger;static StreamWriter Logs;
 static void Note(string s){if(Logs!=null)lock(Logs)Logs.WriteLine(sight.Clock.ElapsedMilliseconds+" ---- "+s);}
 sealed class Sight {
  public readonly List<Seen> All=new List<Seen>();
  readonly IntPtr room=Marshal.AllocHGlobal(320*180*4+64);
  readonly Lock take;readonly Unlock give;readonly Shown show;
  public readonly Stopwatch Clock=Stopwatch.StartNew();
  public Frame Owner;
  public Sight(){
   take=(o,planes)=>{Marshal.WriteIntPtr(planes,room);return IntPtr.Zero;};
   give=(o,p,planes)=>{};
   show=(o,p)=>{
    int n=0;
    for(int bit=0;bit<12;bit++)if(Marshal.ReadByte(room,(45*320+bit*20+10)*4+1)>128)n|=1<<bit;
    Add(n);Note("shown "+n);
   };
   VLC.Made=player=>{
    if(Environment.GetEnvironmentVariable("FRAME_SNAP")!=null){snap=player;goto log;}
    libvlc_video_set_callbacks(player,take,give,show,IntPtr.Zero);
    libvlc_video_set_format(player,Encoding.ASCII.GetBytes("RV32\0"),320,180,1280);
    log:string words=Environment.GetEnvironmentVariable("FRAME_VLC_LOG");
    if(words!=null){if(Logs!=null)Logs.Close();Logs=new StreamWriter(words,true){AutoFlush=true};Logger=(d,level,x,format,args)=>{var b=new byte[600];_vsnprintf(b,(IntPtr)599,format,args);lock(Logs)Logs.WriteLine(Clock.ElapsedMilliseconds+" "+level+" "+Encoding.ASCII.GetString(b).Split('\0')[0]);};libvlc_log_set((IntPtr)Peek(Peek(Owner,"other"),"vlc"),Logger,IntPtr.Zero);}
   };
  }
  void Add(int n){lock(All)if(All.Count==0||All[All.Count-1].Number!=n)All.Add(new Seen{At=Clock.Elapsed.TotalMilliseconds,Number=n,Mark=Owner==null?0:Owner.at});}
  // Our own viewer says itself what it has drawn.
  public void Look(){
   var own=(OwnView)Peek(Owner,"own");var film=Owner.film;
   if(Peek(Owner,"view")!=own||film==null)return;
   own.Beat();
   if(own.Shown<0)return;
   // Its time says the same as its place among the others, or both count from another moment. The time can be rounded.
   if(film.On(own.Shown+1)!=own.Number&&film.On(own.Shown)!=own.Number&&Apart++==0)Console.WriteLine("   the picture at "+own.Shown+" is "+film.On(own.Shown+1)+" for the film and "+own.Number+" for the viewer");
   Add(own.Number);
  }
  public int Apart;
  IntPtr snap;
  [DllImport("libvlc.dll",CallingConvention=CallingConvention.Cdecl)] static extern int libvlc_video_take_snapshot(IntPtr p,uint n,byte[] path,uint w,uint h);
  // What the real window of VLC shows, though nobody sees it.
  int Snapped(){
   string file=At("snap.png");File.Delete(file);
   if(libvlc_video_take_snapshot(snap,0,Encoding.UTF8.GetBytes(file+"\0"),320,180)!=0||!File.Exists(file))return -1;
   using(var b=new System.Drawing.Bitmap(file)){int n=0;for(int bit=0;bit<12;bit++)if(b.GetPixel(bit*20+10,45).G>128)n|=1<<bit;return n;}
  }
  public int Last{get{if(snap!=IntPtr.Zero)return Snapped();lock(All)return All.Count==0?-1:All[All.Count-1].Number;}}
  // What has been seen since the last call.
  public List<Seen> Taken(){lock(All){var all=All.ToList();All.Clear();if(all.Count>0)All.Add(all[all.Count-1]);return all.Skip(1).ToList();}}
 }
 static Sight sight;
 // A clip with numbered pictures and silence. The one with the tones is gone before anything is played.
 static string Silent(int count,string kind){
  string loud=Record("loud.mp4",1,count),quiet="quiet."+kind;
  Ask("-i loud.mp4 -f lavfi -i anullsrc=r=48000:cl=stereo -map 0:v -map 1:a -c:v copy -c:a aac -shortest "+quiet);
  File.Delete(loud);
  return At(quiet);
 }
 static Frame Player(string file,bool cutter){
  if(Film.Read(file).Sound&&Sound(file).Any(v=>Math.Abs(v)>.0002f))throw new IOException("this film can be heard");
  SetDllDirectory(Tools.Folder);Environment.SetEnvironmentVariable("FRAME_SILENT","1");
  VLC.Options.Clear();VLC.Options.AddRange(new[]{"--aout=adummy","--no-osd","--no-snapshot-preview","--quiet"});  // a sound card that does not exist
  Layer.Quiet=true;Kept.File=At("player.ini");
  sight=new Sight();
  var frame=new Frame(cutter?new[]{file,"--cut"}:new[]{file});
  var handle=frame.Handle;Call(frame,"Arrange");
  handle=((Control)Peek(frame,"stage")).Handle;
  foreach(string part in new[]{"own","other"})handle=((Viewer)Peek(frame,part)).Panel.Handle;
  Call(frame,"Start",new object[]{new string[0]});
  sight.Owner=frame;
  Call(frame,"LoadFile",file,cutter);
  return frame;
 }
 static bool Wait(double seconds,Func<bool> until=null){
  for(var watch=Stopwatch.StartNew();watch.Elapsed.TotalSeconds<seconds;Thread.Sleep(1)){
   Application.DoEvents();
   if(sight!=null&&sight.Owner!=null)sight.Look();
   if(until!=null&&until())return true;
  }
  return until==null;
 }
 // 0: with our own viewer, 1: with VLC.
 static void Playing(int which){
  bool own=which==0;Twin.Off=true;
  string file=Silent(1200,own?"mp4":"mkv");
  var watch=Stopwatch.StartNew();
  var f=Player(file,true);
  Func<Viewer> view=()=>(Viewer)Peek(f,"view");
  Expect(Wait(8,()=>(bool)Peek(f,"editing")&&sight.Last>=0),"the editor opens by itself",watch.ElapsedMilliseconds+" ms  "+Peek(f,"said")+" "+Peek(f,"detail"));
  Expect((view()==Peek(f,"own"))==own,own?"with our own viewer":"with VLC");
  Wait(.6);
  Expect(f.at==0&&sight.Last==0,"and shows the first picture",f.at+" "+sight.Last);
  // Every picture that is asked for is the one that is shown. VLC cannot do that right before a key frame and at the very end.
  int wrong=0;var took=new List<double>();
  foreach(int n in new[]{37,38,39,500,499,1199,1100,0,777,120,119,121}){
   int near=!own&&(n==1199||n==119)?1:0;
   watch.Restart();f.Show(n);
   bool good=Wait(1.5,()=>Math.Abs(sight.Last-n)<=near);
   took.Add(watch.Elapsed.TotalMilliseconds);
   Wait(.12);
   if(!good||Math.Abs(sight.Last-n)>near||f.at!=n){wrong++;Console.WriteLine("   asked for "+n+", got "+sight.Last+", the mark is at "+f.at);}
  }
  Expect(wrong==0,"the picture that is asked for",String.Join(" ",took.Select(t=>t.ToString("0")))+" ms");
  // Two parts: what lies between them must not be seen.
  f.cut.Split(300);f.cut.Split(700);f.cut.Split(900);f.cut.Remove(3);f.cut.Remove(1);
  f.Show(150);Wait(.5);
  sight.Taken();
  Call(f,"PlayParts");
  Wait(6,()=>sight.Last>=895);Wait(1);
  var all=sight.Taken();
  var first=all.Where(s=>s.Number<300).ToList();var second=all.Where(s=>s.Number>=700&&s.Number<900).ToList();
  int foreign=all.Count(s=>s.Number>=300&&s.Number<700||s.Number>=900),backwards=Enumerable.Range(1,Math.Max(0,all.Count-1)).Count(i=>all[i].Number<all[i-1].Number);
  double gap=second.Count>0&&first.Count>0?second[0].At-first[first.Count-1].At:-1;
  Console.WriteLine("   "+String.Join(" ",all.Where(s=>s.Number>285&&s.Number<715||s.Number>885).Take(60).Select(s=>s.Number+"@"+(s.At-all[0].At).ToString("0"))));
  Expect(foreign<=(own?0:8),"what was taken out is not to be seen",foreign+" pictures of it");
  Expect(first.Count>(own?60:120)&&second.Count>(own?90:160)&&gap>0&&gap<(own?25:90)&&backwards<=(own?0:1),"both parts play",
   first.Count+" and "+second.Count+" pictures, "+gap.ToString("0")+" ms between them, "+backwards+" times backwards");
  var apart=all.Skip(5).Where(s=>f.cut.Where(s.Number)>=0&&f.cut.Where(s.Mark)==f.cut.Where(s.Number)).Select(s=>Math.Abs(s.Mark-s.Number)).ToList();
  Expect(apart.Count>100&&apart.Average()<(own?2:4),"the mark goes along",apart.Count==0?"":apart.Average().ToString("0.0")+" pictures apart, "+apart.Max()+" at most");
  Expect(f.at==899&&sight.Last==899&&!view().Playing,"and it stops at the last picture",f.at+" "+sight.Last);
  // From there it starts over with the first part.
  Call(f,"PlayParts");
  Expect(Wait(1.5,()=>sight.Last>10&&sight.Last<200),"from there it starts over",sight.Last);
  Call(f,"PlayParts");Wait(.4);
  int stood=sight.Last;Wait(.2);
  Expect(sight.Last==stood&&f.at==stood&&!view().Playing,"a pause holds the picture",stood+", the mark is at "+f.at);
  // Without the editor it is the whole film again.
  Call(f,"Edit",false);Call(f,"Toggle");
  Expect(Wait(4,()=>sight.Last>330&&sight.Last<400),"without the editor it plays everything",sight.Last);
  view().Seek(9500000,false);
  Expect(Wait(3,()=>!view().Playing)&&sight.Last>1190,"to the end",sight.Last);
  Call(f,"Toggle");
  Expect(Wait(1.5,()=>sight.Last>5&&sight.Last<150),"and once more from the beginning",sight.Last);
  sight.Owner=null;f.Close();
  Wait(.2);
 }
}
