using System;
using System.IO;
using System.Linq;
using System.Drawing;
using System.Diagnostics;
using System.Globalization;
using System.Threading;
using System.Windows.Forms;
using System.Threading.Tasks;

// The editor: the bar grows, and its line shows what stays of the film. The scissors cut where the mark is. Every piece can
// be taken out and brought back, and both of its ends can be moved.
partial class Frame {
 internal Film film;                               // null until it has been read
 internal Cut cut;                                 // what stays of the film
 internal int at;                                  // the picture on the screen
 int hot=-1;                                       // the part that has the handle below the pointer, or the one that is being moved
 bool hotEnd,pulling;
 float grip;                                       // how far away from its end the handle was taken
 int doomed=-1;                                    // the part whose cross is below the pointer
 bool reading;
 // What is chosen for saving.
 internal static readonly string[] modes={"Auto","CBR","ABR","VBR"};
 internal Quality quality=Quality.Original;
 internal RateMode mode;
 internal int megabits=160,codec;
 internal Export job;
 internal readonly Gauge gauge=new Gauge();

 // ---- opening and closing
 async void Edit(bool on){
  if(busy||on==editing||reading)return;
  if(!on){
   if(pulling)cut.Release();
   editing=pulling=sliding=false;view.Follow(null);told=-1;
   return;
  }
  if(file==null||picture)return;
  if(film==null){
   // Only MP4 has a table of its pictures. Every other film is read once from the beginning to the end.
   string path=file;reading=true;Film found=null;
   try{found=await Task.Run(()=>Film.Read(path));}
   catch(Exception ex){if(path==file)Say("This film cannot be cut",ex.Message);}
   finally{reading=false;}
   if(found==null||IsDisposed||path!=file)return;
   view.Film=film=found;hasVoice=film.Voice;
  }
  if(cut==null){cut=new Cut(film.Count);codec=Export.CodecOf(film);}
  view.Play(false);
  editing=true;idle.Restart();
  Show(film.On(place));
  if(view==other&&copying==null)Copy();
 }
 CancellationTokenSource copying;                  // a copy that our own viewer can show is being made, or it was tried
 async void Copy(){
  var stop=copying=new CancellationTokenSource();var mine=film;Film made=null;
  try{made=await Task.Run(()=>Twin.Make(mine,stop.Token));}catch(Exception){}
  if(made==null)return;                            // VLC goes on showing it
  if(IsDisposed||film!=mine||view!=other){Twin.Drop(made.Path);return;}
  bool play=view.Playing;
  if(OwnView.Can(made)){view.Close();view=own;Choose();}  // otherwise it is VLC again, and the picture that it shows can stay
  view.Twin=made;view.Film=film;view.Sound(volume,voice);view.Open(made.Path,place,play);told=-1;
 }
 void Alone(){
  if(copying!=null)copying.Cancel();
  copying=null;
  foreach(var v in new Viewer[]{own,other})if(v.Twin!=null){v.Close();Twin.Drop(v.Twin.Path);v.Twin=null;}
 }
 void Forget(){
  Alone();
  film=null;cut=null;told=hot=doomed=-1;pulling=sliding=false;at=0;
 }

 // ---- moving through the film
 // Puts this picture on the screen. Any moment inside of it will do: its beginning could be rounded into the one before.
 internal void Show(int picture,bool dragging=false){
  at=Math.Max(0,Math.Min(film.Count-1,picture));
  view.Seek(place=(film.At(at)+film.At(at+1))/2,dragging);
 }
 void Step(int by){view.Play(false);Show(at+by);}
 void Skip(double seconds){Show(film.On(film.At(at)+(long)(seconds*1000000)));}
 // To the next cut, beginning or end.
 void Jump(int way){
  var places=cut.Parts.SelectMany(p=>new[]{p.From,p.To}).Concat(new[]{0,film.Count}).Select(p=>Math.Min(p,film.Count-1)).Distinct().OrderBy(p=>p);
  var found=way<0?places.Where(p=>p<at).Reverse():places.Where(p=>p>at);
  foreach(int p in found){Show(p);break;}
 }
 int told=-1;                                      // the version of the parts that the viewer knows: it leaves out the others
 void Tell(){
  if(told==cut.Version)return;
  told=cut.Version;
  view.Follow(cut.Joined().SelectMany(p=>new[]{film.At(p.From),film.At(p.To)}).ToArray());
 }
 // The mark goes where the viewer is.
 void Skim(){
  Tell();
  at=film.On(place);
  // When everything has been played, it stands behind the last picture.
  var last=cut.Parts[cut.Parts.Count-1];
  if(at==last.To&&!view.Playing&&place<film.At(at)+2)at--;
 }
 void PlayParts(){
  if(view.Playing){view.Play(false);return;}
  Tell();
  // From the beginning, if nothing is left to be played.
  int next=cut.Next(at);
  if(next<0||next==cut.Parts.Count-1&&at>=cut.Parts[next].To-1)Show(cut.Parts[0].From);
  view.Play(true);
 }

