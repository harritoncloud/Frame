using System;
using System.IO;
using System.Text;
using System.Linq;
using System.Threading;
using System.Diagnostics;
using System.Globalization;
using System.Windows.Forms;
using System.Threading.Tasks;
using System.Collections.Generic;

// The programs beside this one that do the heavy work: ffmpeg, and the overlay with its encoder and its filter.
static class Tools {
 public const string Ffmpeg="ffmpeg.exe",Overlay="FrameOverlay.exe";
 // Only errors, and no guessing: it would take a long way from a key frame for a fault of the clock in the film.
 public const string Quiet="-nostdin -hide_banner -v error -dts_delta_threshold 1e9 ";
 public static string Folder=Application.StartupPath;
 public static bool Nvidia{get{return File.Exists(Path.Combine(Folder,Overlay))&&File.Exists(Path.Combine(Environment.SystemDirectory,"nvEncodeAPI64.dll"));}}
 // They start in the folder of the film, so that its name is enough.
 public static Process Begin(string name,string args,string film,bool input=false,bool soon=false){
  var p=new Process{StartInfo=new ProcessStartInfo(Path.Combine(Folder,name),args){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=Path.GetDirectoryName(film),
   RedirectStandardInput=input,RedirectStandardOutput=true,RedirectStandardError=true,StandardErrorEncoding=Encoding.UTF8}};
  p.Start();
  if(!soon)try{p.PriorityClass=ProcessPriorityClass.BelowNormal;}catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){}  // it can be over already
  return p;
 }
 public static void Kill(Process p){try{p.Kill();}catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){}}
}
enum Quality {Original,Large,Small,Discord}
enum RateMode {Auto,Constant,Average,Variable}
// What is to be made of a film.
sealed class Order {
 public Film Film;
 public Part[] Parts;                              // none of them touches another
 public string Target;
 public Quality Quality;
 public RateMode Mode;
 public int Codec,Megabits;                        // Megabits only count if the mode is not Auto
 public bool Voice=true;
 public bool Slow;                                 // the card could not read the film
 public int Pictures{get{return Parts.Sum(p=>p.Count);}}
 // ffmpeg needs very long for AV1 if the processor has to read it.
 public bool ByCard{get{return !Slow&&(Film.Kind=="av01"||Film.Kind=="av1")&&Tools.Nvidia;}}
}
sealed class Export {
 public static readonly string[] Codecs={"H.264","HEVC","AV1"};
 static readonly CultureInfo plain=CultureInfo.InvariantCulture;
 static readonly bool[] gpuFailed=new bool[3];
 sealed class Hopeless:IOException {public Hopeless(string words):base(words){}}   // nothing else needs to be tried
 readonly Order order;
 readonly Film film;
 readonly object gate=new object();
 readonly List<Process> running=new List<Process>();
 bool stopped;
 int finished,all=1;
 public bool Copied{get;private set;}              // the pictures were not encoded again
 public Export(Order order){this.order=order;film=order.Film;}
 public double Done{get{return Math.Min(1,Volatile.Read(ref finished)/(double)Volatile.Read(ref all));}}
 public void Stop(){lock(gate){stopped=true;foreach(var p in running)Tools.Kill(p);}}

