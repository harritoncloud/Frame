using System;
using System.IO;
using System.Linq;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Diagnostics;
using System.Windows.Forms;
using System.Threading;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using P=System.IntPtr;

// Shows a film in a panel of the window and plays its sound. All times are microseconds.
abstract class Viewer {
 public readonly Panel Panel=new Panel{Dock=DockStyle.Fill,BackColor=Color.Black,Visible=false};
 public Film Film;                                 // if it is known
 public Film Twin;                                 // what is shown is this copy of the film
 public bool Playing{get;protected set;}           // or it will as soon as it can
 public bool Failed{get;protected set;}            // this film cannot be shown here
 public bool Busy{get;protected set;}              // something that was asked for is still to come
 public long Length{get;protected set;}            // 0 while nobody knows
 public long Position{get;protected set;}
 public abstract void Open(string path,long from,bool play);
 public abstract void Close();
 public abstract void Play(bool on);               // from the end it starts over
 public abstract void Seek(long to,bool dragging);
 public abstract void Follow(long[] ends);         // only the parts between them are played, one after the other. Null: the whole film
 public abstract void Sound(int volume,bool voice);
 public abstract void Beat();                      // looks how it goes. To be called again and again
 public abstract void Dispose();
}
// Our own, the same code that shows clips in the menu of the overlay. The card decodes, every picture is exactly the one
// that is asked for, and one part follows the other without a pause. It knows MP4 with H.264, HEVC and AV1.
sealed class OwnView:Viewer {
 const string dll="FrameView.dll";
 [StructLayout(LayoutKind.Sequential)]
 struct State {public int State_,Playing,Sound,Voice,Odd,Width,Height,Waiting;public long Position,Length,Shown;public int Number;}
 [DllImport(dll)] static extern P ViewNew(P window);
 [DllImport(dll)] static extern void ViewFree(P view);
 [DllImport(dll,CharSet=CharSet.Unicode)] static extern void ViewOpen(P view,string path,long from,int play);
 [DllImport(dll)] static extern void ViewClose(P view);
 [DllImport(dll)] static extern void ViewPlay(P view,int on);
 [DllImport(dll)] static extern void ViewSeek(P view,long to,int dragging);
 [DllImport(dll)] static extern void ViewFollow(P view,long[] ends,int parts);
 [DllImport(dll)] static extern void ViewSound(P view,float volume,int voice);
 [DllImport(dll)] static extern void ViewDraw(P view);
 [DllImport(dll)] static extern void ViewTell(P view,out State state);
 static readonly string[] kinds={"avc1","avc3","hvc1","hev1","av01"};
 public static bool Off=false;                     // checks look at VLC
 public static bool Here{get{return !Off&&Tools.Nvidia&&File.Exists(Path.Combine(Tools.Folder,dll));}}
 public static bool Can(Film film){return film!=null&&film.Plain&&kinds.Contains(film.Kind)&&Here;}
 P view;
 public long Shown{get;private set;}               // when the picture in the panel begins, -1 while there is none
 public int Number{get;private set;}               // which one it is
 public OwnView(){Panel.SizeChanged+=(s,e)=>{if(view!=P.Zero)ViewDraw(view);};}
 // Its thread gets the card ready meanwhile, so the earlier this is called the better.
 public void Prepare(){if(view==P.Zero)view=ViewNew(Panel.Handle);}
 public override void Open(string path,long from,bool play){
  Prepare();
  Failed=false;Busy=true;Playing=play;Position=from;Length=0;Shown=-1;
  ViewOpen(view,path,There(from),play?1:0);
 }
 // The viewer counts from the beginning of the file, the film from its first picture or sound. A copy has the same
 // pictures, but not to the microsecond at the same time. The beginning of one could be rounded into the one before, so
 // what is told is always a little behind it.
 long There(long time){return Twin==null?time+Film.Start:Same(Film,Twin,time,3)+Twin.Start;}
 static long Same(Film from,Film to,long time,int least=0){
  if(time>=from.Length)return to.Length;
  int n=from.On(time);long since=time-from.At(n);
  return since<0?Math.Min(time,to.At(0)):Math.Min(to.At(n)+Math.Max(least,since),to.At(n+1)-1);
 }
 public override void Close(){if(view!=P.Zero)ViewClose(view);Playing=Busy=false;Shown=-1;}
 public override void Play(bool on){Playing=on;Busy=true;ViewPlay(view,on?1:0);}
 public override void Seek(long to,bool dragging){Position=to;Busy=true;ViewSeek(view,There(to),dragging?1:0);}
 public override void Follow(long[] ends){Busy=true;ViewFollow(view,ends==null?null:ends.Select(There).ToArray(),ends==null?0:ends.Length/2);}
 public override void Sound(int volume,bool voice){Prepare();ViewSound(view,volume/100f,voice?1:0);}
 public override void Beat(){
  State now;ViewTell(view,out now);
  if(now.Waiting>0)return;                         // until then what was asked for last counts
  Failed=now.State_==3||now.Odd!=0;
  Busy=now.State_==1;
  Number=now.Number;
  Shown=now.Shown<0?-1:Twin==null?now.Shown-Film.Start:Film.At(Twin.On(now.Shown-Twin.Start+1));
  if(Failed||Busy)return;
  Playing=now.Playing!=0;
  if(Twin==null){Position=Math.Max(0,now.Position-Film.Start);Length=now.Length-Film.Start;}
  else{Position=Same(Twin,Film,Math.Max(0,now.Position-Twin.Start));Length=Film.Length;}
 }
 public override void Dispose(){if(view!=P.Zero)ViewFree(view);view=P.Zero;}
}
// Whoever cuts a film has to see exactly the picture that is meant, and VLC cannot promise that. So a film that our own
// viewer does not know gets a copy for it, with the same pictures. Most of the time nothing has to be encoded for that.
// Without the card only MPEG streams get one: there is no other way to jump to a place in them.
static class Twin {
 static readonly string room=Path.Combine(Path.GetTempPath(),"Frame");
 // What the card can show. These are the names that ffmpeg has for it, and those in the table of an MP4.
 static readonly string[] h264={"h264","avc1","avc3"},hevc={"hevc","hvc1","hev1"},av1={"av1","av01"};
 // Null if that is not possible, or if the pictures are not the same ones after all.
 public static Film Make(Film film,CancellationToken stop){
  bool card=OwnView.Here;
  if(!card&&!film.Loose)return null;
  Directory.CreateDirectory(room);
  foreach(string old in Directory.GetFiles(room))if(DateTime.UtcNow-File.GetLastWriteTimeUtc(old)>TimeSpan.FromHours(12))Drop(old);  // nobody took them away
  long size=new FileInfo(film.Path).Length,left=new DriveInfo(Path.GetPathRoot(room)).AvailableFreeSpace;
  // Some streams do not tell when every picture is shown. ffmpeg finds that out if it is asked to.
  string input=(film.Loose?"-fflags +genpts ":"")+"-i \""+film.Path+"\" -map 0:v:0 -map 0:a:0? ",sound="-c:a aac -b:a 160k -ac 2 -f mp4 ";
  string tint=film.Tint;
  if(card&&film.Bright)return null;                // our own viewer has no colours for that
  bool newer=hevc.Contains(film.Kind)||av1.Contains(film.Kind);
  bool known=film.Pixels.EndsWith("420p")?newer||h264.Contains(film.Kind):newer&&film.Pixels=="yuv420p10le";
  if((known||!card)&&size<8e9&&left>size+10e9){
   var made=Try(film,input+"-c:v copy "+(hevc.Contains(film.Kind)?"-tag:v hvc1 ":"")+sound,stop);
   if(made!=null)return made;
  }
  if(!card||film.Length>900000000||left<20e9)return null;
  const string less="min(1,2560/max(iw*sar,ih))";
  return Try(film,"-hwaccel cuda "+input+"-fps_mode passthrough -vf \"null"+tint+",scale='trunc("+less+"*iw*sar/2)*2':'trunc("+less+"*ih/2)*2',setsar=1,format=yuv420p\" -c:v h264_nvenc -preset p1 -rc constqp -qp 24 -bf 0 -g 15 "+sound,stop);
 }
 static Film Try(Film film,string how,CancellationToken stop){
  string file=Path.Combine(room,Guid.NewGuid().ToString("N")+".mp4");bool good=false;
  try{
   using(var p=Tools.Begin(Tools.Ffmpeg,Tools.Quiet+how+"\""+file+"\"",film.Path))
   using(stop.Register(()=>Tools.Kill(p))){
    var words=p.StandardError.ReadToEndAsync();p.StandardOutput.ReadToEnd();p.WaitForExit();
    stop.ThrowIfCancellationRequested();
   }
   var made=Film.Quick(file);
   good=made!=null&&made.Count==film.Count&&(OwnView.Can(made)||!OwnView.Here);
   if(good&&!OwnView.Here)made.Doubt(film);
   return good?made:null;
  }finally{if(!good)Drop(file);}
 }
 public static void Drop(string file){try{File.Delete(file);}catch(IOException){}catch(UnauthorizedAccessException){}}
}
// A picture in the middle, black beside it. If it was made for another size, Windows stretches it: that looks rough, but it is
// over before anybody sees anything else, while GDI+ would take as long as several pictures of the monitor.
class Slide:Control {
 public Bitmap Picture;
 public Slide(){
  SetStyle(ControlStyles.UserPaint|ControlStyles.AllPaintingInWmPaint|ControlStyles.Opaque|ControlStyles.ResizeRedraw,true);SetStyle(ControlStyles.Selectable,false);
  Dock=DockStyle.Fill;Visible=false;
 }
 protected override void OnPaint(PaintEventArgs e){Draw(e.Graphics,ClientSize,Picture);}
 public static void Draw(Graphics g,Size room,Bitmap b){
  P dc=g.GetHdc();
  try{Draw(dc,room,b);}finally{g.ReleaseHdc(dc);}
 }
 public static void Draw(P dc,Size room,Bitmap b){
  int w=b==null?0:b.Width,h=b==null?0:b.Height;
  if(w>room.Width||h>room.Height||w<room.Width&&h<room.Height&&w>0){
   double by=Math.Min(room.Width/(double)w,room.Height/(double)h);
   w=(int)Math.Round(w*by);h=(int)Math.Round(h*by);
   if(room.Width-w<by+1)w=room.Width;              // it had whole pixels, and what was missing has been stretched as well
   if(room.Height-h<by+1)h=room.Height;
  }
  int x=(room.Width-w)/2,y=(room.Height-h)/2;
  Gdi.PatBlt(dc,0,0,room.Width,y,0x42);Gdi.PatBlt(dc,0,y+h,room.Width,room.Height-y-h,0x42);
  Gdi.PatBlt(dc,0,y,x,h,0x42);Gdi.PatBlt(dc,x+w,y,room.Width-x-w,h,0x42);
  if(b==null)return;
  var header=new BitmapHeader(b.Width,b.Height);
  var bits=b.LockBits(new Rectangle(Point.Empty,b.Size),ImageLockMode.ReadOnly,Image.IsAlphaPixelFormat(b.PixelFormat)?PixelFormat.Format32bppPArgb:PixelFormat.Format32bppRgb);
  Gdi.SetStretchBltMode(dc,3);
  Gdi.StretchDIBits(dc,x,y,w,h,0,0,b.Width,b.Height,bits.Scan0,ref header,0,0xCC0020);
  b.UnlockBits(bits);
 }
}
// A photo. To draw it well in another size takes up to some tenths of a second, so that waits until the window has had its size
// for a moment. Until then the last one is stretched.
sealed class Photo:Slide {
 Bitmap image;
 readonly System.Windows.Forms.Timer soon=new System.Windows.Forms.Timer{Interval=100};
 public Bitmap Image{get{return image;}set{image=value;Fit();}}
 public Photo(){SizeChanged+=(s,e)=>{Update();soon.Stop();soon.Start();};soon.Tick+=(s,e)=>Fit();}
 public void Fit(){
  soon.Stop();
  if(Picture!=null)Picture.Dispose();
  Picture=null;
  if(image!=null&&Width>0&&Height>0){
   double by=Math.Min(Width/(double)image.Width,Height/(double)image.Height);
   Picture=new Bitmap(Math.Max(1,(int)Math.Round(image.Width*by)),Math.Max(1,(int)Math.Round(image.Height*by)),PixelFormat.Format32bppRgb);
   using(var g=Graphics.FromImage(Picture))using(var how=new ImageAttributes()){
    if(Picture.Size!=image.Size)how.SetWrapMode(WrapMode.TileFlipXY);  // otherwise it gets dark at its edges
    g.InterpolationMode=InterpolationMode.HighQualityBicubic;g.PixelOffsetMode=PixelOffsetMode.Half;
    g.DrawImage(image,new Rectangle(Point.Empty,Picture.Size),0,0,image.Width,image.Height,GraphicsUnit.Pixel,how);
   }
  }
  Invalidate();
 }
}
// VLC stands still somewhere near the picture that is meant, up to three too early if pictures refer to later ones. So in the
// editor ffmpeg reads the right one and those around it, for the next steps, and they lie over what VLC shows.
sealed class Stills {
 public readonly Slide Panel=new Slide();
 public int Shown{get;private set;}                // the picture that is to be seen, -1 while there is none
 public bool Coming{get;private set;}              // the one that was asked for last is being read
 readonly object gate=new object();
 readonly Dictionary<int,Bitmap> have=new Dictionary<int,Bitmap>();
 Bitmap held;                                      // in the panel
 Film film;Size size;                              // what is read, and how large it is made
 Size seen;int since;                              // another size that the window has got, and when that was
 int at,before,after;                              // the picture that is wanted, and how many are kept on both sides of it
 int end,lame;                                     // ffmpeg finds none from this one on, and how often it found nothing at all
 Process reader;int next;                          // which picture it hands out next
 Thread worker;bool over;
 public Stills(){Shown=-1;Panel.SizeChanged+=(s,e)=>{if(Shown>=0)Panel.Update();};}
 [DllImport("user32.dll")] static extern P GetDCEx(P window,P region,int how);
 [DllImport("user32.dll")] static extern int ReleaseDC(P window,P dc);
 // Shows this picture if it has been read already, otherwise it is read now. passing: only if it is there anyway. secretly: it
 // is read, but not shown.
 public bool Show(Film of,int n,bool passing,bool secretly=false){
  var room=Panel.Parent.ClientSize;Bitmap found;
  if(room.Width<16||room.Height<16)return false;
  // While it is pulled larger or smaller, the picture is only stretched.
  if(of==film&&room!=size){
   if(room!=seen){since=Environment.TickCount-(Math.Abs(room.Width-seen.Width)>200?150:0);seen=room;}
   if(Environment.TickCount-since<150)return Shown==n;
  }
  lock(gate){
   if(of!=film||room!=size){
    Halt();Drop(k=>true);film=of;size=seen=room;end=of.Count;lame=0;at=-1;
    int all=Math.Max(6,Math.Min(36,(int)(40e6/((double)room.Width*room.Height))));before=all*2/3;after=all-before-1;
   }
   if(n!=at&&(!passing||have.ContainsKey(n))){
    at=n;Drop(k=>k<n-before||k>n+after);
    if(!have.ContainsKey(n)&&!Near)Halt();         // it is on another way
    Monitor.Pulse(gate);
   }
   have.TryGetValue(n,out found);
   Coming=found==null&&!passing&&n<end&&lame<3;
  }
  if(worker==null){worker=new Thread(Work){IsBackground=true,Name="stills"};worker.Start();}
  if(found!=null&&!secretly)Put(n,found);
  return found!=null;
 }
 public bool Enough{get{lock(gate)return Missing()<0;}}  // all those around it have been read
 public static Func<Rectangle,Bitmap> Eye=r=>{      // checks have no screen
  var b=new Bitmap(r.Width,r.Height,PixelFormat.Format32bppRgb);
  using(var g=Graphics.FromImage(b))g.CopyFromScreen(r.Location,Point.Empty,r.Size);
  return b;
 };
 // Which of the pictures between these two VLC has stopped at: only its window tells. So the upper half of that is compared with
 // them, below lies the bar. They are tried from this one on, in case they are all alike. -1 if it is none of them: now and
 // then Windows hands out a black screen.
 public int Like(int n,int first,int last){
  KeyValuePair<int,Bitmap>[] some;int best=-1;
  lock(gate)some=have.Where(p=>p.Key>=first&&p.Key<=last).OrderBy(p=>Math.Abs(p.Key-n)).ToArray();
  if(some.Length==0)return -1;
  var room=Panel.Parent.ClientSize;var one=some[0].Value.Size;int half=(one.Height+1)/2;
  try{
   using(var seen=Eye(new Rectangle(Panel.Parent.PointToScreen(new Point((room.Width-one.Width)/2,(room.Height-one.Height)/2)),new Size(one.Width,half)))){
    var here=Points(seen,half);long least=20*here.Length;
    if(here.Any(v=>v>16))foreach(var p in some){
     var there=Points(p.Value,half);long off=0;
     for(int i=0;i<here.Length;i++)off+=Math.Abs(here[i]-there[i]);
     if(off<least){least=off;best=p.Key;}
    }
   }
  }catch(System.ComponentModel.Win32Exception){}   // nobody can see it now
  return best;
 }
 // How green some thousand points are.
 static int[] Points(Bitmap b,int lines){
  var line=new int[b.Width];var all=new int[(b.Width+3)/4*((lines+7)/8)];int i=0;
  var bits=b.LockBits(new Rectangle(0,0,b.Width,lines),ImageLockMode.ReadOnly,PixelFormat.Format32bppRgb);
  for(int y=0;y<lines;y+=8){Marshal.Copy(bits.Scan0+y*bits.Stride,line,0,line.Length);for(int x=0;x<line.Length;x+=4)all[i++]=line[x]>>8&255;}
  b.UnlockBits(bits);
  return all;
 }
 public void Hide(){
  if(Shown<0)return;
  Shown=-1;Panel.Visible=false;Panel.Picture=null;Swap(null);
 }
 public void Close(){
  Hide();Coming=false;
  if(film==null)return;
  Process last;
  lock(gate){last=reader;Halt();Drop(k=>true);film=null;}
  if(last!=null)try{last.WaitForExit(300);}catch(InvalidOperationException){}  // it could still have the file open that is taken away now
 }
 public void Dispose(){Close();lock(gate){over=true;Monitor.Pulse(gate);}}
 void Put(int n,Bitmap made){
  bool hidden=Shown<0;Shown=n;
  if(made==held)return;
  Panel.Picture=made;Swap(made);
  if(hidden){
   // The window of VLC gives way at once, and until this one has been drawn there would be a dark moment. So the picture is
   // drawn below both of them first.
   P below=Panel.Parent.Handle,dc=GetDCEx(below,P.Zero,2);
   if(dc!=P.Zero){Slide.Draw(dc,Panel.Parent.ClientSize,made);ReleaseDC(below,dc);}
   Panel.Visible=true;
  }else Panel.Invalidate();
  Panel.Update();
 }
 void Swap(Bitmap to){
  var old=held;held=to;
  if(old!=null)lock(gate)if(!have.ContainsValue(old))old.Dispose();
 }
 void Drop(Func<int,bool> which){
  foreach(int n in have.Keys.Where(which).ToArray()){if(have[n]!=held)have[n].Dispose();have.Remove(n);}
 }
 void Halt(){if(reader!=null)Tools.Kill(reader);reader=null;}
 bool Near{get{return reader!=null&&next<=at&&(at-next<=30||film.Loose);}}   // it comes to the wanted picture soon by itself
 // Which picture is to be read next, -1 if there are enough of them. Going on costs next to nothing. To begin anew takes a
 // while, so it is done early enough, and then for a good many.
 int Missing(){
  if(film==null||lame>2||at<0||at>=end)return -1;
  if(!have.ContainsKey(at))return Near?next:Math.Max(0,at-before/2);
  int low=at,high=at;
  while(have.ContainsKey(low-1))low--;
  while(have.ContainsKey(high+1))high++;
  if(high<at+after&&high+1<end&&(reader!=null&&next==high+1||high-at<(after+1)/2))return high+1;
  if(low>0&&low>at-before){
   if(reader!=null&&next<low&&next>=at-before)return next;
   if(at-low<before/2)return Math.Max(0,at-before);
  }
  return -1;
 }
 void Work(){
  var room=new byte[1<<20];Process running=null;int first=0;
  for(;;){
   int n;Film of;Size big;Process from;
   lock(gate){
    while(!over&&Missing()<0)if(!Monitor.Wait(gate,reader==null?-1:2000))Halt();  // nobody goes on, so it need not wait
    if(over)return;
    n=Missing();
    if(next!=n)Halt();
    of=film;big=size;from=reader;
   }
   if(running!=null&&running!=from)running.Dispose();
   if(from==null){
    running=from=Begin(of,big,first=n);
    lock(gate){
     if(over||film!=of||size!=big){if(from!=null)Tools.Kill(from);continue;}
     if(from==null){lame=3;continue;}
     reader=from;next=n;
    }
   }
   var made=Picture(from.StandardOutput.BaseStream,room);
   lock(gate){
    if(reader==from){
     next=n+1;
     if(made!=null&&!have.ContainsKey(n)){have.Add(n,made);made=null;lame=0;}
     else if(made==null){Halt();if(n>first)end=Math.Min(end,n);else lame++;}
    }
    if(made!=null)made.Dispose();
   }
  }
 }
 static bool Any(string names,string name){return name!=""&&names.Split(' ').Contains(name);}
 // The size and the colours have to be those of VLC, so that nothing changes when the film stands still. If it does not say
 // what its colours are, or in words that VLC does not know, it goes by the height. A small film without a curve and one with
 // that of a monitor are not made linear for other primaries. A film for bright monitors gets this curve on an ordinary one. In
 // the way of television all three colours depend on each other. That takes long, so it is done once, for a table of all colours.
 // Two faults of VLC are here on purpose. Every film is dark at 16 and white at 235 for it, even if it says that it goes from
 // 0 to 255. And in its matrix for BT.2020 two numbers for green are too small, by a third.
 static string Look(Film film,Size room){
  if(film.Tint==null)return null;                  // it asks the film for all of this
  int lines=film.Plain?film.Height:Math.Min(film.Width,film.Height);string w=room.Width.ToString(),h=room.Height.ToString();
  string matrix=Any("gbr bt709 smpte170m bt470bg bt2020nc bt2020c",film.Matrix)?film.Matrix:lines>576?"bt709":"smpte170m";
  string primaries=Any("bt709 bt470bg smpte170m smpte240m bt2020",film.Primaries)?film.Primaries:lines>576?"bt709":lines>525?"bt470bg":"smpte170m";
  bool light=Any("bt709 smpte170m bt2020-10 bt2020-12",film.Curve),odd=Any("bt470bg linear",film.Curve),stored=!light&&!odd&&(lines<=576||Any("bt470m smpte240m",film.Curve));
  string how=(film.Pixels.StartsWith("yuvj")?",format="+film.Pixels.Remove(3,1):"")+",setparams=color_primaries="+primaries+(matrix=="gbr"?"":":range=tv:colorspace="+matrix)+":color_trc="+(film.Bright||odd?film.Curve:stored?"linear":"bt470m")+
   ",scale='max(1,if(lte(trunc("+w+"/dar),"+h+"),"+w+",trunc("+h+"*dar)))':'max(1,min("+h+",trunc("+w+"/dar)))':flags=bicubic+accurate_rnd+full_chroma_int";
  if(matrix.StartsWith("bt2020"))how+=",format=gbrp12le,colorchannelmixer=gr=0.084589:gg=0.896316:gb=0.019095";
  if(film.Bright){
   string curve="'st(0,pow(val/maxval,0.01268331));st(1,"+(film.Hybrid?"90.2":"100")+"*pow(max(ld(0)-0.8359375,0)/(18.8515625-18.6875*ld(0)),6.27739464));"+
    "maxval*pow(max((ld(1)*(0.15*ld(1)+0.05)+0.004)/(ld(1)*(0.15*ld(1)+0.5)+0.06)-0.0666667,0)/0.7251,0.4545455)'";
   string tone=",format=gbrp12le,zscale=p=bt709:t=smpte2084"+(film.Hybrid?":agamma=0":"")+",format=gbrp12le,lutrgb=r="+curve+":g="+curve+":b="+curve;
   how+=!film.Hybrid?tone:",format=rgb48le[film];haldclutsrc=8:d=0.04,setparams=color_primaries="+primaries+":color_trc=arib-std-b67"+tone+"[table];[film][table]haldclut=clut=first";
  }else if(odd||primaries!="bt709")how+=",format=gbrp12le,zscale=p=bt709"+(odd?":t=bt470m":"");
  return how+",format=bgra,vflip";
 }
 // It gives one picture after the other, as large as it fits into the panel, and waits when nobody takes them.
 static Process Begin(Film film,Size size,int from){
  try{
   var way=Film.Way.To(film,from);
   var p=Tools.Begin(Tools.Ffmpeg,Tools.Quiet+way.Jump+"-i \""+film.Path+"\" -filter_complex \"[0:v:0]"+way.Trim(from,film.Count)+Look(film,size)+"\" -fps_mode passthrough -c:v bmp -f image2pipe pipe:1",film.Path,false,true);
   p.ErrorDataReceived+=(s,e)=>{};p.BeginErrorReadLine();
   return p;
  }catch(Exception){return null;}                  // VLC goes on showing it
 }
 // Null if nothing more comes. In front of every picture stands how large it is. Such files begin with the last line, that is
 // why it is turned upside down before.
 static Bitmap Picture(Stream from,byte[] room){
  Bitmap made=null;int all=54,got=0,part;
  try{
   while(got<all&&(part=from.Read(room,got,all-got))>0)got+=part;
   if(got<all)return null;
   int w=BitConverter.ToInt32(room,18),h=BitConverter.ToInt32(room,22);
   made=new Bitmap(w,h,PixelFormat.Format32bppRgb);all=4*w*h;got=0;
   var bits=made.LockBits(new Rectangle(0,0,w,h),ImageLockMode.WriteOnly,made.PixelFormat);
   for(;got<all&&(part=from.Read(room,0,Math.Min(room.Length,all-got)))>0;got+=part)Marshal.Copy(room,0,bits.Scan0+got,part);
   made.UnlockBits(bits);
   if(got==all)return made;
  }catch(IOException){}
  if(made!=null)made.Dispose();
  return null;
 }
}
// VLC, for everything else. It knows almost every film, but it has its habits: right after a pause it does not listen for a
// moment, it tells its time only four times a second, a jump takes a while, and at the end of a film it goes away. While it
// stands still it gets one place in a hundred wrong, so it is told each of them twice.
sealed class VlcView:Viewer {
 readonly Panel screen=new Panel{Dock=DockStyle.Fill,BackColor=Color.Black};
 readonly Stills stills=new Stills();
 long aim,soughtAt;                                // the place that was asked for last, and when that was
 bool covered,coming;                              // the right picture is to be seen, or it is being read
 long coveredAt;                                   // since when it is
 int guessed;                                      // how often its window may still be looked at to find out where it stopped. Until then the mark is only about there
 readonly Stopwatch clock=Stopwatch.StartNew();
 P vlc,player;
 string file;
 int state,volume=-1;
 bool voice=true,voiceDue,fresh,still;             // fresh: it has just been started. still: it is to stop as soon as it can
 long wanted=-1,asked;                             // a place that it has not been told yet, and the last one that it was
 bool dragging,sure;                               // sure: it was told twice
 // Which picture it shows for a place depends on the kind of the file. early: the first one that begins there or later,
 // otherwise the one that is on at that moment. late: by so much everything is later for it than it is.
 bool early,wakes;long late;
 bool stood;                                       // it stood still when it was told, and has not played since
 long pausedAt=-1000,movedAt=-1000,shows,openAt,lastBeat;  // milliseconds. shows: from then on it surely plays from the new place
 long sample=-1;double sampledAt,smooth=-1;        // what it said last, and where it is by now
 long[] ends;int led=-1;bool twice;                // the part that it was led to, and whether it had to be told again
 Film Table{get{return Twin??Film;}}
 public VlcView(){Panel.Controls.AddRange(new Control[]{stills.Panel,screen});}
 public override void Open(string path,long from,bool play){
  Failed=false;guessed=0;Playing=play;Position=aim=from;Length=0;ends=null;file=path;
  Learn(path);
  if(player==P.Zero){
   vlc=VLC.Open();
   if(vlc==P.Zero){Failed=true;return;}
   player=VLC.libvlc_media_player_new(vlc);VLC.libvlc_media_player_set_hwnd(player,screen.Handle);
   VLC.libvlc_video_set_mouse_input(player,0);VLC.libvlc_video_set_key_input(player,0);  // they are for our window
   VLC.libvlc_media_player_set_video_title_display(player,-1,0);
   if(VLC.Made!=null)VLC.Made(player);
  }
  Begin(from,play);
 }
 void Learn(string path){
  var head=new byte[200000];int n=0;
  try{using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))n=file.Read(head,0,head.Length);}
  catch(IOException){}catch(UnauthorizedAccessException){}
  string name=System.Text.Encoding.ASCII.GetString(head,0,12);
  bool matroska=head[0]==0x1A&&head[1]==0x45&&head[2]==0xDF&&head[3]==0xA3;
  early=matroska||name.StartsWith("RIFF")&&name.EndsWith("AVI ");
  wakes=early||name.Substring(4,4)=="ftyp";
  late=0;
  // In Matroska the sound says how much of its beginning is not to be heard. VLC moves everything back by that.
  if(matroska)for(int i=0;i+11<n&&!(head[i]==0x1F&&head[i+1]==0x43&&head[i+2]==0xB6&&head[i+3]==0x75);i++)
   if(head[i]==0x56&&head[i+1]==0xAA&&head[i+2]>0x80&&head[i+2]<=0x88){
    long value=0;
    for(int k=0;k<head[i+2]-0x80;k++)value=value<<8|head[i+3+k];
    if(value>0&&value<200000000)late=Math.Max(late,value/1000);
   }
 }
 // A film that has come to its end does not listen to anything until it starts again. To stand still it plays without a
 // sound until there is a picture, and is told its place then: one that is opened paused loses every picture after the first.
 // MPEG streams, Ogg and Flash do not hear a place while they stand still. They stay where they begin, about there.
 void Begin(long from,bool play){
  VLC.Stop(player);
  P media=VLC.libvlc_media_new_path(vlc,Words(file));
  if(media==P.Zero){Failed=true;return;}
  VLC.libvlc_media_add_option(media,Words(":avcodec-hw=any"));
  long at=play?Place(from):Length>0?Math.Min(Place(from),Length-(wakes?1500000:400000)):wakes?0:Place(from);
  if(at>0)VLC.libvlc_media_add_option(media,Words(":start-time="+(at/1e6).ToString("0.000000",System.Globalization.CultureInfo.InvariantCulture)));
  VLC.libvlc_media_player_set_media(player,media);VLC.libvlc_media_release(media);
  state=-1;sample=-1;smooth=-1;asked=from;wanted=play||!wakes?-1:from;still=!play;fresh=Busy=true;stood=dragging=false;sure=!wakes;
  openAt=0;movedAt=clock.ElapsedMilliseconds;
  if(VLC.libvlc_media_player_play(player)<0)Failed=true;
  VLC.libvlc_audio_set_volume(player,still?0:volume);
 }
 static byte[] Words(string s){return System.Text.Encoding.UTF8.GetBytes(s+"\0");}
 public override void Close(){stills.Close();if(player!=P.Zero)VLC.Stop(player);Playing=Busy=false;}
 public override void Dispose(){
  stills.Dispose();
  if(player!=P.Zero){VLC.Stop(player);VLC.libvlc_media_player_release(player);}
  if(vlc!=P.Zero)VLC.libvlc_release(vlc);
  vlc=player=P.Zero;
 }
 public override void Sound(int value,bool with){
  if(value!=volume){volume=value;if(player!=P.Zero&&!still)VLC.libvlc_audio_set_volume(player,volume);}
  if(with!=voice){voice=with;voiceDue=player!=P.Zero&&!VLC.ChooseSound(player,voice?0:1);}
 }
 public override void Follow(long[] parts){ends=parts;led=-1;}
 // The place from which it is played: what was taken out is not.
 long Played(long from){
  if(ends==null)return Length>0&&from>=Length?0:from;
  for(int i=0;i<ends.Length;i+=2)if(from<ends[i+1])return Math.Max(from,ends[i]);
  return ends[0];
 }
 public override void Play(bool on){
  if(on==Playing)return;
  Playing=on;Busy=true;
  if(on){
   if(guessed>0){guessed=0;wanted=-1;}             // it goes on from where it is
   stood=false;led=-1;
   long from=Played(Position);
   if(state==6||state==7){Position=from;Begin(from,true);return;}
   if(still){still=false;VLC.libvlc_audio_set_volume(player,volume);}
   if(from!=Position||wanted>=0){Position=from;if(fresh)wanted=from;else Tell(from);}  // while it is being opened it does not listen yet
   VLC.libvlc_media_player_set_pause(player,0);
   long now=clock.ElapsedMilliseconds;shows=Math.Max(shows,now+80);sampledAt=Math.Max(sampledAt,now+30);smooth=-1;  // its time has stood still as well
  }else{
   VLC.libvlc_media_player_set_pause(player,1);pausedAt=clock.ElapsedMilliseconds;
   if(ends!=null){bool ran=smooth>=0&&pausedAt>=shows;Seek(ran?Stop(Position):Position,false);guessed=ran&&state!=6?3:0;}
  }
 }
 // Some more pictures come until it really stops, about so many. The mark goes with them, but it stays in the part.
 long Stop(long at){return Math.Max(at,Math.Min(at+70000,ends[Part(at)+1]-1000));}
 int Part(long at){int i=0;while(i+2<ends.Length&&at>=ends[i+1])i+=2;return i;}
 // As soon as those around the mark have been read, it is set to the very picture that VLC has stopped at. Nothing changes on
 // the screen then. Until that is known, VLC is left alone. If its window does not tell it, the mark stays.
 bool Stopping(long now){
  if(guessed==0)return false;
  if(ends!=null&&now-soughtAt<1500){
   int n=Film.On(aim),i=Part(aim);
   if(!stills.Show(Table,n,false,true)||state!=4||now-pausedAt<200||!stills.Enough)return true;
   int found=stills.Like(n,Film.On(Math.Max(ends[i],aim-150000)),Film.On(Math.Min(ends[i+1]-1,aim+150000)));
   if(found<0&&--guessed>0)return true;
   if(found>=0&&found!=n)Seek((Film.At(found)+Film.At(found+1))/2,false);
  }
  guessed=0;
  return false;
 }
 public override void Seek(long to,bool on){Position=wanted=aim=to;soughtAt=clock.ElapsedMilliseconds;guessed=0;dragging=on;sure=false;Busy=true;led=-1;if(state==6)Begin(to,Playing);}
 // What VLC has to be told for it.
 long Place(long to){
  long at=to;
  if(early&&Film!=null){int n=Film.On(to);at=n==0?0:(Film.At(n-1)+Film.At(n))/2;}
  if(at>0)at+=late;
  if(Film!=null&&Table.Decoded>0)at=Math.Min(at,Table.Decoded-1000);
  return Length>0?Math.Min(at,Length-1000):at;     // anything beyond would make it jump somewhere else
 }
 void Tell(long to){
  VLC.libvlc_media_player_set_time(player,Math.Max(0,Place(to)/1000));
  wanted=-1;asked=to;stood=!Playing;Told(clock.ElapsedMilliseconds);shows=movedAt+200;
 }
 void Told(long now){movedAt=now;sample=(asked+late)/1000;sampledAt=now+30;smooth=-1;}  // so long the old pictures go on
 // So far it reads ahead. If it stood still close to the end, it does not hear the next place.
 bool Deaf(){return stood&&Length>0&&Place(asked)+1300000>Length;}
 // Then it gets a place before it that does not matter, and nothing of that is to be seen. A short film has none, and if
 // there is no key frame in the 9 seconds before the last place, the picture there stays for ever.
 void Wake(long now){
  if(Length<1800000||Far()){Begin(wanted,false);return;}
  VLC.libvlc_media_player_set_time(player,Math.Min(wanted,Length-1500000)/1000);
  stood=false;pausedAt=now+10;
 }
 bool Far(){
  if(Film==null)return false;
  int n=Film.On(asked);
  return Film.At(n)-Film.At(Film.KeyBefore(n))>8000000;
 }
 // While it stands still in the editor, the right picture lies over the one that VLC has found. Until it has been read, the
 // last one stays there if it is no further away than the one of VLC can be, or for a moment. Most of the time that is enough,
 // and what VLC finds is never seen.
 void Cover(long now){
  if(Film!=null&&!Failed&&Stopping(now)){covered=false;coming=true;return;}
  int n=Film==null?-1:Film.On(aim);
  bool runs=Playing&&!fresh&&wanted<0&&now>=shows;
  if(n<0||Failed||runs||!Playing&&ends==null&&n!=stills.Shown){stills.Close();covered=coming=false;return;}
  if(Playing){coming=false;return;}
  bool there=stills.Show(Table,n,dragging&&now-soughtAt<150),close=Math.Abs(stills.Shown-n)<=3;
  if(!there&&!close&&(dragging||now-soughtAt>=(stills.Coming?550:200)))stills.Hide();
  bool lies=there||close&&stills.Shown>=0;
  if(lies&&!covered)coveredAt=now;
  covered=lies;coming=stills.Coming;
 }
 public override void Beat(){
  if(player==P.Zero)return;
  long now=clock.ElapsedMilliseconds;
  Cover(now);
  if(Failed)return;
  Listen(now);
  Busy|=coming;
 }
 void Listen(long now){
  long step=now-lastBeat;lastBeat=now;
  int next=VLC.libvlc_media_player_get_state(player);
  if(Length==0){long length=VLC.libvlc_media_player_get_length(player);if(length>0)Length=length*1000;}
  if(next!=state){state=next;voiceDue=!voice;}     // a film that starts over begins with its first track
  if(voiceDue&&state==3)voiceDue=!VLC.ChooseSound(player,1);
  if(state==7){Failed=true;Playing=Busy=false;return;}
  if(state==6){
   Busy=false;
   if(!Playing)return;
   Playing=false;Position=Length;
   if(ends!=null)Last();
   return;
  }
  if(state!=3&&state!=4)return;
  if(fresh&&still&&openAt==0&&VLC.libvlc_media_player_has_vout(player)>0)openAt=now;
  if(fresh&&state==3&&(!still||openAt>0&&now-openAt>=60)){
   fresh=false;
   if(!still){Told(now);shows=now+80;}
   else{still=false;VLC.libvlc_media_player_set_pause(player,1);pausedAt=now;VLC.libvlc_audio_set_volume(player,volume);}
  }
  if(!Playing&&state==3&&!fresh&&now-pausedAt>=200){VLC.libvlc_media_player_set_pause(player,1);pausedAt=now;}  // it was still opening
  if(!Playing&&!sure&&!dragging&&!fresh&&wanted<0&&now-movedAt>=250){sure=true;if(!Deaf())wanted=asked;}
  // To get to a place is much work, so it is not told every step of many. Below the right picture there is no hurry at all: that
  // is to be on the screen first, or else one could see VLC look for the place. If nothing lies over it yet, it waits for that.
  bool due=now-pausedAt>=50&&(!dragging||now-movedAt>=120)&&(Playing||(covered?now-Math.Max(soughtAt,coveredAt)>=250:now-soughtAt>=(!coming||dragging?0:stills.Shown<0?400:120)));
  if(wanted>=0&&!fresh&&due&&guessed==0){if(!wakes&&!Playing)Begin(wanted,false);else if(Deaf())Wake(now);else Tell(wanted);}
  Busy=wanted>=0||fresh;
  if(!Playing||state!=3||Busy)return;
  // It tells its time only now and then, and not evenly. Ours goes on by itself and is led back gently.
  long told=now-movedAt<160?-1:Math.Max(0,VLC.libvlc_media_player_get_time(player));
  if(told>=0&&told!=sample){sample=told;sampledAt=now;}
  if(sample<0)return;
  double says=sample+Math.Max(0,Math.Min(350,now-sampledAt)),mine=smooth+step;
  smooth=smooth<0||Math.Abs(says-mine)>120?says:mine+(says-mine)*Math.Min(1,step*.01);
  Position=Math.Max(0,(long)(smooth*1000)-late);
  if(Length>0)Position=Math.Min(Length,Position);
  if(ends!=null)Skip();
 }
 // What was taken out is left out by a jump. It is told a little before, because until then the old pictures go on. Close to the
 // end of some films VLC jumps too far back every time. Then it plays on until it comes to the part by itself.
 void Skip(){
  int i=Math.Max(0,led);
  while(i<ends.Length&&Position>=ends[i+1])i+=2;
  if(i<ends.Length&&Position+15000<ends[i]&&(led!=i||!twice&&clock.ElapsedMilliseconds-movedAt>700)){twice=led==i;led=i;Position=ends[i];Tell(Position+1000);return;}
  if(i+2<ends.Length&&Position+30000>=ends[i+1]){twice=false;led=i+2;Position=ends[i+2];Tell(Position+1000);return;}
  if(i>=ends.Length){Playing=false;VLC.libvlc_media_player_set_pause(player,1);pausedAt=clock.ElapsedMilliseconds;Last();}
 }
 void Last(){long end=ends[ends.Length-1];Seek(end-1000,false);Position=end;}
}
static class VLC {
 const string dll="libvlc.dll";
 public static Action<P> Made=null;                // checks look at its pictures
 [DllImport(dll)] static extern P libvlc_new(int n,P[] args);
 public static readonly List<string> Options=new List<string>();  // checks play without a sound
 // VLC looks into all of its plugins at every start, unless it finds a list of them. The first start writes it.
 public static P Open(){
  var all=Options.ToList();
  if(!File.Exists(Path.Combine(Tools.Folder,@"plugins\plugins.dat")))all.Add("--reset-plugins-cache");
  var words=all.Select(o=>Marshal.StringToHGlobalAnsi(o)).ToArray();
  try{return libvlc_new(words.Length,words);}catch(DllNotFoundException){return P.Zero;}finally{foreach(P w in words)Marshal.FreeHGlobal(w);}
 }
 [DllImport(dll)] public static extern P libvlc_media_player_new(P v);
 [DllImport(dll)] public static extern void libvlc_media_player_set_video_title_display(P p,int position,uint timeout);
 [DllImport(dll)] public static extern void libvlc_media_add_option(P media,byte[] option);
 [DllImport(dll)] public static extern uint libvlc_media_player_has_vout(P p);
 [DllImport(dll)] public static extern P libvlc_media_new_path(P v,byte[] name);
 [DllImport(dll)] public static extern void libvlc_media_player_set_media(P p,P m);
 [DllImport(dll)] public static extern void libvlc_media_release(P m);
 [DllImport(dll)] public static extern void libvlc_media_player_set_hwnd(P p,P hwnd);
 [DllImport(dll)] public static extern void libvlc_video_set_mouse_input(P p,uint on);
 [DllImport(dll)] public static extern void libvlc_video_set_key_input(P p,uint on);
 [DllImport(dll)] public static extern int libvlc_media_player_play(P p);
 [DllImport(dll)] static extern void libvlc_media_player_stop(P p);
 // That lasts until the thread of its window has ended, and while the mouse is there, this one may just have a question for our
 // window. If ours only waited, both would do so for ever. Join goes on answering.
 public static void Stop(P player){var t=new Thread(()=>libvlc_media_player_stop(player));t.Start();t.Join();}
 [DllImport(dll)] public static extern void libvlc_media_player_set_pause(P p,int paused);
 [DllImport(dll)] public static extern int libvlc_media_player_get_state(P p);
 [DllImport(dll)] public static extern long libvlc_media_player_get_length(P p);
 [DllImport(dll)] public static extern long libvlc_media_player_get_time(P p);
 [DllImport(dll)] public static extern void libvlc_media_player_set_time(P p,long t);
 [DllImport(dll)] public static extern int libvlc_audio_set_volume(P p,int vol);
 [DllImport(dll)] static extern P libvlc_audio_get_track_description(P p);
 [DllImport(dll)] static extern void libvlc_track_description_list_release(P list);
 [DllImport(dll)] static extern int libvlc_audio_set_track(P p,int id);
 // Switches to a sound track of the file, counted from 0. False while the tracks are not known yet.
 public static bool ChooseSound(P player,int number){
  P list=libvlc_audio_get_track_description(player);
  bool found=false;
  for(P item=list;item!=P.Zero&&!found;item=Marshal.ReadIntPtr(item,16)){
   int id=Marshal.ReadInt32(item);
   if(id<0||number-->0)continue;  // the entry below zero turns the sound off
   found=libvlc_audio_set_track(player,id)==0;
  }
  if(list!=P.Zero)libvlc_track_description_list_release(list);
  return found;
 }
 [DllImport(dll)] public static extern void libvlc_media_player_release(P p);
 [DllImport(dll)] public static extern void libvlc_release(P v);
}