 // ---- changes
 bool Cuttable{get{int i=cut.Where(at);return i>=0&&cut.Parts[i].From!=at;}}
 void Snip(){
  if(!cut.Split(at))return;
  snipped=at;bar.Board.Effect("snip",true,1);
 }
 void Remove(int part){
  if(cut==null||part<0||part>=cut.Parts.Count)return;  // something else can have come before a click
  var gone=cut.Parts[part];
  if(cut.Remove(part))Turn(gone,false,part==doomed);else Say("One piece has to stay",null,true);
 }
 void Restore(int picture){if(cut!=null&&cut.Restore(picture))Turn(cut.Parts[cut.Where(picture)],true);}
 int snipped;                                      // where the last cut was made
 Part turned;                                      // what was taken out or brought back last
 bool turnedOn,turnedDark;
 void Turn(Part part,bool on,bool dark=false){
  turned=part;turnedOn=on;turnedDark=dark;doomed=-1;
  for(int i=0;i<=cut.Parts.Count;i++)bar.Board.Reset("doomed "+i);
  bar.Board.Effect("turn",true,1);
 }
 // The part on the screen begins or ends here. In a gap the next one begins earlier, or the last one ends later.
 void Bound(bool end){
  int i=cut.Where(at);
  if(i<0){i=cut.Next(at);if(end)i=i<0?cut.Parts.Count-1:i-1;}
  if(i>=0)cut.Trim(i,end,end?at+1:at);
 }
 // Keys that the editor has for itself.
 bool EditKey(Keys k){
  if(bar.Board.Type(k))return true;
  if(cut==null)return false;
  switch(k){
   case Keys.Left:Step(-1);return true;
   case Keys.Right:Step(1);return true;
   case Keys.Left|Keys.Shift:Skip(-1);return true;
   case Keys.Right|Keys.Shift:Skip(1);return true;
   case Keys.Home:Show(cut.Parts[0].From);return true;
   case Keys.End:Show(cut.Parts[cut.Parts.Count-1].To-1);return true;
   case Keys.Up:Jump(-1);return true;
   case Keys.Down:Jump(1);return true;
  }
  if(busy||pulling)return false;
  switch(k){
   case Keys.S:Snip();return true;
   case Keys.Delete:case Keys.Back:Remove(cut.Where(at));return true;
   case Keys.I:Bound(false);return true;
   case Keys.O:Bound(true);return true;
   case Keys.Control|Keys.Z:cut.Undo();return true;
   case Keys.Control|Keys.Y:case Keys.Control|Keys.Shift|Keys.Z:cut.Redo();return true;
   case Keys.Control|Keys.S:Save();return true;
  }
  return false;
 }