 // ---- what the result is like
 struct Pace {
  public int Rate,Part;
  public double Speed{get{return Rate/(double)Part;}}
  public override string ToString(){return Rate+"/"+Part;}
 }
 // Pictures a second in the result.
 static Pace Of(Order o){
  var f=o.Film;double most=o.Quality==Quality.Original?1000:60.01;
  if(o.Quality==Quality.Discord){int rate=Budget(o,0);most=rate>3500?60.01:rate>350?30.01:20.01;}
  if(f.Speed<=most)return new Pace{Rate=f.Rate,Part=f.Part};
  // Every second or third picture, if that is enough: the rest of them is not evenly spaced then.
  for(int by=2;by<9;by++)if(f.Speed/by<=most&&f.Speed/by>most*.9)return new Pace{Rate=f.Rate,Part=f.Part*by};
  return new Pace{Rate=(int)most,Part=1};
 }
 public static double Seconds(Order o){return Shown(o)*(double)o.Film.Part/o.Film.Rate;}
 // How many pictures the parts have at the rate of the film. An uneven one gets the rest of them.
 static int Shown(Order o){return o.Parts.Sum(p=>Shown(o.Film,p));}
 static int Shown(Film f,Part p){return f.Even?p.Count:Math.Max(1,(int)Math.Round((f.At(p.To)-f.At(p.From))*f.Speed/1e6));}
 static double Worth(string kind){
  switch(kind){
   case "hvc1":case "hev1":case "hevc":return .75;
   case "av01":case "av1":return .65;
   case "vp09":case "vp9":return .75;
   case "avc1":case "avc3":case "h264":return 1;
  }
  return 1.5;
 }
 static readonly double[] worth={1,.75,.65};
 // The bit rate that keeps what is in the film, in Mbit/s.
 static double Enough(Order o){
  double pixels=(double)o.Film.Width*o.Film.Height*o.Film.Speed/1e6,same=o.Film.Megabits/Worth(o.Film.Kind)*worth[o.Codec];
  double least=Math.Min(2*same,.11*pixels*worth[o.Codec]),most=Math.Max(least,.5*pixels*worth[o.Codec]);
  return Math.Max(1,Math.Min(400,Math.Min(most,Math.Max(least,1.2*same))));
 }
 // The rate of the video that is to be expected.
 public static double Expected(Order o){
  if(o.Quality==Quality.Discord)return Budget(o,0)/1000.0;
  if(o.Mode!=RateMode.Auto)return o.Megabits;
  return o.Quality==Quality.Large?240:o.Quality==Quality.Small?5:Direct(o)?o.Film.Megabits:Enough(o);
 }
 // Clips of the overlay can be cut anywhere without encoding them again.
 static bool Direct(Order o){return o.Quality==Quality.Original&&o.Mode==RateMode.Auto&&o.Film.Straight&&o.Film.Even&&Same(o)&&Tools.Nvidia;}
 static bool Same(Order o){return Math.Abs(Worth(o.Film.Kind)-worth[o.Codec])<.001&&o.Film.Kind!="vp09"&&o.Film.Kind!="vp9";}
 // The codec that a film has, if this program can write it.
 public static int CodecOf(Film f){double w=Worth(f.Kind);return w==.65?2:w==.75&&!f.Kind.StartsWith("vp")?1:0;}

