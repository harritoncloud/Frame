using System;
using System.IO;
using System.Linq;
using System.Drawing;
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
 public static bool Here{get{return Tools.Nvidia&&File.Exists(Path.Combine(Tools.Folder,dll));}}
 public static bool Can(Film film){return film!=null&&film.Plain&&kinds.Contains(film.Kind)&&Here;}
 P view;
 public Film Twin;                                 // what is shown is this copy of the film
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
static class Twin {
 static readonly string room=Path.Combine(Path.GetTempPath(),"Frame");
 public static bool Off=false;                     // checks look at VLC
 // What the card can show. These are the names that ffmpeg has for it, and those in the table of an MP4.
 static readonly string[] h264={"h264","avc1","avc3"},hevc={"hevc","hvc1","hev1"},av1={"av1","av01"};
 // Null if that is not possible, or if the pictures are not the same ones after all.
 public static Film Make(Film film,CancellationToken stop){
  if(Off||!OwnView.Here)return null;
  Directory.CreateDirectory(room);
  foreach(string old in Directory.GetFiles(room))if(DateTime.UtcNow-File.GetLastWriteTimeUtc(old)>TimeSpan.FromHours(12))Drop(old);  // nobody took them away
  long size=new FileInfo(film.Path).Length,left=new DriveInfo(Path.GetPathRoot(room)).AvailableFreeSpace;
  string input="-i \""+film.Path+"\" -map 0:v:0 -map 0:a:0? ",sound="-c:a aac -b:a 160k -ac 2 -f mp4 ";
  string tint=film.Tint;
  if(film.Bright)return null;                      // our own viewer has no colours for that
  bool newer=hevc.Contains(film.Kind)||av1.Contains(film.Kind);
  bool known=film.Pixels.EndsWith("420p")?newer||h264.Contains(film.Kind):newer&&film.Pixels=="yuv420p10le";
  if(known&&size<8e9&&left>size+10e9){
   var made=Try(film,input+"-c:v copy "+(hevc.Contains(film.Kind)?"-tag:v hvc1 ":"")+sound,stop);
   if(made!=null)return made;
  }
  if(film.Length>900000000||left<20e9)return null;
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
   good=OwnView.Can(made)&&made.Count==film.Count;
   return good?made:null;
  }finally{if(!good)Drop(file);}
 }
 public static void Drop(string file){try{File.Delete(file);}catch(IOException){}catch(UnauthorizedAccessException){}}
}
// VLC, for everything else. It knows almost every film, but it has its habits: right after a pause it does not listen for a
// moment, it tells its time only four times a second, a jump takes a while, and at the end of a film it goes away. While it
// stands still it gets one place in a hundred wrong, so it is told each of them twice.
sealed class VlcView:Viewer {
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
 long pausedAt=-1000,movedAt=-1000,openAt,lastBeat;  // milliseconds
 long sample=-1;double sampledAt,smooth=-1;        // what it said last, and where it is by now
 long[] ends;int led=-1;                           // the part that it was led to
 public override void Open(string path,long from,bool play){
  Failed=false;Playing=play;Position=from;Length=0;ends=null;file=path;
  Learn(path);
  if(player==P.Zero){
   vlc=VLC.Open();
   if(vlc==P.Zero){Failed=true;return;}
   player=VLC.libvlc_media_player_new(vlc);VLC.libvlc_media_player_set_hwnd(player,Panel.Handle);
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
  VLC.libvlc_media_player_stop(player);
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
 public override void Close(){if(player!=P.Zero)VLC.libvlc_media_player_stop(player);Playing=Busy=false;}
 public override void Dispose(){
  if(player!=P.Zero){VLC.libvlc_media_player_stop(player);VLC.libvlc_media_player_release(player);}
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
   stood=false;led=-1;
   long from=Played(Position);
   if(state==6||state==7){Position=from;Begin(from,true);return;}
   if(still){still=false;VLC.libvlc_audio_set_volume(player,volume);}
   if(from!=Position||wanted>=0){Position=from;if(fresh)wanted=from;else Tell(from);}  // while it is being opened it does not listen yet
   VLC.libvlc_media_player_set_pause(player,0);
  }else{
   VLC.libvlc_media_player_set_pause(player,1);pausedAt=clock.ElapsedMilliseconds;
   if(ends!=null)Seek(Position,false);             // where it really stops, nobody knows
  }
 }
 public override void Seek(long to,bool on){Position=wanted=to;dragging=on;sure=false;Busy=true;led=-1;if(state==6)Begin(to,Playing);}
 // What VLC has to be told for it.
 long Place(long to){
  long at=to;
  if(early&&Film!=null){int n=Film.On(to);at=n==0?0:(Film.At(n-1)+Film.At(n))/2;}
  if(at>0)at+=late;
  if(Film!=null&&Film.Decoded>0)at=Math.Min(at,Film.Decoded-1000);
  return Length>0?Math.Min(at,Length-1000):at;     // anything beyond would make it jump somewhere else
 }
 void Tell(long to){
  VLC.libvlc_media_player_set_time(player,Math.Max(0,Place(to)/1000));
  wanted=-1;asked=to;stood=!Playing;Told(clock.ElapsedMilliseconds);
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
  int n=Film.On(asked),k=n;
  while(k>0&&!Film.Key[k])k--;
  return Film.At(n)-Film.At(k)>8000000;
 }
 public override void Beat(){
  if(player==P.Zero||Failed)return;
  long now=clock.ElapsedMilliseconds,step=now-lastBeat;lastBeat=now;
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
   if(!still)Told(now);
   else{still=false;VLC.libvlc_media_player_set_pause(player,1);pausedAt=now;VLC.libvlc_audio_set_volume(player,volume);}
  }
  if(!Playing&&state==3&&!fresh&&now-pausedAt>=200){VLC.libvlc_media_player_set_pause(player,1);pausedAt=now;}  // it was still opening
  if(!Playing&&!sure&&!dragging&&!fresh&&wanted<0&&now-movedAt>=250){sure=true;if(!Deaf())wanted=asked;}
  if(wanted>=0&&!fresh&&now-pausedAt>=50&&(!dragging||now-movedAt>=120)){if(!wakes&&!Playing)Begin(wanted,false);else if(Deaf())Wake(now);else Tell(wanted);}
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
 // What was taken out is left out by a jump. It is told a little before, because until then the old pictures go on.
 void Skip(){
  int i=0;
  while(i<ends.Length&&Position>=ends[i+1])i+=2;
  if(i<ends.Length&&Position+15000<ends[i]&&(led!=i||clock.ElapsedMilliseconds-movedAt>700)){led=i;Position=ends[i];Tell(Position+1000);return;}
  if(i+2<ends.Length&&Position+30000>=ends[i+1]){led=i+2;Position=ends[i+2];Tell(Position+1000);return;}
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
 [DllImport(dll)] public static extern int libvlc_media_player_play(P p);
 [DllImport(dll)] public static extern void libvlc_media_player_stop(P p);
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
