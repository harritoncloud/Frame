using System;
using System.IO;
using System.Linq;
using System.Drawing;
using System.Diagnostics;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Windows.Forms;

// Does in the player what a person does with the mouse and the keys, on the ways that Windows takes. There is no window to be
// seen, so each picture is drawn here.
static partial class Tests {
 [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr window,int message,IntPtr w,IntPtr l);
 sealed class Hand {
  public readonly Frame F;
  public readonly List<string> Hints=new List<string>();   // all that have been shown
  readonly Layer bar;
  float X,Y;
  public Hand(Frame f){F=f;bar=(Layer)Peek(f,"bar");}
  public Board Board{get{return bar.Board;}}
  public bool Open{get{return (bool)Peek(F,"editing");}}
  public int Volume{get{return (int)Peek(F,"volume");}}
  public void Draw(){
   Call(F,"Beat");bar.Draw();Application.DoEvents();sight.Look();
   var hint=(string)Peek(Board,"hint");
   if(!String.IsNullOrEmpty(hint)&&!Hints.Contains(hint))Hints.Add(hint);
  }
  // So many pictures of a monitor.
  public void Rest(int pictures=2){for(int i=0;i<pictures;i++){Draw();System.Threading.Thread.Sleep(6);}}
  void Event(int message,int w=0){
   float unit=bar.Canvas.Scale;int across=(int)Math.Round(X*unit),down=(int)Math.Round(Y*unit)-(int)Peek(bar,"offset");
   SendMessage(bar.Handle,message,(IntPtr)w,(IntPtr)(down<<16|across&0xFFFF));
  }
  public void Move(float x,float y){X=x;Y=y;Event(0x200);Draw();}
  public void Down(){Event(0x201,1);Draw();}
  public void Up(){Event(0x202);Draw();Rest(3);}
  public void Drag(float x,float y,int steps=8){float fromX=X,fromY=Y;for(int i=1;i<=steps;i++){Move(fromX+(x-fromX)*i/steps,fromY+(y-fromY)*i/steps);System.Threading.Thread.Sleep(4);}}
  public void Click(float x,float y,int times=1){Move(x,y);Rest();for(int i=0;i<times;i++){Down();Up();}}
  public bool Over(string what){
   Rest();RectangleF r;
   if(!Board.Places.TryGetValue(what,out r))return false;
   Move(r.X+r.Width/2,r.Y+r.Height/2);
   return true;
  }
  public bool Click(string what,int times=1){
   if(!Over(what))return false;
   Click(X,Y,times);
   return true;
  }
  // Something that rolls out of a box or fades in has to be there first.
  public void Choose(string box,int which){Click(box);Rest(25);Click("list"+which);Rest(25);}
  public void Turn(int notches,int each=120){Event(0x20A,each*notches<<16);Draw();}
  public bool Key(Keys k){
   var m=new Message();
   bool taken=(bool)Call(F,"ProcessCmdKey",m,k);
   Rest();
   return taken;
  }
  public void Leave(){SendMessage(bar.Handle,0x2A3,IntPtr.Zero,IntPtr.Zero);Draw();}
  // Where a picture lies in the film.
  public RectangleF Lane{get{return Board.Inset(Board.Places["time"],9,7);}}
  public float Of(int picture){return (float)Call(F,"X",Lane,picture);}
  public float Middle{get{var r=Lane;return r.Y+r.Height/2;}}
  public string Parts{get{return String.Join(" ",F.cut.Parts.Select(p=>p.From+"-"+p.To));}}
  public void Until(Func<bool> done,double seconds=3){for(var w=Stopwatch.StartNew();!done()&&w.Elapsed.TotalSeconds<seconds;)Rest(1);}
 }
 static Hand Opened(string file){
  var f=Player(file,true);
  Wait(8,()=>(bool)Peek(f,"editing")&&sight.Last>=0);
  var h=new Hand(f);h.Rest(40);
  return h;
 }
 static void Handling(int which){
  if(which==0)Editing();
  if(which==1)Working();
  if(which==2)Changing();
  if(which==3)Choosing();
 }
 // Cutting.
 static void Editing(){
  var h=Opened(Silent(1200,"mp4"));var f=h.F;
  // The scissors open it.
  h.Click("leave");h.Rest(40);bool left=!h.Open;
  h.Click(h.Of(500),h.Middle);h.Click("cut",2);h.Rest(40);
  Expect(left&&h.Open&&h.Parts=="0-1200","the cross closes it, and a double click on the scissors only opens it",h.Parts);
  h.Key(Keys.Home);h.Key(Keys.Right);h.Key(Keys.Right);h.Key(Keys.Right);h.Key(Keys.Left);
  Expect(f.at==2,"the arrows go from picture to picture",f.at);
  h.Key(Keys.Right|Keys.Shift);int far=f.at;h.Key(Keys.End);int end=f.at;h.Key(Keys.Home);
  Expect(far==122&&end==1199&&f.at==0,"a second further, to the end, to the beginning",far+" "+end+" "+f.at);
  h.Click(h.Of(600),h.Middle);
  h.Until(()=>sight.Last==f.at);
  Expect(Math.Abs(f.at-600)<=2&&sight.Last==f.at,"a click goes there",f.at+" "+sight.Last);
  int sound=h.Volume,here=f.at;
  h.Turn(1);h.Turn(1);h.Turn(1);h.Turn(-1);h.Until(()=>sight.Last==f.at);
  Expect(f.at==here+2&&sight.Last==f.at&&h.Volume==sound,"the wheel over the line goes from picture to picture",here+" "+f.at+" "+sight.Last);
  for(int i=0;i<8;i++)h.Turn(-1,30);
  Expect(f.at==here,"small steps of a wheel add up",f.at);
  h.Over("mute");h.Turn(-2);int quiet=h.Volume;h.Turn(2);
  Expect(quiet==sound-10&&h.Volume==sound&&f.at==here,"elsewhere it changes the volume",sound+" "+quiet+" "+h.Volume);
  // Cutting with the scissors. Where there is a cut already, they do nothing.
  int first=f.at;h.Click("cut");string cut=h.Parts;h.Click("cut");
  Expect(cut=="0-"+first+" "+first+"-1200"&&h.Parts==cut,"the scissors cut at the mark, once",h.Parts);
  h.Click(h.Of(900),h.Middle);int second=f.at;h.Key(Keys.S);
  string three=h.Parts;Expect(three=="0-"+first+" "+first+"-"+second+" "+second+"-1200","and so does S",three);
  h.Click("out 1");string two=h.Parts;h.Rest(20);h.Click("back 1");
  Expect(two=="0-"+first+" "+second+"-1200"&&h.Parts==three,"the cross takes a piece out, the plus brings it back",two);
  h.Click("undo");string undone=h.Parts;h.Click("undo");
  Expect(undone==two&&h.Parts==three,"undo with the mouse",undone);
  h.Click(h.Of(700),h.Middle);
  h.Key(Keys.Delete);bool gone=h.Parts==two;h.Key(Keys.Control|Keys.Z);bool back=h.Parts==three;h.Key(Keys.Control|Keys.Y);
  Expect(gone&&back&&h.Parts==two,"Delete, undo, redo",h.Parts);
  // The end of a piece is moved. All of it is one step.
  h.Move(h.Of(first)+3,h.Middle);h.Down();h.Drag(h.Of(400)+3,h.Middle);
  int moved=f.at;h.Until(()=>sight.Last==moved);bool shown=sight.Last==moved;h.Up();
  Expect(Math.Abs(f.cut.Parts[0].To-400)<=2&&moved==f.cut.Parts[0].To-1&&shown,"the end of a piece follows the mouse, and its last picture is shown",h.Parts+"  "+moved);
  h.Key(Keys.Control|Keys.Z);Expect(h.Parts==two,"undo takes the whole movement back",h.Parts);
  h.Move(h.Of(second)-3,h.Middle);h.Down();h.Drag(h.Of(1199)+40,h.Middle);h.Up();
  Expect(f.cut.Parts[1].Count==1&&f.cut.Parts[1].To==1200,"one picture stays",h.Parts);
  h.Key(Keys.Control|Keys.Z);
  h.Move(h.Of(second)-3,h.Middle);h.Down();h.Drag(h.Of(100),h.Middle);h.Up();
  Expect(h.Parts=="0-"+first+" "+first+"-1200","at its neighbour it stops",h.Parts);
  h.Key(Keys.Control|Keys.Z);h.Key(Keys.Control|Keys.Z);h.Rest(5);
  // Where two pieces touch, each has its handle on its own side, and the mark between them can still be taken.
  h.Key(Keys.Home);
  h.Move(h.Of(first)-3,h.Middle);h.Down();h.Drag(h.Of(500)-3,h.Middle);h.Up();string shorter=h.Parts;h.Key(Keys.Control|Keys.Z);
  h.Move(h.Of(first)-3,h.Middle);h.Down();h.Drag(h.Of(700)-3,h.Middle);h.Up();string joint=h.Parts;int at=f.cut.Parts[0].To;h.Key(Keys.Control|Keys.Z);
  Expect(Regex.IsMatch(shorter,"^0-(499|50[01]) "+first+"-"+second+" ")&&Math.Abs(at-700)<=2&&joint=="0-"+at+" "+at+"-"+second+" "+second+"-1200"&&h.Parts==three,
   "pulled away from a cut a piece gets shorter, across it the cut moves",shorter+" | "+joint);
  h.Move(h.Of(first)+3,h.Middle);h.Down();h.Drag(h.Of(750)+3,h.Middle);h.Up();shorter=h.Parts;h.Key(Keys.Control|Keys.Z);
  Expect(Regex.IsMatch(shorter,"^0-"+first+" (749|75[01])-"+second+" ")&&h.Parts==three,"the same on the other side",shorter);
  h.Key(Keys.Home);h.Key(Keys.Down);bool there=f.at==first;
  h.Move(h.Of(first),h.Middle);h.Down();h.Drag(h.Of(800),h.Middle);h.Up();
  Expect(there&&Math.Abs(f.at-800)<=2&&h.Parts==three,"the mark is taken from between two handles",f.at);
  // I and O on the picture.
  h.Click(h.Of(100),h.Middle);int a=f.at;h.Key(Keys.I);h.Click(h.Of(500),h.Middle);int o=f.at;h.Key(Keys.O);
  Expect(f.cut.Parts[0].From==a&&f.cut.Parts[0].To==o+1,"I and O",h.Parts);
  h.Key(Keys.Home);bool begin=f.at==a;h.Key(Keys.Down);bool next=f.at==o+1;h.Key(Keys.Up);
  Expect(begin&&next&&f.at==a,"Home, Down and Up go to the cuts",f.at);
  // Playing leaves out what is missing, and Space stops. The scissors cut while it plays, and it goes on.
  string parts=h.Parts;h.Key(Keys.Home);sight.Taken();h.Key(Keys.Space);
  h.Until(()=>f.at>a+60);string old=h.Parts;h.Click("cut");string cutting=h.Parts;bool plays=((Viewer)Peek(f,"view")).Playing;
  h.Until(()=>f.at>a+200);h.Key(Keys.Space);int stood=f.at;h.Rest(30);
  var seen=sight.Taken().Select(s=>s.Number).ToList();int backwards=Enumerable.Range(1,Math.Max(0,seen.Count-1)).Count(i=>seen[i]<seen[i-1]);
  Expect(cutting!=old&&plays&&stood>a+200&&f.at==stood&&sight.Last==stood&&backwards==0,"Space plays and stops, and the scissors cut meanwhile",cutting+", "+stood+" "+f.at+" "+sight.Last+", "+backwards+" times backwards");
  h.Click("undo");
  h.Key(Keys.Escape);
  Expect(!h.Open,"Esc closes the editor");
  h.Key(Keys.E);h.Until(()=>h.Open);h.Rest(40);
  Expect(h.Open&&h.Parts==parts,"E opens it again, and the pieces are still there",h.Parts);
  sight.Owner=null;f.Close();Wait(.2);
 }
 // What is chosen for saving, and how everything looks.
 static void Choosing(){
  Canvas.Shortened=new List<string>();
  var h=Opened(Silent(600,"mp4"));var f=h.F;int sound=h.Volume;
  h.Click(h.Of(200),h.Middle);h.Click("cut");h.Click(h.Of(400),h.Middle);h.Click("cut");h.Click("out 1");
  // What is chosen for saving.
  f.quality=Quality.Original;f.mode=RateMode.Auto;h.Rest(3);
  h.Click("mode");h.Rest(25);
  Expect(h.Board.Listing&&h.Click("list1"),"the list opens");h.Rest(25);
  Expect(f.mode==RateMode.Constant&&!h.Board.Listing&&h.Board.Places.ContainsKey("megabits"),"CBR, and the field for the rate is there",f.mode+" "+f.megabits);
  h.Click("megabits");
  string parts=h.Parts;
  h.Key(Keys.D2);h.Key(Keys.NumPad5);h.Key(Keys.S);h.Key(Keys.Delete);h.Key(Keys.D4);int before=f.megabits;h.Key(Keys.Enter);
  Expect(f.megabits==24&&before!=24&&parts==h.Parts&&!h.Board.Typing,"a number is typed, and no letter does anything else",f.megabits+" "+h.Parts);
  h.Click("megabits");h.Key(Keys.D9);h.Key(Keys.Escape);
  Expect(f.megabits==24&&h.Open,"Esc leaves the number as it was",f.megabits);
  h.Click("megabits");h.Key(Keys.D9);h.Key(Keys.D9);h.Key(Keys.D9);h.Click(h.Of(300),h.Middle);
  Expect(f.megabits==400&&!h.Board.Typing,"a click elsewhere takes it, and it stays within its bounds",f.megabits);
  h.Over("megabits less");h.Down();h.Rest(110);h.Up();
  Expect(f.megabits<398&&f.megabits>360,"an arrow that is held goes on",f.megabits);
  int rate=f.megabits;h.Turn(-1);int turned=f.megabits;h.Turn(1);
  Expect(turned==rate-1&&f.megabits==rate&&h.Volume==sound,"and the wheel",f.megabits);
  h.Click("mode");h.Rest(25);h.Key(Keys.Escape);
  Expect(!h.Board.Listing&&h.Open,"Esc closes the list and not the editor");
  h.Choose("quality",1);
  Expect(f.quality==Frame.offered[1]&&f.Wanted().Codec==1,"8K is HEVC",f.quality);
  // The whole look: every hint, and every choice in the smallest window.
  Action everywhere=()=>{foreach(string place in h.Board.Places.Keys.ToList())if(h.Over(place))h.Until(()=>!String.IsNullOrEmpty((string)Peek(h.Board,"hint")),.6);h.Leave();};
  everywhere();
  h.Click("leave");h.Rest(40);everywhere();h.Click("cut");h.Rest(40);
  var keys=h.Hints.Where(s=>Regex.IsMatch(s,@"\b(Ctrl|Shift|Alt|Space|Esc|Del|Delete|Home|End|Enter|Page|F\d+)\b|\b[A-Z]\b(?!\.\d)")).ToList();
  Expect(h.Hints.Count>12&&keys.Count==0,"no hint names a key",h.Hints.Count(s=>!Regex.IsMatch(s,@"^[\d:. ]+(·.*)?$|%$"))+" hints"+(keys.Count>0?": "+String.Join(" | ",keys):""));
  f.Size=f.MinimumSize;h.Rest(5);
  for(int q=0;q<Frame.offered.Length;q++)for(int m=0;m<4;m++){f.quality=Frame.offered[q];f.mode=(RateMode)m;f.megabits=400;h.Rest(3);}
  Expect(Canvas.Shortened.Count==0,"nothing is too long, down to "+(h.Lane.Width+40).ToString("0")+" units",String.Join(" | ",Canvas.Shortened.Distinct()));
  Canvas.Shortened=null;
  sight.Owner=null;f.Close();Wait(.2);
 }
 // Saving, with the bar.
 static void Working(){
  var h=Opened(Silent(1200,"mp4"));var f=h.F;
  f.cut.Split(100);f.cut.Split(1100);f.cut.Remove(1);h.Rest(5);
  f.quality=Quality.Original;f.mode=RateMode.Auto;h.Rest();
  Func<string,string> save=name=>{
   string to=At(name);Call(f,"SaveTo",to);
   var all=new List<double>();var at=new List<double>();var watch=Stopwatch.StartNew();
   for(;(bool)Peek(f,"busy")&&watch.Elapsed.TotalSeconds<50;System.Threading.Thread.Sleep(5)){h.Draw();all.Add(f.gauge.Shown);at.Add(watch.Elapsed.TotalMilliseconds);}
   double most=0,back=0,begun=0;int still=0,longest=0;
   for(int i=0;i<all.Count&&begun==0;i++)if(all[i]>0)begun=at[i];
   for(int i=1;i<all.Count;i++){
    most=Math.Max(most,(all[i]-all[i-1])/Math.Max(1,(at[i]-at[i-1])/7));back=Math.Max(back,all[i-1]-all[i]);
    if(all[i]>.03&&all[i]<.9&&all[i]-all[i-1]<1e-6)longest=Math.Max(longest,++still);else still=0;
   }
   return watch.ElapsedMilliseconds+" ms, "+all.Count+" pictures, begins after "+begun.ToString("0")+" ms, the largest step "+(most*100).ToString("0.0")+" %, back "+(back*100).ToString("0.00")+" %, still for "+longest+", up to "+(all.Count==0?0:all[all.Count-1]*100).ToString("0")+" %, "+Peek(f,"said")+" "+Peek(f,"detail");
  };
  string words=save("a.mp4");
  Expect(File.Exists(At("a.mp4"))&&Film.Read(At("a.mp4")).Count==200&&(string)Peek(f,"said")=="Saved","a copy",words);
  f.mode=RateMode.Average;f.megabits=20;
  f.cut.Restore(300);h.Rest();
  words=save("b.mp4");
  Expect(File.Exists(At("b.mp4"))&&Film.Read(At("b.mp4")).Count==1200&&(string)Peek(f,"said")=="Saved","encoded",words);
  // While it works nothing can be changed. Esc and the button stop it, and nothing stays behind.
  f.quality=Quality.Large;f.cut.Remove(1);h.Rest();h.Click(h.Of(50),h.Middle);
  int files=Directory.GetFiles(own).Length;string parts=h.Parts;
  foreach(bool button in new[]{false,true}){
   Call(f,"SaveTo",At("c.mp4"));
   double begins=0;
   for(var w=Stopwatch.StartNew();w.Elapsed.TotalSeconds<9&&(begins==0||w.Elapsed.TotalSeconds<begins+.4);System.Threading.Thread.Sleep(5)){
    h.Draw();
    if(begins==0&&f.gauge.Shown>0)begins=w.Elapsed.TotalSeconds;
   }
   bool ran=(bool)Peek(f,"busy")&&f.gauge.Shown>0;int at=f.at;
   bool there=h.Click("cut")&&h.Click("out 0")&&h.Click("back 1")&&h.Click("undo")&&h.Click("leave")&&!h.Board.Places.ContainsKey("quality");
   h.Click(h.Of(1150),h.Middle);h.Key(Keys.S);h.Key(Keys.Delete);h.Key(Keys.Control|Keys.Z);
   Expect(there&&h.Parts==parts&&h.Open&&!h.Board.Listing&&f.at==at,"nothing is changed meanwhile",h.Parts+" "+f.at);
   f.Close();bool open=!f.IsDisposed;
   if(button)h.Click("save");else h.Key(Keys.Escape);
   h.Until(()=>!(bool)Peek(f,"busy"));
   Expect(ran&&open&&!(bool)Peek(f,"busy")&&(string)Peek(f,"said")=="Cancelled"&&Directory.GetFiles(own).Length==files&&h.Open,(button?"the button":"Esc")+" stops it, and nothing stays behind",
    "it ran "+ran+", moved after "+begins.ToString("0.0")+" s, "+Peek(f,"said")+" "+Directory.GetFiles(own).Length+" of "+files);
  }
  sight.Owner=null;f.Close();Wait(.2);
  Expect(f.IsDisposed,"then it can be closed");
 }
 // One film after the other, and what the own viewer cannot show.
 static void Changing(){
  string film=Silent(600,"mp4");
  Ask("-i quiet.mp4 -map 0 -c copy other.mkv");
  Ask("-i quiet.mp4 -map 0 -c:v libx264 -preset ultrafast -pix_fmt yuv444p -c:a copy full.mp4");
  Ask("-i quiet.mp4 -frames:v 1 photo.png");
  var h=Opened(film);var f=h.F;
  Func<string> viewer=()=>Peek(f,"view")==null?"none":Peek(f,"view")==Peek(f,"own")?"own":"VLC";
  Func<string,bool,bool> open=(name,cutter)=>{sight.Taken();Call(f,"LoadFile",At(name),cutter);Wait(4,()=>(string)Peek(f,"file")==At(name)&&(Peek(f,"view")==null||((Viewer)Peek(f,"view")).Position>400000));return (string)Peek(f,"file")==At(name);};
  Expect(viewer()=="own","a clip: "+viewer());
  // The bar without the editor: a click goes there, and it plays on.
  h.Click("leave");h.Rest(40);h.Click("play");Wait(.2);
  h.Click(h.Of(400),h.Middle);Wait(1,()=>sight.Last>=400);int from=sight.Last;Wait(.1);
  Expect(from>=398&&from<430&&sight.Last>from&&!h.Board.Places.ContainsKey("undo"),"the line of the player",from+" "+sight.Last);
  h.Move(h.Of(100),h.Middle);h.Turn(-1);
  Expect(h.Volume==80,"the wheel is the volume there",h.Volume);
  // The size of the window changes while it plays.
  int wrong=0;
  h.Click(h.Of(50),h.Middle);Wait(1,()=>sight.Last<100);
  for(int i=0;i<12;i++){f.Size=new Size(700+(i*97)%500,500+(i*61)%300);int before=sight.Last;Wait(.12);if(sight.Last<=before)wrong++;}
  Expect(wrong==0&&viewer()=="own"&&!((Viewer)Peek(f,"own")).Failed,"it plays on while the window changes its size",wrong+" times it stood still, "+sight.Last);
  open("other.mkv",false);Expect(viewer()=="VLC"&&sight.Last>20,"an mkv: "+viewer(),sight.Last);
  open("photo.png",false);Expect(viewer()=="none"&&(bool)Peek(f,"picture"),"a photo: "+viewer());
  open("quiet.mp4",false);Expect(viewer()=="own"&&sight.Last>20,"the clip again: "+viewer(),sight.Last);
  open("full.mp4",false);Expect(viewer()=="VLC"&&sight.Last>20,"4:4:4, which the card cannot decode: "+viewer(),sight.Last+" "+((Viewer)Peek(f,"other")).Position);
  // Quickly one after the other: the last one counts.
  foreach(string name in new[]{"quiet.mp4","other.mkv","quiet.mp4","photo.png","other.mkv","quiet.mp4"}){Call(f,"LoadFile",At(name),false);Wait(.03);}
  Wait(1.2);
  Expect(viewer()=="own"&&(string)Peek(f,"file")==film&&sight.Last>40,"six films in a row, the last one plays",sight.Last);
  open("other.mkv",true);Wait(3,()=>h.Open);h.Rest(20);h.Key(Keys.End);Wait(.8);
  Expect(h.Open&&f.at==599&&sight.Last>=598,"the editor with an mkv",f.at+" "+sight.Last);
  // Another film while the editor is open: it begins anew.
  h.Click(h.Of(300),h.Middle);h.Click("cut");int pieces=f.cut.Parts.Count;
  open("quiet.mp4",true);Wait(3,()=>h.Open);h.Rest(20);
  Expect(pieces==2&&h.Parts=="0-600"&&f.at==0&&sight.Last==0,"another film begins without cuts",pieces+" | "+h.Parts+" "+f.at+" "+sight.Last);
  sight.Owner=null;f.Close();Wait(.2);
 }
}