 // ---- the words for ffmpeg
 static string Time(long us){return Film.Seconds(Math.Max(0,us));}
 static string Name(Film f){return "\""+(Path.GetFileName(f.Path).StartsWith("-")?".\\":"")+Path.GetFileName(f.Path)+"\"";}
 // Parts that are close to each other are read in one go: where such a stretch begins and ends, as numbers of parts. Each
 // stretch opens the film again, and that takes memory, so of very many parts only those furthest apart are read by themselves.
 static List<int[]> Stretches(Order o,Func<Part,Part,bool> near){
  var f=o.Film;var p=o.Parts;int most=o.ByCard?6:(int)Math.Max(8,Math.Min(100,4e8/((double)f.Width*f.Height)));
  var begins=Enumerable.Range(1,p.Length-1).Where(i=>!near(p[i-1],p[i])).OrderByDescending(i=>f.At(p[i].From)-f.At(p[i-1].To)).Take(most-1).Concat(new[]{0}).OrderBy(i=>i).ToList();
  return begins.Select((b,i)=>new[]{b,i+1<begins.Count?begins[i+1]:p.Length}).ToList();
 }
 // The same stream once for each part of a stretch.
 static void Share(StringBuilder graph,string stream,string how,string name,int from,int to){
  graph.Append((graph.Length>0?";":"")+stream+how+(to-from>1?(how==""?"":",")+(name=="v"?"split=":"asplit=")+(to-from):how==""?"null":""));
  for(int i=from;i<to;i++)graph.Append("["+name+i+"]");
 }
 // The pictures of all parts one after the other, evenly spaced: [joined]
 static int Pictures(Order o,StringBuilder inputs,StringBuilder graph){
  var f=o.Film;int n=o.Parts.Length,input=0;
  // To get to a part, it is decoded from the key frame in front of it: then it can just as well go on from the part before.
  foreach(var s in Stretches(o,(a,b)=>f.Loose||f.KeyBefore(b.From)<=a.To)){
   var way=Film.Way.To(f,o.Parts[s[0]].From);
   if(o.ByCard)inputs.Append("-hwaccel cuda ");
   // Some do not know their time at first, after a jump, and would end too early.
   inputs.Append(way.Jump+"-t "+Time(f.At(o.Parts[s[1]-1].To)-way.From+(f.Loose||f.Adrift?5000000:200000))+" -i "+Name(f)+" ");
   Share(graph,"["+input+++":v:0]","","v",s[0],s[1]);
   for(int i=s[0];i<s[1];i++){
    var p=o.Parts[i];
    graph.Append(";[v"+i+"]"+way.Trim(p.From,p.To));
    if(!f.Even)graph.Append(",setpts=PTS-STARTPTS,fps="+f.Rate+"/"+f.Part+":start_time=0,tpad=stop_mode=clone:stop="+Shown(f,p)+",trim=end_frame="+Shown(f,p));
    graph.Append(n>1?"[p"+i+"]":",");
   }
  }
  if(n>1){graph.Append(";");for(int i=0;i<n;i++)graph.Append("[p"+i+"]");graph.Append("concat=n="+n+":v=1:a=0,");}
  graph.Append("settb="+f.Part+"/"+f.Rate+",setpts=N");
  var pace=Of(o);
  if(pace.Rate!=f.Rate||pace.Part!=f.Part){
   if(pace.Rate==f.Rate&&pace.Part%f.Part==0)graph.Append(",select='not(mod(n,"+pace.Part/f.Part+"))',settb="+pace.Part+"/"+pace.Rate+",setpts=N");
   else graph.Append(",fps="+pace);
  }
  graph.Append(",fps="+pace+f.Tint);
  return input;
 }
 // The sound that belongs to them: [sound]. Every part is as long as its pictures to the sample, and so short a fade at a
 // joint that nobody hears it takes away the click. The first packet after a jump is never right, so each begins earlier.
 static void Sound(Order o,int input,StringBuilder inputs,StringBuilder graph){
  var f=o.Film;int n=o.Parts.Length,shown=0;long done=0;
  foreach(var s in Stretches(o,(a,b)=>f.Adrift||f.At(b.From)-f.At(a.To)<1000000)){
   long begin=f.At(o.Parts[s[0]].From)-250000,zero;
   if(begin<Film.Shy||begin<=f.At(0)||f.Adrift)begin=0;  // in front of the first picture, some jump to it instead
   inputs.Append(f.Jump(begin,true,out zero)+"-t "+Time(f.At(o.Parts[s[1]-1].To)-begin+200000)+" -i "+Name(f)+" ");
   Share(graph,"["+input+++":a:"+(o.Voice||!f.Voice?0:1)+"]",Film.Later(zero-begin)+"aresample=48000:async=1:first_pts=0:min_comp=0.00001","a",s[0],s[1]);
   for(int i=s[0];i<s[1];i++){
    var p=o.Parts[i];
    shown+=Shown(f,p);
    long end=(long)Math.Round(shown*48000.0*f.Part/f.Rate),samples=end-done,fade=Math.Min(192,samples/2);
    done=end;
    // The sound can be over before the pictures are. Then all of it is silence, and that has no times of its own.
    graph.Append(";[a"+i+"]atrim=start="+Time(f.At(p.From)-begin)+",apad=whole_len="+samples+",asetpts=N,atrim=end_sample="+samples);
    if(i>0)graph.Append(",afade=t=in:ss=0:ns="+fade);
    if(i<n-1)graph.Append(",afade=t=out:ss="+(samples-fade)+":ns="+fade);
    graph.Append(n>1?"[s"+i+"]":"[sound]");
   }
  }
  if(n==1)return;
  graph.Append(";");
  for(int i=0;i<n;i++)graph.Append("[s"+i+"]");
  graph.Append("concat=n="+n+":v=0:a=1[sound]");
 }
 const string head=Tools.Quiet+"-progress pipe:1 -stats_period 0.1 ";
 static string Tail(Order o,string file,int audio,bool front){
  return (o.Film.Sound?"-map \"[sound]\" -c:a aac -ac 2 -b:a "+audio+"k ":"-an ")+(front?"-movflags +faststart ":"")+"-n \""+file+"\"";
 }
 static string Graph(StringBuilder graph){return graph.Length==0?"":"-filter_complex \""+graph+"\" ";}
 // Bits a second for a file of 10 MB, in thousands. The rest is for the sound and the container.
 static int Budget(Order o,int attempt){
  double budget=75200/Math.Max(.1,Seconds(o));
  return (int)Math.Min(16000,(budget-Speech(o))*Math.Pow(.78,attempt));
 }
 static int Speech(Order o){double budget=75200/Math.Max(.1,Seconds(o));return !o.Film.Sound?0:budget>900?96:budget>350?64:32;}
 static string Encoder(Order o,bool gpu,int attempt){
  double pace=Of(o).Speed;
  // At rates like these, pictures between pictures make nothing better, and the worst of them worse.
  string made=gpu?new[]{"h264_nvenc","hevc_nvenc","av1_nvenc"}[o.Codec]+" -preset p4 -tune hq"+(o.Quality==Quality.Original?" -bf 0":""):new[]{"libx264 -preset fast","libx265 -preset fast","libaom-av1 -cpu-used 8 -row-mt 1"}[o.Codec];
  Func<double,string> k=v=>((long)Math.Round(v*1000)).ToString(plain)+"k";
  double rate=o.Megabits;var mode=o.Mode;
  if(o.Quality==Quality.Discord){
   int budget=Budget(o,attempt);
   if(budget<48)throw new Hopeless("Select a shorter clip to fit 10 MB.");
   string all=budget+"k";
   made+=(gpu?" -rc vbr":"")+" -b:v "+all+" -maxrate "+all+" -bufsize "+all;
  }else if(mode==RateMode.Constant)made+=(gpu?" -rc cbr":"")+" -b:v "+k(rate)+" -minrate "+k(rate)+" -maxrate "+k(rate)+" -bufsize "+k(rate);
  else if(mode==RateMode.Average)made+=(gpu?" -rc vbr":"")+" -b:v "+k(rate)+" -maxrate "+k(2.5*rate)+" -bufsize "+k(2.5*rate);
  else if(mode==RateMode.Variable)made+=gpu?" -rc vbr -qmin "+(o.Codec==2?60:15)+" -b:v "+k(rate)+" -maxrate "+k(1.5*rate)+" -bufsize "+k(1.5*rate):" -crf 16 -maxrate "+k(1.5*rate)+" -bufsize "+k(1.5*rate);
  else if(o.Quality==Quality.Small)made+=gpu?" -rc vbr -cq 31 -b:v 0 -maxrate 5M -bufsize 10M":" -crf 23"+(o.Codec==2?" -b:v 0":"");
  else{rate=Enough(o);made+=(gpu?" -rc vbr":"")+" -b:v "+k(rate)+" -maxrate "+k(1.5*rate)+" -bufsize "+k(2*rate);}
  made+=" -g "+Math.Max(1,(int)Math.Round(2*pace));
  return made+(o.Codec==1?" -tag:v hvc1":"")+" ";
 }
 static string Shape(Order o){
  if(o.Quality==Quality.Small)return "scale=1920:1080:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=bicubic+accurate_rnd,pad=1920:1080:(ow-iw)/2:(oh-ih)/2,setsar=1";
  if(o.Quality!=Quality.Discord)return "pad=ceil(iw/2)*2:ceil(ih/2)*2";
  int rate=Budget(o,0),height=rate>3500?1080:rate>1200?720:rate>500?480:rate>200?360:240;
  return "scale=-2:'min("+height+",trunc(ih/2)*2)':flags=bicubic+accurate_rnd";
 }
 // Decodes the parts and encodes them again.
 public static string Encode(Order o,string file,bool gpu,int attempt=0){
  var inputs=new StringBuilder();var graph=new StringBuilder();
  int n=Pictures(o,inputs,graph);
  graph.Append(","+Shape(o)+"[pictures]");
  if(o.Film.Sound)Sound(o,n,inputs,graph);
  return head+inputs+Graph(graph)+"-map \"[pictures]\" -c:v "+Encoder(o,gpu,attempt)+"-pix_fmt yuv420p "+
   Tail(o,file,o.Quality==Quality.Discord?Speech(o):192,o.Quality!=Quality.Original||Expected(o)*Seconds(o)<1600);
 }
 // Puts pictures that are finished into the file, together with the sound.
 static string Join(Order o,string file,int codec){
  // It shall not wait for more pictures to find out their rate: that is told in front of them.
  var inputs=new StringBuilder("-fpsprobesize 0 -f ivf "+(codec==1?"-c:v hevc ":"")+"-i pipe:0 ");var graph=new StringBuilder();
  if(o.Film.Sound)Sound(o,1,inputs,graph);
  return head+inputs+Graph(graph)+"-map 0:v:0 -c:v copy "+(codec==1?"-tag:v hvc1 ":"")+Tail(o,file,192,Expected(o)*Seconds(o)<1600);
 }
 static string Whole(Order o,string file){
  return head+"-i "+Name(o.Film)+" -map 0:v:0 -map 0:a:"+(o.Voice||!o.Film.Voice?0:1)+"? -c copy -movflags +faststart -n \""+file+"\"";
 }
 // YouTube makes smaller versions of every film. If it came in 8K, they are all made by the better one of its encoders, that
 // in 1440p, too, which most people see. And what gets lost there can be told beforehand: encoders of the card that are as
 // coarse lose nearly the same. The film goes through three of them, and half of what they lose on average is added to it.
 // One would not do, because each also makes faults of its own, and in the mean those are small. A second round with three
 // more made nothing better on YouTube. The overlay makes the result a little crisper and enlarges it.
 internal static readonly string[] coarse={"26 -bf 0","27 -bf 2","28 -bf 4"};
 static bool few;                                  // the card does not take so many encoders at a time
 static string[][] Large(Order o,string file,bool ahead){
  var f=o.Film;var pace=Of(o);
  bool tall=f.Height>f.Width;
  double by=Math.Min((tall?4320.0:7680)/f.Width,(tall?7680.0:4320)/f.Height);
  // A third of the full size is what the filter was made for. A larger film keeps its size.
  Func<double,int> even=v=>Math.Max(2,(int)Math.Round(v/2)*2);
  int thirdW=even(f.Width*by/3),thirdH=even(f.Height*by/3),toW=3*thirdW,toH=3*thirdH,w=thirdW,h=thirdH;
  if(f.Width>thirdW){w=Math.Min(toW,even(f.Width));h=Math.Min(toH,even(f.Height));}
  bool same=w==f.Width&&h==f.Height;
  var inputs=new StringBuilder();var graph=new StringBuilder();
  Pictures(o,inputs,graph);
  // Nothing happens here to a film that has this size and these colours.
  graph.Append(",scale="+w+":"+h+":out_color_matrix=bt709:out_range=tv:flags=lanczos+accurate_rnd,format=yuv420p");
  string loop="";bool small=w<=1.5*thirdW;           // nobody has looked yet at what is best for larger ones
  if(ahead&&small){
   const double share=.5;int n=coarse.Length;
   Func<Func<int,string>,string> each=words=>String.Concat(Enumerable.Range(0,n).Select(words));
   // The pictures go to the card only once for all encoders. That and decoders with one thread halve the memory.
   graph.Append(",split[film][up];[up]hwupload_cuda,split="+n+each(i=>"[to"+i+"]"));
   // The film, and that share of the difference between it and the mean of what the encoders made of it.
   loop=each(i=>"-map \"[to"+i+"]\" -c:v h264_nvenc -preset p1 -rc constqp -g 300 -qp "+coarse[i]+" -f null - ")+each(i=>"-threads 1 -dec "+i+":0 ")+
    "-filter_complex \"[film]"+each(i=>"[dec:"+i+"]")+"mix="+(n+1)+":scale=1:weights='"+(1+share).ToString(plain)+each(i=>" "+(-share/n).ToString(plain))+"'[pictures]\" ";
  }else graph.Append("[pictures]");
  string control=o.Mode==RateMode.Constant?" cbr":o.Mode==RateMode.Variable?" vbr":"";
  return new[]{
   new[]{Tools.Ffmpeg,Tools.Quiet+inputs+Graph(graph)+loop+"-map \"[pictures]\" -f rawvideo -pix_fmt yuv420p pipe:1"},
   new[]{Tools.Overlay,"--enlarge "+w+"x"+h+" "+toW+"x"+toH+" "+pace+" "+(int)Math.Round(Expected(o))+(small?" crisp":"")+(f.Premiere&&same?" premiere":"")+control},
   new[]{Tools.Ffmpeg,Join(o,file,1)}};
 }
 public static string[][] Cut(Order o,string file){
  return new[]{
   new[]{Tools.Overlay,"--cut "+Name(o.Film)+" "+String.Join(",",o.Parts.Select(p=>p.From+"-"+p.To))},
   new[]{Tools.Ffmpeg,Join(o,file,o.Codec)}};
 }