 // ---- the line
 float X(RectangleF lane,int picture){return (float)(lane.X+lane.Width*(double)film.At(picture)/film.Length);}
 // The end of a part, or a picture, that is closest to a moment.
 int Nearest(long time){
  int n=film.On(time);
  return time-film.At(n)>film.At(n+1)-time?n+1:n;
 }
 // The handle at an end of a part stands beside it. Where the next part is too close for that, it stands on its own one.
 RectangleF Knob(Canvas c,RectangleF lane,int part,bool end){
  var parts=cut.Parts;int other=end?part+1:part-1;
  Func<int,int> pixel=n=>c.At(X(lane,n));
  int from=pixel(parts[part].From),to=pixel(parts[part].To),broad=c.At(6);
  int gap=other<0||other==parts.Count?2*broad:end?pixel(parts[other].From)-to:from-pixel(parts[other].To);
  int outside=Math.Min(broad,end?gap/2:gap-gap/2),inside=Math.Min(broad-outside,(to-from)/2);
  float over=c.Snap(5);
  return end?RectangleF.FromLTRB((to-inside)/c.Scale,lane.Y-over,(to+outside)/c.Scale,lane.Bottom+over):RectangleF.FromLTRB((from-outside)/c.Scale,lane.Y-over,(from+inside)/c.Scale,lane.Bottom+over);
 }
 // The mouse moves the mark, or the end of a part if it takes hold of a handle.
 void Pull(Board b,Touch t,RectangleF lane,RectangleF area){
  if(!pulling){
   hot=-1;float best=4.5f;                         // so far beside a handle it still reacts
   if(t.Hover&&!sliding&&Math.Abs(b.X-X(lane,at))>2)
    for(int i=0;i<cut.Parts.Count;i++)foreach(bool end in new[]{false,true}){
     var h=Knob(b.C,lane,i,end);float off=Math.Max(h.X-b.X,b.X-h.Right);
     if(h.Width>0&&off<best){best=off;hot=i;hotEnd=end;}
    }
  }
  if(t.Began){
   view.Play(false);
   pulling=hot>=0;sliding=!pulling;grip=0;
   if(pulling){cut.Hold();grip=b.X-X(lane,hotEnd?cut.Parts[hot].To:cut.Parts[hot].From);}
  }
  if(pulling||sliding){
   long time=(long)(Math.Max(0,Math.Min(1,(b.X-grip-lane.X)/lane.Width))*film.Length);int to=film.On(time);
   if(pulling){cut.Trim(hot,hotEnd,Nearest(time));to=hotEnd?cut.Parts[hot].To-1:cut.Parts[hot].From;}
   if(to!=at||t.Began)Show(to,true);
   if(!t.Held){
    if(pulling)cut.Release();
    pulling=sliding=false;Show(at);
   }
  }
  if(hot>=0)b.Pointer=Cursors.SizeWE;
  // The moments of a single piece stand below the line anyway.
  if(hot<0)b.Hint(area,Exact((long)(Math.Max(0,Math.Min(1,(b.X-lane.X)/lane.Width))*film.Length)),true);
  else if(pulling&&cut.Parts.Count>1){
   var p=cut.Parts[hot];
   b.Hint(new RectangleF(b.X-1,b.Y-1,2,2),Exact(film.At(hotEnd?p.To:p.From))+"  ·  "+Lasts(film.At(p.To)-film.At(p.From)),true);
  }
  // The wheel is exact to the picture.
  int by=b.Rolled(area);
  if(by!=0&&!busy&&!pulling&&!sliding){if((ModifierKeys&Keys.Shift)!=0)Skip(by);else Step(by);}
 }
 // What stays is lit. While the editor opens, that comes out of what has been played, which ends at `played`.
 void DrawParts(Board b,RectangleF lane,float played,float open,float light){
  var c=b.C;float d=c.Line,begin=lane.X+d,end=lane.Right-d;int before=0,all=cut.Count;
  Func<int,float> closed=n=>begin+(played-begin)*n/all;
  Func<float,float,RectangleF> piece=(from,to)=>{from=Math.Max(begin,c.Snap(from));return RectangleF.FromLTRB(from,lane.Y+d,Math.Min(end,Math.Max(from+d,c.Snap(to))),lane.Bottom-d);};
  foreach(var p in cut.Joined()){
   float from=closed(before),to=closed(before+=p.Count);
   b.Bar(piece(from+(X(lane,p.From)-from)*open,to+(X(lane,p.To)-to)*open),light);
  }
  // A piece goes out slowly when it is taken away, and gets darker as soon as the pointer is on its cross.
  float turn=b.Effect("turn",false,.22f);
  if(turn<1){
   var r=piece(X(lane,turned.From),X(lane,turned.To));
   if(turnedOn)b.Unlit(r,1-turn);else b.Bar(r,light,(1-turn)*(turnedDark?.4f:1));
  }
  for(int i=0;i<cut.Parts.Count;i++){
   float dark=b.Fade("doomed "+i,i==doomed);
   if(dark>0)b.Unlit(piece(X(lane,cut.Parts[i].From),X(lane,cut.Parts[i].To)),.6f*dark);
  }
 }
 void DrawHandles(Board b,RectangleF lane,float open){
  var c=b.C;float d=c.Line;
  for(int i=0;i<cut.Parts.Count;i++)foreach(bool end in new[]{false,true}){
   var h=Knob(c,lane,i,end);
   if(h.Width<=0)continue;
   int light=(int)(0x30*b.Fade("handle "+i+end,i==hot&&end==hotEnd));
   c.Fill(h,Skin.Dark,open);c.Gradient(Board.Inset(h,d,d),Skin.Gray(0xB4+light),Skin.Gray(0x78+light),open);
  }
 }
 // The blade leaves a light that is gone soon.
 void DrawSnip(Board b,RectangleF lane){
  var c=b.C;float cooled=b.Effect("snip",false,.35f);
  if(cooled>=1)return;
  float x=c.Snap(X(lane,snipped)),over=c.Snap(9);
  c.Fill(new RectangleF(x-c.Line,lane.Y-over,2*c.Line,lane.Height+2*over),Skin.Shade(Skin.Accent,60),(1-cooled)*(1-cooled));
 }
 static string Lasts(long us){return us<59995000?(us/1e6).ToString("0.00",CultureInfo.InvariantCulture)+" s":Exact(us);}
 // Below the line: how long every piece is, with a cross that takes it out, and in every gap a plus that brings back what was
 // there. A single piece has the moments of its ends instead.
 void DrawPieces(Board b,RectangleF lane){
  var c=b.C;var parts=cut.Parts;float line=lane.Bottom+7,low=lane.X-9,high=lane.Right+9;
  if(parts.Count==1){
   long start=film.At(parts[0].From),end=film.At(parts[0].To);
   string[] words={Exact(start),Lasts(end-start),Exact(end)};
   float w0=c.Measure(words[0],10),w1=c.Measure(words[1],10),w2=c.Measure(words[2],10),from=X(lane,parts[0].From),to=X(lane,parts[0].To);
   float middle=Math.Max(low+w0+12,Math.Min(high-w2-12-w1,(from+to-w1)/2));
   c.Write(words[1],new RectangleF(middle,line,w1+2,13),10,Skin.Text);
   c.Write(words[0],new RectangleF(Math.Max(low,Math.Min(from-w0/2,middle-12-w0)),line,w0+2,13),10,Skin.Dim);
   c.Write(words[2],new RectangleF(Math.Min(high-w2,Math.Max(to-w2/2,middle+w1+12)),line,w2+2,13),10,Skin.Dim);
   return;
  }
  const float sign=14;
  int here=cut.Where(at);
  var taken=new RectangleF(-99,line,0,13);         // where the cross of the piece below the mark is: it comes first
  doomed=-1;
  foreach(bool first in new[]{true,false})for(int i=0;i<parts.Count;i++){
   if(first!=(i==here))continue;
   int index=i;float from=X(lane,parts[i].From),to=X(lane,parts[i].To),room=to-from;
   string words=Lasts(film.At(parts[i].To)-film.At(parts[i].From));
   float wide=c.Measure(words,10);
   if(wide+2+sign>room)wide=-2;                    // only the cross
   if(room<sign&&!first)continue;
   var r=new RectangleF(Math.Max(low,Math.Min(high-wide-2-sign,(from+to-wide-2-sign)/2)),line,wide+2+sign,13);
   if(first)taken=r;else if(r.IntersectsWith(taken))continue;
   if(wide>0)c.Write(words,new RectangleF(r.X,r.Y,wide+2,13),10,Skin.Text);
   var cross=new RectangleF(r.Right-sign,line,sign,14);
   if(b.Sign("out "+i,cross,'\uE711',9,"Remove",!busy))b.Later(()=>Remove(index));
   if(!busy&&!sliding&&!pulling&&cross.Contains(b.X,b.Y))doomed=i;
  }
  for(int i=0;i<=parts.Count;i++){
   int from=i==0?0:parts[i-1].To,to=i==parts.Count?film.Count:parts[i].From;
   var plus=new RectangleF((X(lane,from)+X(lane,to)-sign)/2,line,sign,14);
   if(X(lane,to)-X(lane,from)<sign||plus.IntersectsWith(taken))continue;
   if(b.Sign("back "+i,plus,'\uE710',9,"Bring back",!busy))b.Later(()=>Restore(from));
  }
 }

