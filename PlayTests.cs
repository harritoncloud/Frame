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
  volatile int below=-1,over=-1;                   // what VLC shows, and the picture that lies over it
  readonly byte[] showing=new byte[320*180*4];
  public readonly List<int> Hops=new List<int>();  // how much later that one was than what had been there, every time it came
  public Sight(){
   // The upper half of what VLC shows, as if it were on the screen.
   Stills.Eye=r=>{
    var made=new System.Drawing.Bitmap(r.Width,r.Height,System.Drawing.Imaging.PixelFormat.Format32bppRgb);
    lock(showing){
     var pin=GCHandle.Alloc(showing,GCHandleType.Pinned);
     using(var small=new System.Drawing.Bitmap(320,180,1280,made.PixelFormat,pin.AddrOfPinnedObject()))using(var g=System.Drawing.Graphics.FromImage(made))g.DrawImage(small,0,0,r.Width,2*r.Height);
     pin.Free();
    }
    return made;
   };
   take=(o,planes)=>{Marshal.WriteIntPtr(planes,room);return IntPtr.Zero;};
   give=(o,p,planes)=>{};
   show=(o,p)=>{
    int n=0;
    for(int bit=0;bit<12;bit++)if(Marshal.ReadByte(room,(45*320+bit*20+10)*4+1)>128)n|=1<<bit;
    lock(showing)Marshal.Copy(room,showing,0,showing.Length);
    below=n;if(over<0)Add(n);
    Note("shown "+n);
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
   if(film==null)return;
   if(Peek(Owner,"view")!=own){
    int n=Covering();
    if(n!=over){if(over<0)Hops.Add(n-below);over=n;Note("covered by "+n);if(n>=0||below>=0)Add(n<0?below:n);}
    return;
   }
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
  // The number in the picture that lies over VLC, -1 if there is none.
  int Covering(){
   var stills=Stood;
   if(stills.Shown<0)return -1;
   var b=(System.Drawing.Bitmap)Peek(stills,"held");
   double aspect=Aspect>0?Aspect:Owner.film.Width/(double)Owner.film.Height,w=Math.Min(b.Width,b.Height*aspect),h=w/aspect;int n=0;
   for(int bit=0;bit<12;bit++)if(b.GetPixel((int)((b.Width-w)/2+w*(bit*20+10)/320),(int)((b.Height-h)/2+h/4)).G>128)n|=1<<bit;
   return n;
  }
  public Stills Stood{get{return (Stills)Peek(Peek(Owner,"other"),"stills");}}
  public double Aspect;                            // of the film, if its pixels are not square
  public int Last{get{if(snap!=IntPtr.Zero&&over<0)return Snapped();lock(All)return All.Count==0?-1:All[All.Count-1].Number;}}
  // What has been seen since the last call.
  public List<Seen> Taken(){lock(All){var all=All.ToList();All.Clear();if(all.Count>0)All.Add(all[all.Count-1]);return all.Skip(1).ToList();}}
 }
 static Sight sight;
 // A clip with numbered pictures and silence. The one with the tones is gone before anything is played. Those of other
 // programs have pictures that refer to later ones, and few key frames.
 static string Silent(int count,string kind,bool foreign=false){
  string loud=Record("loud.mp4",1,count),quiet="quiet."+kind;
  Ask("-i loud.mp4 -f lavfi -i anullsrc=r=48000:cl=stereo -map 0:v -map 1:a -c:v "+(foreign?"libx264 -preset veryfast -bf 3 -g 250":"copy")+" -c:a aac -shortest "+quiet);
  File.Delete(loud);
  return At(quiet);
 }
 static Frame Player(string file,bool cutter,bool shown=false){
  if(Film.Read(file).Sound&&Sound(file).Any(v=>Math.Abs(v)>.0002f))throw new IOException("this film can be heard");
  SetDllDirectory(Tools.Folder);Environment.SetEnvironmentVariable("FRAME_SILENT","1");
  VLC.Options.Clear();VLC.Options.AddRange(new[]{"--aout=adummy","--no-osd","--no-snapshot-preview","--quiet"});  // a sound card that does not exist
  Layer.Quiet=true;Kept.File=At("player.ini");
  sight=new Sight();
  var frame=new Frame(cutter?new[]{file,"--cut"}:new[]{file});
  if(shown){sight.Owner=frame;((Control)frame).Show();return frame;}  // where nobody can see it, and it does the rest by itself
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
 // 0: with our own viewer. 1 to 4: with VLC, as on a computer without the card.
 static void Playing(int which){
  bool own=which==0;OwnView.Off=!own;
  string file=Silent(1200,new[]{"mp4","mkv","mp4","ts","mp4"}[which],which>0&&which<4);
  var watch=Stopwatch.StartNew();
  var f=Player(file,true);
  Func<Viewer> view=()=>(Viewer)Peek(f,"view");
  Expect(Wait(8,()=>(bool)Peek(f,"editing")&&sight.Last>=0),"the editor opens by itself",watch.ElapsedMilliseconds+" ms  "+Peek(f,"said")+" "+Peek(f,"detail"));
  Expect((view()==Peek(f,"own"))==own,own?"with our own viewer":"with VLC");
  Wait(.6);
  Expect(f.at==0&&sight.Last==0,"and shows the first picture",f.at+" "+sight.Last);
  // Every picture that is asked for is the one that is shown.
  int wrong=0;var took=new List<double>();
  foreach(int n in new[]{37,38,39,500,499,1199,1100,0,777,120,119,121}){
   watch.Restart();f.Show(n);
   bool good=Wait(own?1.5:4,()=>sight.Last==n);
   took.Add(watch.Elapsed.TotalMilliseconds);
   Wait(own?.12:.4);
   if(!good||sight.Last!=n||f.at!=n){wrong++;Console.WriteLine("   asked for "+n+", got "+sight.Last+", the mark is at "+f.at);}
  }
  Expect(wrong==0,"the picture that is asked for",String.Join(" ",took.Select(t=>t.ToString("0")))+" ms");
  if(!own){Stepping(f);Hurrying(f);}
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
  Expect(foreign<=(own?0:20),"what was taken out is not to be seen",foreign+" pictures of it");
  Expect(first.Count>(own?60:120)&&second.Count>(own?90:160)&&gap>0&&gap<(own?25:150)&&backwards<=(own?0:1),"both parts play",
   first.Count+" and "+second.Count+" pictures, "+gap.ToString("0")+" ms between them, "+backwards+" times backwards");
  var behind=all.Skip(5).Where(s=>f.cut.Where(s.Number)>=0&&f.cut.Where(s.Mark)==f.cut.Where(s.Number)).Select(s=>s.Number-s.Mark).ToList();var apart=behind.Select(n=>Math.Abs(n)).ToList();
  Expect(apart.Count>100&&apart.Average()<(own?2:6),"the mark goes along",apart.Count==0?"":String.Format("{0:0.0} pictures apart, {1} at most, {2:0.0} behind",apart.Average(),apart.Max(),behind.Average()));
  Expect(f.at==899&&sight.Last==899&&!view().Playing,"and it stops at the last picture",f.at+" "+sight.Last);
  // From there it starts over with the first part.
  Call(f,"PlayParts");
  Expect(Wait(1.5,()=>sight.Last>10&&sight.Last<200),"from there it starts over",sight.Last);
  Call(f,"PlayParts");Wait(.4);if(!own)Wait(4,()=>sight.Last==f.at);
  int stood=sight.Last;Wait(.2);
  Expect(sight.Last==stood&&f.at==stood&&!view().Playing,"a pause holds the picture",stood+", the mark is at "+f.at);
  // Without the editor it is the whole film again.
  Call(f,"Edit",false);Call(f,"Toggle");
  Expect(Wait(4,()=>sight.Last>330&&sight.Last<400),"without the editor it plays everything",sight.Last);
  view().Seek(9500000,false);
  Expect(Wait(3,()=>!view().Playing)&&sight.Last>1190,"to the end",sight.Last);
  Call(f,"Toggle");
  Expect(Wait(1.5,()=>sight.Last>5&&sight.Last<150),"and once more from the beginning",sight.Last);
  var stills=sight.Stood;string copy=view().Twin==null?null:view().Twin.Path;sight.Owner=null;f.Close();
  Wait(.2);
  Expect((copy!=null)==(which==3)&&!File.Exists(copy),"MPEG streams have a copy, and it is taken away");
  Expect(Peek(stills,"reader")==null&&((System.Collections.ICollection)Peek(stills,"have")).Count==0&&stills.Shown<0,"nothing is left over");
 }
 // The window itself. 0: with our own viewer. 1: with VLC.
 [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr window,int how);
 [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr window,IntPtr after,int x,int y,int w,int h,int flags);
 static void Whole(int which){
  OwnView.Off=which>0;string file=Silent(600,"mp4");var f=Player(file,true,true);
  Expect(Wait(8,()=>(bool)Peek(f,"editing")&&sight.Last>=0),"the editor opens by itself");Wait(.5);
  f.Show(200);Wait(3,()=>sight.Last==200);Wait(.3);
  var stage=(Control)Peek(f,"stage");var all=Screen.FromControl(f).Bounds;var small=f.Bounds;string state="";
  Func<Form,string> now=w=>w.Bounds+" "+w.WindowState+", the film "+stage.Bounds+", picture "+sight.Last;
  Func<bool> full=()=>{Wait(.4);state=now(f);return f.Bounds==all&&f.ClientSize==all.Size&&stage.Bounds==new System.Drawing.Rectangle(System.Drawing.Point.Empty,all.Size)&&Wait(3,()=>sight.Last==200);};
  Action wide=()=>Call(f,"Wide");
  wide();bool good=full();string first=state;wide();Wait(.4);
  Expect(good&&f.Bounds==small&&f.WindowState==FormWindowState.Normal&&stage.Width<small.Width,"into full screen and back",first+", then "+now(f));
  f.WindowState=FormWindowState.Maximized;Wait(.4);var large=f.Bounds;
  wide();good=full();first=state;wide();Wait(.4);
  Expect(good&&f.Bounds==large&&f.WindowState==FormWindowState.Maximized,"the same from the largest size",first+", then "+now(f));
  wide();ShowWindow(f.Handle,6);Wait(.3);bool down=f.WindowState==FormWindowState.Minimized;ShowWindow(f.Handle,9);good=full()&&down;first=state;wide();Wait(.4);
  Expect(good&&f.Bounds==large,"it goes to the taskbar and comes back in full screen",first+", then "+now(f));
  f.WindowState=FormWindowState.Normal;Wait(.4);good=f.Bounds==small;
  wide();ShowWindow(f.Handle,6);Wait(.3);ShowWindow(f.Handle,9);good&=full();first=state;
  SetWindowPos(f.Handle,IntPtr.Zero,all.X,all.Y,all.Width/2,all.Height,4);good&=full();
  wide();Wait(.4);
  Expect(good&&f.Bounds==small&&sight.Last==200,"from the small one too, and nothing puts it aside",first+", "+state+", then "+now(f));
  sight.Owner=null;f.Close();Wait(.2);
  // From Explorer it begins in full screen.
  f=Player(file,false,true);stage=(Control)Peek(f,"stage");good=Wait(8,()=>sight.Last>30);full();first=state;
  good&=f.Bounds==all&&stage.Size==all.Size;wide();Wait(.4);
  Expect(good&&f.Bounds==small&&f.WindowState==FormWindowState.Normal,"a film from Explorer begins in full screen",first+", then "+now(f));
  sight.Owner=null;f.Close();Wait(.2);
 }
 // Two clicks on the picture. Like Windows this gives them to the uppermost window there that takes part, but only to one of ours:
 // other checks may run beside this one. Nobody touches the mouse.
 static bool Twice(Frame f,bool wide){
  var stage=(Control)Peek(f,"stage");var next=stage.Handle;
  do{pointed=next;next=ChildWindowFromPointEx(pointed,new System.Drawing.Point(stage.Width/2,stage.Height/4),3);}while(next!=pointed&&next!=IntPtr.Zero);
  foreach(int m in new[]{0x201,0x202,0x203,0x202})PostMessage(pointed,m,(IntPtr)(m&1),(IntPtr)0x200020);
  return Wait(2,()=>(bool)Peek(f,"wide")==wide);
 }
 static IntPtr pointed;
 [DllImport("user32.dll")] static extern IntPtr ChildWindowFromPointEx(IntPtr parent,System.Drawing.Point at,int without);  // 3: hidden and disabled ones
 // Another film is opened, and the window is closed at last, while the mouse moves over what VLC shows. Its window then has questions
 // for ours all the time. Here they are only sent to it.
 delegate bool Each(IntPtr window,IntPtr data);
 [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent,Each each,IntPtr data);
 [DllImport("user32.dll")] static extern bool PostMessage(IntPtr window,int message,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr window,IntPtr process);
 [DllImport("kernel32.dll")] static extern int GetCurrentThreadId();
 static void Mouse(){
  OwnView.Off=true;string file=Silent(600,"mkv",true),other=At("other.mkv");File.Copy(file,other);
  var f=Player(file,false,true);sight.Owner=null;VLC.Made=null;             // it really has a window now
  var vlc=(VlcView)Peek(f,"other");var screen=((Control)Peek(vlc,"screen")).Handle;int ours=GetCurrentThreadId(),asked=0,opened=0;
  string missing="";Action<string,bool> want=(what,there)=>{if(!there)missing+=what+", ";};Func<string,bool> on=name=>(bool)Peek(f,name);
  want("a film",Wait(10,()=>vlc.Playing&&vlc.Position>200000));
  want("no pointer at rest",on("wide")&&Wait(4,()=>on("hidden"))&&!on("reveal"));want("the window",Twice(f,false));want("a pointer",Wait(1,()=>!on("hidden")));
  int loud=(int)Peek(f,"volume");PostMessage(pointed,0x20A,(IntPtr)(-120<<16),IntPtr.Zero);want("less sound",Wait(2,()=>(int)Peek(f,"volume")==loud-5));
  want("full screen",Twice(f,true));Call(f,"Edit",true);want("a still",Wait(8,()=>((Stills)Peek(vlc,"stills")).Shown>=0));
  want("the window from there",Twice(f,false));want("full screen from there",Twice(f,true));Call(f,"Edit",false);
  if(Tools.Nvidia){
   OwnView.Off=false;Call(f,"LoadFile",Silent(300,"mp4",false),false);want("our own viewer",Wait(8,()=>((OwnView)Peek(f,"own")).Number>5));
   want("the window from our own",Twice(f,false));want("full screen from our own",Twice(f,true));OwnView.Off=true;
  }
  Expect(missing=="","the mouse does the same on every film",missing);
  Call(f,"LoadFile",file,false);
  long beat=0;var clock=Stopwatch.StartNew();bool over=false;
  new Thread(()=>{while(!over){EnumChildWindows(screen,(w,d)=>{if(GetWindowThreadProcessId(w,IntPtr.Zero)!=ours){PostMessage(w,0x20,w,(IntPtr)0x2000001);asked++;}return true;},IntPtr.Zero);Thread.Sleep(1);}}){IsBackground=true}.Start();
  new Thread(()=>{while(!over){Thread.Sleep(50);if(clock.ElapsedMilliseconds-Interlocked.Read(ref beat)>6000){Expect(false,"it has stopped for ever","after "+opened+" films");Console.Out.Flush();Process.GetCurrentProcess().Kill();}}}){IsBackground=true}.Start();
  Func<bool> plays=()=>{Interlocked.Exchange(ref beat,clock.ElapsedMilliseconds);return vlc.Playing&&vlc.Position>200000&&vlc.Position<3000000;};
  bool good=Wait(10,plays);
  for(int i=0;i<20&&good;i++,opened++){Call(f,"LoadFile",i%2==0?other:file,false);Wait(1,()=>!plays());good=Wait(6,plays);}
  f.Close();over=true;
  Expect(good&&f.IsDisposed&&asked>500,"the mouse over VLC holds up nothing",opened+" films opened, "+asked+" questions");
 }
 // What is written looks the same whatever has been written in between, and a photo is a good one in every size.
 static void Drawn(){
  Func<string> words=()=>String.Join(" ",new[]{"Export","15.00 s","0:00.00"}.SelectMany(w=>new[]{true,false}.Select(bold=>Convert.ToBase64String(Letters.Of(w,12,bold).Cover))));
  string before=words();for(int i=0;i<400;i++)Letters.Of("word "+i,20,i%2>0);
  Expect(words()==before,"the letters stay the same");
  var all=Screen.PrimaryScreen.Bounds;Layer.Quiet=true;Kept.File=At("player.ini");
  Ask("-f lavfi -i color=white:s=1280x720 -frames:v 1 white.png");Ask("-f lavfi -i testsrc2=s="+all.Width+"x"+all.Height+",format=rgb24 -frames:v 1 large.png");
  var f=new Frame(new[]{At("white.png")});((Control)f).Show();var photo=(Photo)Peek(f,"photo");var small=(System.Drawing.Rectangle)Peek(f,"normal");
  Func<bool> fits=()=>{var b=photo.Picture;var room=photo.ClientSize;return b!=null&&(b.Width==room.Width&&b.Height<=room.Height||b.Height==room.Height&&b.Width<=room.Width);};
  Func<bool> clear=()=>{var b=photo.Picture;int w=b.Width-1,h=b.Height-1;return new[]{b.GetPixel(0,0),b.GetPixel(w,0),b.GetPixel(0,h),b.GetPixel(w,h),b.GetPixel(w/2,h),b.GetPixel(w,h/2)}.All(c=>c.R==255&&c.G==255&&c.B==255);};
  bool good=Wait(8,()=>photo.Image!=null)&&f.Bounds==all&&photo.ClientSize==all.Size&&fits()&&clear();
  Expect(good,"a photo from Explorer fills the screen",photo.Picture==null?"none":photo.Picture.Size.ToString());
  var last=photo.Picture;var watch=Stopwatch.StartNew();Call(f,"Wide");double took=watch.Elapsed.TotalMilliseconds;bool same=photo.Picture==last;
  good=Wait(2,()=>photo.Picture!=last)&&fits()&&clear();var now=photo.Picture;var size=now.Size;
  Call(f,"Wide");same&=photo.Picture==now;good&=Wait(2,()=>photo.Picture!=now)&&fits()&&clear();
  Expect(good&&same&&f.Bounds==all,"in another size it is stretched at first, and good a moment later",size+", "+took.ToString("0")+" ms");
  Call(f,"Spin",true);size=photo.Picture.Size;
  Expect(fits()&&clear()&&size.Height==all.Height&&photo.Image.Size==new System.Drawing.Size(720,1280),"turned",size);
  Expect(Twice(f,false)&&Twice(f,true),"two clicks change its size, too");
  Call(f,"LoadFile",At("large.png"),false);Wait(4,()=>photo.Picture!=null&&photo.Picture.Size==all.Size&&photo.Image.Size==all.Size);Wait(.3);
  int wrong=0;using(var read=new System.Drawing.Bitmap(At("large.png")))for(int y=0;y<all.Height;y+=7)for(int x=0;x<all.Width;x+=5)if((read.GetPixel(x,y).ToArgb()&0xFFFFFF)!=(photo.Picture.GetPixel(x,y).ToArgb()&0xFFFFFF))wrong++;
  Expect(wrong==0,"one that has the size of the screen already is not touched",wrong+" points are different");
  f.Close();Wait(.1);
 }
 // Somewhere else, and then it plays or stops at once. What VLC showed before must not come through, and neither must the wrong
 // picture that it finds by itself.
 static void Hurrying(Frame f){
  int wrong=0;double latest=0;string where="";Func<bool> plays=()=>((Viewer)Peek(f,"view")).Playing;var hops=new List<int>();var waits=new List<double>();
  for(int i=0;i<10;i++){
   int from=i%2==0?100+7*i:1000-7*i,to=1100-from;
   f.Show(from);Wait(4,()=>sight.Last==from);Wait(.4);
   f.Show(to);Wait(new[]{0,.03,.08,.2,.4}[i/2]);sight.Taken();double t=sight.Clock.Elapsed.TotalMilliseconds;
   Call(f,"PlayParts");Wait(.7);
   var all=sight.Taken();var first=all.FirstOrDefault(s=>s.Number>to);if(first.Number>0)latest=Math.Max(latest,first.At-t);
   bool good=plays()&&first.Number>0&&!all.Any(s=>s.Number!=from&&(s.Number<to-1||s.Number>to+99))&&!all.SkipWhile(s=>s.Number==from).Any(s=>s.Number==from);
   sight.Hops.Clear();var stop=Stopwatch.StartNew();Call(f,"PlayParts");Wait(4,()=>sight.Stood.Shown>=0&&sight.Last==f.at);waits.Add(stop.Elapsed.TotalMilliseconds);Wait(.35);
   var end=sight.Taken().Select(s=>s.Number).ToList();hops.AddRange(sight.Hops);
   if(!good||sight.Last!=f.at||sight.Hops.Count!=1){wrong++;where+="\n     from "+from+" to "+to+": "+String.Join(" ",all.Take(12).Select(s=>s.Number+"@"+(s.At-t).ToString("0")))+", stopped at "+f.at+": "+String.Join(" ",end);}
  }
  Expect(wrong==0,"somewhere else and played at once",latest.ToString("0")+" ms until it moves at most"+where);
  Expect(hops.Count(n=>n!=0)<2,"when it stops, the picture stays the same",String.Join(" ",hops)+", known after "+waits.Average().ToString("0")+" ms, "+waits.Max().ToString("0")+" at most");
  // The same after steps that VLC has not followed.
  wrong=0;where="";
  for(int i=0;i<4;i++){
   int from=i%2==0?300:900,way=i%2==0?1:-1;
   f.Show(from);Wait(4,()=>sight.Last==from);Wait(.6);
   for(int k=0;k<50;k++){f.Show(f.at+way);Wait(.01);}
   Wait(4,()=>sight.Last==f.at);int to=f.at;sight.Taken();double t=sight.Clock.Elapsed.TotalMilliseconds;
   Call(f,"PlayParts");Wait(.5);Call(f,"PlayParts");
   var all=sight.Taken();
   if(!all.Any(s=>s.Number>to)||all.Any(s=>s.Number<to-3||s.Number>to+80)){wrong++;where+="\n     from "+from+" step by step to "+to+": "+String.Join(" ",all.Take(12).Select(s=>s.Number+"@"+(s.At-t).ToString("0")));}
   Wait(.3);
  }
  Expect(wrong==0,"some steps and played at once",where);
 }
 // From picture to picture with the wheel. No other one may be seen on the way, and the next one has been read already.
 static void Stepping(Frame f){
  var slow=new List<double>();int wrong=0;
  f.Show(600);Wait(4,()=>sight.Last==600);Wait(.6);sight.Taken();
  foreach(int way in new[]{1,-1,1})for(int i=0;i<60;i++){
   int from=f.at;var watch=Stopwatch.StartNew();
   f.Show(from+way);bool good=Wait(4,()=>sight.Last==f.at);
   slow.Add(watch.Elapsed.TotalMilliseconds);
   Wait(.03);
   var seen=sight.Taken().Select(s=>s.Number).ToList();
   if(!good||sight.Last!=f.at||seen.Any(n=>n!=from&&n!=f.at)){wrong++;Console.WriteLine("   from "+from+" to "+f.at+", seen: "+String.Join(" ",seen));}
  }
  slow.Sort();
  Expect(wrong==0,"from picture to picture",String.Format("{0:0.0} ms mostly, {1:0} at most, {2} above 60 ms",slow[slow.Count/2],slow[slow.Count-1],slow.Count(t=>t>60)));
  // Faster than anything can be read.
  foreach(int way in new[]{1,-1}){for(int i=0;i<150;i++){f.Show(f.at+way);Wait(.004);}Wait(4,()=>sight.Last==f.at);wrong+=sight.Last==f.at?0:1;}
  Expect(wrong==0,"and in a hurry",sight.Last+" "+f.at);
  Wait(3.2);
  Expect(Peek(sight.Stood,"reader")==null&&sight.Last==f.at,"ffmpeg goes when nobody needs it any more");
  // The window is pulled smaller. Until it rests, nothing is read for it.
  var stills=sight.Stood;int began=0;object reader=null;
  for(int i=0;i<40;i++){f.ClientSize=new System.Drawing.Size(1100-7*i,618-3*i);Wait(.02);var now=Peek(stills,"reader");if(now!=null&&now!=reader)began++;reader=now;}
  // Only the film, no black beside it: that would become larger with it.
  Func<System.Drawing.Size> held=()=>((System.Drawing.Bitmap)Peek(stills,"held")).Size;var room=stills.Panel.Parent.ClientSize;
  Expect(Wait(4,()=>held()==new System.Drawing.Size(Math.Min(room.Width,room.Height*16/9),Math.Min(room.Height,room.Width*9/16)))&&began<3&&sight.Last==f.at,"another size of the window",held()+" in "+room+", begun "+began+" times on the way");
 }
}