 // ---- the work
 // Windows takes 32767 characters. A graph that is too long for that waits in a file.
 static string Short(string args,List<string> notes){
  const string word="-filter_complex \"";
  int at=args.IndexOf(word),from=at+word.Length;
  if(args.Length<32000||at<0)return args;
  int to=args.IndexOf('"',from);string note=Path.GetTempFileName();
  notes.Add(note);File.WriteAllText(note,args.Substring(from,to-from));
  return args.Substring(0,at)+"-/filter_complex \""+note+args.Substring(to);
 }
 // Runs programs that hand their pictures to the next one. Returns what the first of them that failed had to say, or null.
 string Run(int pictures,out int code,params string[][] chain){
  Volatile.Write(ref finished,0);Volatile.Write(ref all,Math.Max(1,pictures));
  int n=chain.Length;var at=new Process[n];var words=new Task<string>[n];var cut=new bool[n];var notes=new List<string>();
  try{
   lock(gate){
    if(stopped)throw new OperationCanceledException();
    for(int i=0;i<n;i++){at[i]=Tools.Begin(chain[i][0],Short(chain[i][1],notes),film.Path,i>0);running.Add(at[i]);}
   }
   for(int i=0;i<n;i++)words[i]=at[i].StandardError.ReadToEndAsync();
   var pumps=Enumerable.Range(0,n-1).Select(i=>Task.Factory.StartNew(()=>{
    if(Pump(at[i].StandardOutput.BaseStream,at[i+1].StandardInput.BaseStream))return;
    cut[i]=true;Tools.Kill(at[i]);                 // the next one does not listen any more
   },TaskCreationOptions.LongRunning)).ToArray();
   for(string line;(line=at[n-1].StandardOutput.ReadLine())!=null;){
    int shown;
    if(line.StartsWith("frame=")&&int.TryParse(line.Substring(6),out shown))Volatile.Write(ref finished,shown);
   }
   Task.WaitAll(pumps);
   foreach(var p in at)p.WaitForExit();
   lock(gate)if(stopped)throw new OperationCanceledException();
   code=0;
   for(int i=0;i<n;i++)if(at[i].ExitCode!=0&&!cut[i]){code=at[i].ExitCode;return words[i].Result.Trim();}
   return null;
  }catch{
   foreach(var p in at)if(p!=null)Tools.Kill(p);    // one of them did not start
   throw;
  }finally{
   lock(gate)running.Clear();
   foreach(var p in at)if(p!=null)p.Dispose();
   foreach(string note in notes)File.Delete(note);
  }
 }
 static bool Pump(Stream from,Stream to){
  var room=new byte[1<<20];
  try{
   for(int n;(n=from.Read(room,0,room.Length))>0;)to.Write(room,0,n);
   to.Close();
   return true;
  }catch(IOException){try{to.Close();}catch(IOException){}return false;}
 }
 // Blocks until the file is there. Throws if it cannot be made, OperationCanceledException if it was stopped.
 public void Make(){
  string tmp=Path.Combine(Path.GetDirectoryName(order.Target),Guid.NewGuid().ToString("N")+".mp4");
  try{
   if(!Copy(tmp))for(bool again=true;again;){
    File.Delete(tmp);
    again=order.ByCard;
    try{
     if(order.Quality==Quality.Large)Larger(tmp);else Anew(tmp);
     if(!again||Film.Read(tmp).Count>=Result-2)again=false;
    }catch(Hopeless){throw;}
    catch(IOException){if(!again)throw;}
    order.Slow=again;                              // once more, and the processor reads it
   }
   if(File.Exists(order.Target))File.Replace(tmp,order.Target,null);else File.Move(tmp,order.Target);
  }finally{
   try{File.Delete(tmp);}catch(IOException){}catch(UnauthorizedAccessException){}
  }
 }
 int Result{get{return Math.Max(1,(int)Math.Round(Shown(order)*Of(order).Speed/film.Speed));}}
 // Without encoding, if that gives exactly the pictures that were asked for.
 bool Copy(string tmp){
  bool whole=order.Parts.Length==1&&order.Parts[0].From==0&&order.Parts[0].To==film.Count;
  if(order.Quality!=Quality.Original||order.Mode!=RateMode.Auto||!Same(order)||!whole&&!Direct(order))return false;
  int code;
  if(Run(order.Pictures,out code,whole?new[]{new[]{Tools.Ffmpeg,Whole(order,tmp)}}:Cut(order,tmp))!=null||code!=0)return false;
  try{Copied=Film.Read(tmp).Count==order.Pictures;}catch(IOException){}
  return Copied;
 }
 void Need(params string[][] chain){
  int code;string words=Run(Result,out code,chain);
  if(words!=null)throw new IOException(words.Length==0?"The video could not be encoded.":words.Substring(0,Math.Min(400,words.Length)));
 }
 void Larger(string tmp){
  if(!few)try{Need(Large(order,tmp,true));return;}
  catch(IOException){
   if(Volatile.Read(ref finished)>0)throw;
   File.Delete(tmp);                               // it did not even begin
  }
  Need(Large(order,tmp,false));
  few=true;
 }
 void Anew(string tmp){
  bool gpu=!gpuFailed[order.Codec];
  for(int attempt=0;;){
   if(gpu){
    int code;string words=Run(Result,out code,new[]{Tools.Ffmpeg,Encode(order,tmp,true,attempt)});
    if(words!=null){
     if(words.Contains("No space left"))throw new Hopeless("There is no space left on the disk.");
     gpu=false;File.Delete(tmp);continue;           // the processor takes over
    }
   }else{
    Need(new[]{Tools.Ffmpeg,Encode(order,tmp,false,attempt)});
    gpuFailed[order.Codec]=true;
   }
   if(order.Quality!=Quality.Discord||new FileInfo(tmp).Length<10000000)return;
   if(attempt++>=3)throw new Hopeless("Select a shorter clip to fit 10 MB.");
   File.Delete(tmp);
  }
 }
}