 // ---- saving
 internal Order Wanted(){
  return new Order{Film=film,Parts=cut.Joined(),Quality=quality,Mode=quality==Quality.Discord?RateMode.Auto:mode,Codec=quality==Quality.Large?1:codec,Megabits=megabits,Voice=voice};
 }
 internal static readonly Quality[] offered=Tools.Nvidia?new[]{Quality.Original,Quality.Large,Quality.Small,Quality.Discord}:new[]{Quality.Original,Quality.Small,Quality.Discord};
 static string Called(Quality q){return q==Quality.Original?"Original":q==Quality.Large?"8K (YouTube)":q==Quality.Small?"1080p 60 FPS":"10 MB (Discord)";}
 void DrawExport(Board b,RectangleF g){
  var c=b.C;
  b.Group(g,"Export");
  float x=g.X+17,y=g.Y+25,right=g.Right-17;
  if(b.Button("save",new RectangleF(right-=96,y-12,96,24),busy?"Cancel":"Save"))b.Later(Save);
  // The choices make room for the bar and come back when it is done.
  float work=b.Fade("saving",busy,140);
  var area=RectangleF.FromLTRB(g.X+4,y-16,right-6,y+16);
  if(work<1)c.Veil(area,1-work,()=>{b.Passive|=busy;DrawChoices(b,x,y,right-14);b.Passive=false;});
  if(work>0)c.Veil(area,work,()=>{
   double part=gauge.Shown;
   string left=gauge.Left<0?"":Time((long)Math.Ceiling(gauge.Left)*1000000)+" left";
   float room=74;
   b.Meter(new RectangleF(x,y-3.5f,right-x-20-room,7),(float)part,(int)(part*100)+"%",0,gauge.Waiting?1:(float)part);
   c.Write(left,new RectangleF(right-14-room,y-10,room,19),11,Skin.Dim,false,Side.Right);
  });
 }
 void DrawChoices(Board b,float x,float y,float right){
  var c=b.C;
  var names=offered.Select(Called).ToArray();
  quality=offered[b.Drop("quality",new RectangleF(x,y-10,134,20),names,Math.Max(0,Array.IndexOf(offered,quality)))];
  x+=142;
  if(quality==Quality.Large)b.Drop("codec",new RectangleF(x,y-10,74,20),Export.Codecs,1,false);
  else codec=b.Drop("codec",new RectangleF(x,y-10,74,20),Export.Codecs,codec);
  b.Hint(new RectangleF(x,y-10,74,20),"H.264 plays everywhere. HEVC and AV1 make smaller files.");
  x+=82;
  var old=mode;
  if(quality==Quality.Discord)b.Drop("mode",new RectangleF(x,y-10,62,20),modes,0,false);
  else mode=(RateMode)b.Drop("mode",new RectangleF(x,y-10,62,20),modes,(int)mode);
  b.Hint(new RectangleF(x,y-10,62,20),"Auto keeps the quality of the film and copies it if possible.\nCBR: always the same rate\nABR: this rate on average\nVBR: up to this rate, less while little moves");
  x+=70;
  var order=Wanted();
  if(old==RateMode.Auto&&mode!=RateMode.Auto){var auto=Wanted();auto.Mode=RateMode.Auto;megabits=Math.Max(1,(int)Math.Round(Export.Expected(auto)));}
  if(order.Mode!=RateMode.Auto){
   megabits=b.Number("megabits",new RectangleF(x,y-10,58,20),megabits,1,400);
   b.Hint(new RectangleF(x,y-10,58,20),"Mbit/s");
   x+=66;
  }
  // How long the result is, if the line above does not say that, and how large.
  double seconds=Export.Seconds(order),size=(Export.Expected(order)+(film.Sound?.2:0))*seconds/8;
  string words=cut.Parts.Count>1?Lasts((long)(seconds*1000000)):"";
  if(quality!=Quality.Discord)words+=(words==""?"":"  ·  ")+Weight(size);
  if(words!=""&&c.Measure(words,12)<=right-x)c.Write(words,new RectangleF(x,y-10,right-x,19),12,Skin.Text,false,Side.Right);
 }
 static string Weight(double megabytes){return megabytes<1000?megabytes.ToString(megabytes<10?"0.0":"0",CultureInfo.InvariantCulture)+" MB":(megabytes/1000).ToString("0.0",CultureInfo.InvariantCulture)+" GB";}
 // A name that does not exist yet.
 static string Free(string path){
  string folder=Path.GetDirectoryName(path),name=Path.GetFileNameWithoutExtension(path)+"-edit";
  for(int i=1;;i++){string made=name+(i>1?" "+i:"")+".mp4";if(!File.Exists(Path.Combine(folder,made)))return made;}
 }
 void Save(){
  if(busy){if(job!=null)job.Stop();return;}
  if(cut==null)return;
  view.Play(false);
  using(var d=new SaveFileDialog{Filter="MP4|*.mp4",InitialDirectory=Path.GetDirectoryName(file),FileName=Free(file)}){
   if(d.ShowDialog()!=DialogResult.OK||Same(d.FileName))return;
   if(!d.FileName.EndsWith(".mp4",StringComparison.OrdinalIgnoreCase)){Say("The name must end in .mp4");return;}
   SaveTo(d.FileName);
  }
 }
 async void SaveTo(string target){
  var order=Wanted();order.Target=target;
  job=new Export(order);gauge.Begin(job);busy=true;
  try{
   await Task.Run((Action)job.Make);
   gauge.Finish();await Task.Delay(220);            // the bar shall be seen to arrive
   Saved(target);
  }catch(OperationCanceledException){Say("Cancelled",null,false);}
  catch(Exception ex){Say("The film was not saved",ex.Message);}
  finally{busy=false;job=null;}
 }
}
// How far a piece of work is. ffmpeg tells it ten times a second, and in between the bar goes on at the speed it had.
sealed class Gauge {
 readonly Stopwatch clock=new Stopwatch();
 Export job;
 double told,toldAt,speed,last,begun;
 public double Shown{get;private set;}
 public double Left{get;private set;}              // seconds, below zero while nobody knows
 bool over;
 public bool Waiting{get{return told==0&&!over;}}  // nothing is done yet: the programs are still getting ready
 public void Begin(Export work){job=work;over=false;clock.Restart();told=toldAt=speed=last=begun=Shown=0;Left=-1;}
 public void Finish(){over=true;}
 // Called for every picture. True while it moves.
 public bool Beat(){
  if(job==null)return false;
  Beat(job.Done,clock.Elapsed.TotalSeconds);
  return true;
 }
 internal void Beat(double done,double now){
  double step=Math.Max(0,Math.Min(.1,now-last));last=now;
  if(over){Shown+=(1-Shown)*(1-Math.Exp(-22*step));if(Shown>.995)Shown=1;Left=0;return;}
  if(done<told){told=done;toldAt=begun=now;speed=0;}  // another attempt
  else if(done>told){
   if(told==0&&begun==0)begun=toldAt;
   double fresh=(done-told)/Math.Max(.02,now-toldAt);
   speed=speed==0?fresh:speed+(fresh-speed)*Math.Min(1,(now-toldAt)*2);
   told=done;toldAt=now;
  }
  double goal=Math.Min(1,told+speed*Math.Min(.4,now-toldAt));
  Shown+=(goal-Shown)*(1-Math.Exp(-9*step));
  double left=speed>0?(1-told)/speed-(now-toldAt):-1;
  // The rest of the time is only worth something after a moment, and it counts down evenly.
  if(now<1||left<0)Left=now<1?-1:Math.Max(0,Left);
  else Left=Left<0?left:Left-step+(left-Left)*Math.Min(1,1.5*step);
 }
}
