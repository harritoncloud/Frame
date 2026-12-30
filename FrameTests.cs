using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Diagnostics;
using System.Globalization;
using System.Threading.Tasks;
using System.Collections.Generic;
using System.Runtime.InteropServices;

// Console checks of the player and its editor. They show no window and make no sound.
static partial class Tests {
 static int bad;
 static readonly string root=Path.GetFullPath(Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"..")),own=Path.Combine(root,@"deps\checks",Process.GetCurrentProcess().Id.ToString());
 static void Expect(bool good,string what,object more=null){
  if(!good)bad++;
  Console.WriteLine((good?"   ok  ":" BAD   ")+what+(more==null?"":"  "+more));
 }
 static string At(string name){return Path.Combine(own,name);}
 static byte[] Ask(string args,byte[] input=null){
  using(var p=Tools.Begin(Tools.Ffmpeg,"-hide_banner -v error -y "+args,At("x"),true)){
   var errors=p.StandardError.ReadToEndAsync();var all=new MemoryStream();
   var writer=Task.Run(()=>{try{if(input!=null)p.StandardInput.BaseStream.Write(input,0,input.Length);p.StandardInput.Close();}catch(IOException){}});
   p.StandardOutput.BaseStream.CopyTo(all);
   p.WaitForExit();writer.Wait();
   if(p.ExitCode!=0)throw new IOException(args+"\n"+errors.Result);
   return all.ToArray();
  }
 }

 // ---- a film in which every picture carries its number, with a sound in which every moment is different
 const int W=320,H=176;
 static byte[] Numbered(int count,int first=0){
  var all=new byte[count*W*H*3/2];
  for(int n=0;n<count;n++){
   int at=n*W*H*3/2;
   for(int y=0;y<H;y++)for(int x=0;x<W;x++){
    int bit=x/20;                                  // 16 columns, the lower half has them the other way round
    all[at+y*W+x]=(byte)(((first+n)>>bit&1)!=0==(y<H/2)?200:50);
   }
   for(int i=W*H;i<W*H*3/2;i++)all[at+i]=128;
  }
  return all;
 }
 static bool recorded;                             // the checks of the overlay write twelve digits, without the lower half
 static int[] Numbers(string file){
  var raw=Ask("-i \""+file+"\" -map 0:v:0 -fps_mode passthrough -vf scale="+W+":"+H+":flags=area -f rawvideo -pix_fmt gray pipe:1");
  var made=new int[raw.Length/(W*H)];
  for(int n=0;n<made.Length;n++)for(int bit=0;bit<(recorded?12:16);bit++){
   int upper=0,lower=0;
   for(int y=20;y<60;y+=8)for(int x=6;x<14;x+=2){upper+=raw[n*W*H+y*W+bit*20+x];lower+=recorded?128:raw[n*W*H+(y+H/2)*W+bit*20+x];}
   if(upper>lower)made[n]|=1<<bit;
  }
  return made;
 }
 static string Record(string name,int codec,int count){
  using(var p=Process.Start(new ProcessStartInfo(Path.Combine(root,@"deps\overlay\tests.exe"),"film-make \""+At(name)+"\" "+codec+" "+count){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true})){
   string words=p.StandardOutput.ReadToEnd();p.WaitForExit();
   if(p.ExitCode!=0)throw new IOException(words);
  }
  recorded=true;
  return At(name);
 }
 // Noise without high notes, so that AAC keeps its shape.
 static byte[] Noise(double seconds){
  int n=(int)(seconds*48000);var random=new Random(7);var all=new byte[n*4];
  double a=0,b=0;
  for(int i=0;i<n;i++){
   a+=(random.NextDouble()*2-1-a)*.25;b+=(a-b)*.25;
   short v=(short)Math.Max(-32000,Math.Min(32000,b*60000));
   for(int c=0;c<2;c++){all[i*4+2*c]=(byte)v;all[i*4+2*c+1]=(byte)(v>>8);}
  }
  return all;
 }
 static float[] Sound(string file,int track=0){  // the film must have one
  string words;
  using(var p=Tools.Begin(Tools.Ffmpeg,"-hide_banner -i \""+file+"\"",At("x"))){words=p.StandardError.ReadToEnd();p.WaitForExit();}
  int at=words.IndexOf(", start: ");string begins=at<0?"0":words.Substring(at+9).Split(',')[0];
  var raw=Ask("-copyts -i \""+file+"\" -map 0:a:"+track+" -af asetpts=PTS-("+begins+")/TB,aresample=48000:async=1:first_pts=0 -ac 1 -f f32le pipe:1");
  var all=new float[raw.Length/4];Buffer.BlockCopy(raw,0,all,0,all.Length*4);
  return all;
 }
 static string Make(string name,int count,string rate,string video,string more="",bool sound=true){
  string file=At(name);
  File.WriteAllBytes(At("v.yuv"),Numbered(count));
  var parts=rate.Split('/');double seconds=count/double.Parse(parts[0])*(parts.Length>1?double.Parse(parts[1]):1);
  if(sound)File.WriteAllBytes(At("a.pcm"),Noise(seconds));
  Ask("-f rawvideo -pix_fmt yuv420p -s "+W+"x"+H+" -r "+rate+" -i v.yuv "+(sound?"-f s16le -ar 48000 -ac 2 -i a.pcm ":"")+"-map 0:v "+(sound?"-map 1:a -c:a aac -b:a 256k ":"")+"-c:v "+video+" "+more+" \""+file+"\"");
  return file;
 }

 // ---- what is in a film
 // The table of an mp4 has to say the same as reading the whole file. Returns what is different.
 static string Different(Film film,string file){
  var other=(Film)typeof(Film).GetMethod("Listed",System.Reflection.BindingFlags.Static|System.Reflection.BindingFlags.NonPublic).Invoke(null,new object[]{file,CancellationToken.None});
  // ffmpeg also calls some a key frame that only look like it: nothing says that the pictures after them can do without earlier ones.
  if(film.Count!=other.Count||film.Times.Zip(other.Times,(a,b)=>Math.Abs(a-b)).Any(d=>d>600)||film.Key.Zip(other.Key,(a,b)=>a&&!b).Any(b=>b))
   return film.Count+" "+other.Count+"  "+String.Join(" ",film.Times.Take(6))+"  |  "+String.Join(" ",other.Times.Take(6))+"  keys "+film.Key.Count(k=>k)+" "+other.Key.Count(k=>k);
  if(film.Width!=other.Width||film.Height!=other.Height)return film.Width+"x"+film.Height+" "+other.Width+"x"+other.Height;
  if(film.Sound!=other.Sound||film.Straight!=other.Straight)return "sound "+film.Sound+" "+other.Sound+", straight "+film.Straight+" "+other.Straight;
  return Math.Abs(film.Length-other.Length)<1500?null:"length "+film.Length+" "+other.Length;
 }
 static void Index(){
  Make("b.mp4",600,"30","libx264 -preset veryfast -bf 3 -g 60");
  Make("even.mp4",600,"120","libx264 -preset veryfast -bf 0 -g 240");
  Make("ntsc.mkv",500,"60000/1001","libx264 -preset veryfast -bf 2");
  Make("silent.webm",60,"25","libvpx-vp9 -deadline realtime -cpu-used 8","",false);
  Ask("-ss 3.21 -i b.mp4 -t 8 -c copy cut.mp4");                    // begins between two key frames
  Ask("-i b.mp4 -itsoffset 0.35 -i b.mp4 -map 1:v -map 0:a -c copy late.mp4");
  Ask("-i even.mp4 -vf select='not(eq(mod(n,7),3))+lt(n,50)' -fps_mode passthrough -c:v libx264 -preset veryfast -bf 0 -c:a copy uneven.mp4");
  Ask("-display_rotation 90 -i b.mp4 -c copy turned.mp4");
  Ask("-i b.mp4 -c copy -movflags frag_keyframe+empty_moov pieces.mp4");
  Ask("-i b.mp4 -c copy old.mov");
  foreach(string name in new[]{"b.mp4","even.mp4","ntsc.mkv","silent.webm","cut.mp4","late.mp4","uneven.mp4","turned.mp4","pieces.mp4","old.mov"}){
   var watch=Stopwatch.StartNew();
   var film=Film.Read(At(name));double took=watch.Elapsed.TotalMilliseconds;
   string different=Different(film,At(name));
   Expect(different==null,name,String.Format("{0} pictures, {1:0.###} a second, {2}x{3} {4}, even {5}, straight {6}, sound {7}, first {8}, {9:0.00} Mbit/s, {10:0.0} ms",film.Count,film.Speed,film.Width,film.Height,film.Kind,film.Even,film.Straight,film.Sound,film.Times[0],film.Megabits,took));
   if(different!=null)Console.WriteLine("   "+different);
  }
  Func<string,Film> read=n=>Film.Read(At(n));
  Expect(read("b.mp4").Rate==30&&read("even.mp4").Rate==120&&read("ntsc.mkv").Rate==60000&&read("ntsc.mkv").Part==1001&&read("silent.webm").Rate==25,"rates");
  Expect(!read("uneven.mp4").Even&&read("uneven.mp4").Rate==120,"an uneven film has the rate of most of its pictures",read("uneven.mp4").Speed);
  Expect(read("turned.mp4").Width==H&&read("turned.mp4").Height==W,"a turned film");
  bool failed=false;
  File.WriteAllText(At("no.mp4"),"this is no film");
  try{read("no.mp4");}catch(IOException e){failed=true;Console.WriteLine("         "+e.Message);}
  Expect(failed,"a file without pictures is refused");
  Ask("-i b.mp4 -c copy one.ts");
  using(var two=File.Create(At("two.ts")))for(int i=0;i<2;i++){var one=File.ReadAllBytes(At("one.ts"));two.Write(one,0,one.Length);}
  Expect(read("one.ts").Count==600,"a stream");
  failed=false;
  try{read("two.ts");}catch(IOException e){failed=true;Console.WriteLine("         "+e.Message);}
  Expect(failed,"two streams put together are refused");
 }

 // ---- the parts
 static void Parts(){
  var cut=new Cut(1000);
  Expect(cut.Count==1000&&cut.Joined().Length==1,"everything stays at first");
  cut.Split(250);cut.Split(750);
  Expect(cut.Parts.Count==3&&cut.Joined().Length==1&&cut.Count==1000,"two splits leave everything there");
  Expect(!cut.Split(250),"nothing is split twice");
  cut.Remove(1);
  Expect(cut.Count==500&&cut.Joined().Length==2&&cut.Where(500)==-1&&cut.Next(500)==1,"the middle is gone");
  cut.Undo();Expect(cut.Count==1000&&cut.Parts.Count==3,"undo");
  cut.Redo();Expect(cut.Count==500,"redo");
  cut.Hold();for(int i=0;i<80;i++)cut.Trim(0,true,250+i);cut.Release();
  Expect(cut.Parts[0].To==329,"an end is moved");
  cut.Undo();Expect(cut.Parts[0].To==250,"and one step takes the whole movement back");
  Expect(cut.CanUndo&&cut.Trim(0,true,5000)&&cut.Parts[0].To==750,"it stops at its neighbour");
  cut.Undo();cut.Restore(400);Expect(cut.Parts.Count==3&&cut.Where(400)==1&&cut.Count==1000,"what is missing comes back");
  // Both sides of a cut. Pulled to its own side a piece gets shorter, to the other one the cut moves along.
  Func<string> pieces=()=>String.Join(" ",cut.Parts.Select(p=>p.From+"-"+p.To));
  cut.Hold();cut.Trim(0,true,200);string shorter=pieces();cut.Trim(0,true,300);string longer=pieces();cut.Trim(0,true,5000);string most=pieces();cut.Release();
  Expect(shorter=="0-200 250-750 750-1000"&&longer=="0-300 300-750 750-1000"&&most=="0-749 749-750 750-1000","the end of a piece at a cut",shorter+" | "+longer+" | "+most);
  cut.Undo();cut.Hold();cut.Trim(2,false,800);shorter=pieces();cut.Trim(2,false,700);longer=pieces();cut.Trim(2,false,-9);most=pieces();cut.Trim(2,false,750);cut.Release();
  Expect(shorter=="0-250 250-750 800-1000"&&longer=="0-250 250-700 700-1000"&&most=="0-250 250-251 251-1000","and its beginning",shorter+" | "+longer+" | "+most);
  Expect(pieces()=="0-250 250-750 750-1000"&&cut.CanRedo,"back where it was, nothing has changed",pieces());
  // Whatever is done, the parts stay in order and inside the film.
  var random=new Random(3);bool good=true;long steps=0;
  for(int round=0;round<300;round++){
   int all=random.Next(1,60);var c=new Cut(all);
   for(int i=0;i<200;i++,steps++){
    int at=random.Next(-2,all+3),which=random.Next(-1,c.Parts.Count+1);
    switch(random.Next(7)){
     case 0:c.Split(at);break;
     case 1:c.Remove(which);break;
     case 2:c.Restore(at);break;
     case 3:c.Trim(which,random.Next(2)==0,at);break;
     case 4:c.Undo();break;
     case 5:c.Redo();break;
     case 6:c.Hold();for(int k=0;k<4;k++)c.Trim(which,random.Next(2)==0,random.Next(all+1));c.Release();break;
    }
    int end=0;
    foreach(var p in c.Parts){good&=p.From>=end&&p.To>p.From&&p.To<=all;end=p.To;}
    var joined=c.Joined();
    good&=c.Parts.Count>0&&c.Count==joined.Sum(p=>p.Count)&&joined.Length<=c.Parts.Count;
    for(int k=1;k<joined.Length;k++)good&=joined[k].From>joined[k-1].To;
   }
  }
  Expect(good,"any changes",steps+" steps");
 }

 // ---- saving
 // The pictures and the sound of a result, compared with those of the film.
 static void Compare(Order o,string what,double took,bool copied){
  var f=o.Film;var got=Numbers(o.Target);
  var made=Film.Read(o.Target);
  double step=made.Count>1?f.Speed/made.Speed:1;   // one picture alone has no speed
  var names=Numbers(f.Path);var wanted=new List<int>();
  if(f.Even||copied)foreach(var p in o.Parts)for(int n=p.From;n<p.To;n++)wanted.Add(names[n]);
  else foreach(var p in o.Parts){
   int n=Math.Max(1,(int)Math.Round((f.At(p.To)-f.At(p.From))*f.Speed/1e6));
   for(int i=0;i<n;i++)wanted.Add(names[Math.Min(p.To-1,f.On(f.At(p.From)+(long)((i+.5)*1e6/f.Speed)))]);
  }
  // Pictures that are not evenly spaced can come one step earlier or later.
  // Some MPEG streams give two pictures the same time. Then nobody can tell them apart.
  Func<int,int,bool> same=(a,b)=>a==b||f.Loose&&Math.Abs(a-b)<2;
  int loose=copied||f.Even&&Math.Abs(step-Math.Round(step))<.01?0:(int)Math.Ceiling(step/2),wrong=0,count=loose==0?(int)Math.Ceiling(wanted.Count/Math.Round(step)):(int)Math.Round(wanted.Count/step);
  for(int i=0;i<got.Length;i++){
   int at=(int)Math.Round(i*step);
   if(!Enumerable.Range(at-loose,1+2*loose).Any(k=>k>=0&&k<wanted.Count&&same(wanted[k],got[i]))&&wrong++<5)Console.WriteLine("   picture "+i+" is "+got[i]+", wanted "+(at<wanted.Count?wanted[at]:-1));
  }
  Expect(Math.Abs(got.Length-count)<=loose&&wrong==0&&(made.Even||copied&&!f.Even),what,String.Format("{0} pictures of {1}, {2} wrong, {3:0.##} a second, {4}, {5:0.0} s, {6:0.0} MB",
   got.Length,count,wrong,made.Speed,copied?"copied":"encoded",took,new FileInfo(o.Target).Length/1e6));
  if(!f.Sound){Expect(!made.Sound,"   and no sound");return;}
  var before=Sound(f.Path,o.Voice||!f.Voice?0:1);var after=Sound(o.Target);
  double start=0;int worst=0;double weakest=1;
  foreach(var p in o.Parts){
   double seconds=copied&&!f.Even?f.Length/1e6:f.Even?p.Count/f.Speed:Math.Max(1,Math.Round((f.At(p.To)-f.At(p.From))*f.Speed/1e6))/f.Speed;
   int from=(int)Math.Round(f.At(p.From)*.048),to=(int)Math.Round(start*48000),n=(int)(seconds*48000);
   // Near both joints: where does the sound fit best?
   foreach(int at in new[]{400,Math.Max(400,n-4400)}){
    int size=Math.Min(4000,n-at-300);
    if(size<800||from+at+size+200>before.Length)continue;
    // Where the sound sets in, a few bits a second are not enough to compare anything.
    Func<int,double> loud=i=>{double all=0;for(int k=from+at+i;k<from+at+i+size/8;k++)all+=before[k]*before[k];return all;};
    if(Math.Min(loud(0),loud(size-size/8))<.01*Math.Max(loud(0),loud(size-size/8)))continue;
    int best=0;double most=-1;
    for(int by=-150;by<=150;by++){
     double ab=0,aa=0,bb=0;
     for(int i=0;i<size;i++){int k=to+at+i+by;if(k<0||k>=after.Length)continue;double a=before[from+at+i],b=after[k];ab+=a*b;aa+=a*a;bb+=b*b;}
     if(by==-150&&aa<.001){most=bb<.0004*size?1:0;break;}  // silence, but for what coding brings from its surroundings
     double like=ab/Math.Sqrt(aa*bb+1e-9);
     if(like>most){most=like;best=by;}
    }
    if(most<.9)Console.WriteLine("   the sound of "+p.From+"-"+p.To+" is like it to "+most.ToString("0.000")+" at "+at+" of "+n+", "+best+" off");
    worst=Math.Max(worst,Math.Abs(best));weakest=Math.Min(weakest,most);
   }
   start+=seconds;
  }
  // Some files know their times only to a thousandth of a second.
  if(weakest<.9||worst>72)Saved(f.Path);
  Expect(worst<=(new[]{".mkv",".webm",".flv",".wmv"}.Contains(Path.GetExtension(f.Path))?72:1)&&weakest>.9,"   and its sound",String.Format("{0} samples off at most, likeness {1:0.000}, {2:0.000} s of {3:0.000} s",worst,weakest,after.Length/48000.0,start));
 }
 static void Save(string file,Quality quality,int codec,string parts,string what,RateMode mode=RateMode.Auto,int megabits=0,bool? copied=null,bool voice=true){
  var film=Film.Read(file);
  var o=new Order{Film=film,Quality=quality,Codec=codec,Mode=mode,Megabits=megabits,Voice=voice,Target=At("result.mp4"),
   Parts=parts.Split(' ').Select(s=>{var two=s.Split('-');return new Part(int.Parse(two[0]),two[1]=="end"?film.Count:int.Parse(two[1]));}).ToArray()};
  File.Delete(o.Target);
  var export=new Export(o);var watch=Stopwatch.StartNew();
  export.Make();
  Compare(o,what,watch.Elapsed.TotalSeconds,export.Copied);
  if(copied!=null)Expect(export.Copied==copied,copied.Value?"   without encoding":"   encoded");
 }
 static void Saving(int part){
  string even=Make("even.mp4",1200,"120","libx264 -preset veryfast -bf 0 -g 240"),b=Make("b.mp4",300,"30","libx264 -preset veryfast -bf 3 -g 60");
  if(part==0){
   Save(even,Quality.Original,0,"0-end","the whole film",copied:true);
   Save(even,Quality.Original,0,"100-400 901-1200","two parts");
   Save(even,Quality.Original,1,"7-8 200-203 500-777 1100-1101","four parts, some of them tiny, HEVC");
   Save(even,Quality.Original,2,"333-999","one part, AV1");
  }
  if(part==1){
   Save(b,Quality.Original,0,"10-55 120-181 299-300","pictures that refer to later ones");
   Save(even,Quality.Small,0,"13-313 600-900","1080p with 60 a second");
   Save(even,Quality.Discord,0,"0-600 700-1000","10 MB");
   Ask("-i even.mp4 -vf select='not(eq(mod(n,7),3))+lt(n,50)' -fps_mode passthrough -c:v libx264 -preset veryfast -bf 0 -c:a copy uneven.mp4");
   Save(At("uneven.mp4"),Quality.Original,0,"20-300 500-901","an uneven film");
  }
  if(part==2){
   Ask("-i b.mp4 -itsoffset 0.35 -i b.mp4 -map 1:v -map 0:a -c copy late.mp4");
   Save(At("late.mp4"),Quality.Original,1,"0-60 150-200","a film whose sound begins first");
   Ask("-i b.mp4 -an -c copy silent.mp4");
   Save(At("silent.mp4"),Quality.Original,0,"30-90 200-250","a film without sound");
   Make("ntsc.mkv",300,"60000/1001","libx264 -preset veryfast -bf 2");
   Save(At("ntsc.mkv"),Quality.Original,0,"11-100 170-290","59.94 a second");
   Make("fast.mp4",432,"144","libx264 -preset veryfast -bf 2");
   Save(At("fast.mp4"),Quality.Small,0,"5-205 300-400","144 a second into 60");
   Make("full.mp4",90,"30","libaom-av1 -cpu-used 8 -row-mt 1 -pix_fmt yuv444p");
   Save(At("full.mp4"),Quality.Original,1,"5-50 60-90","AV1 that the card cannot read");
  }
  if(part==3){
   Save(even,Quality.Large,1,"100-160 901-960","8K for YouTube");Late();
   double stronger=Detail();
   string last=Export.coarse[2];Export.coarse[2]="28 -bf 99";  // as if the card did not take so many encoders
   Save(even,Quality.Large,1,"100-160","8K without them");
   stronger/=Detail();
   Expect(stronger>1.05&&stronger<1.2,"they add what YouTube is going to lose",stronger.ToString("0.000")+" times the detail");
   Export.coarse[2]=last;
  }
 }
 // How much stronger the detail is in 8K, once YouTube has made the picture smaller again.
 static double Detail(){
  if(!File.Exists(At("fine.mp4")))Ask("-f lavfi -i mandelbrot=s=2560x1440:r=60:end_scale=.1 -frames:v 20 -vf format=yuv420p -c:v libx264 -preset veryfast -qp 4 -bf 0 fine.mp4");
  var film=Film.Read(At("fine.mp4"));
  var o=new Order{Film=film,Quality=Quality.Large,Codec=1,Target=At("large.mp4"),Parts=new[]{new Part(0,film.Count)}};
  File.Delete(o.Target);new Export(o).Make();
  var sums=new[]{"fine.mp4","large.mp4"}.Select(name=>{
   var raw=Ask("-i "+name+" -vf scale=2560:1440:flags=bicubic+accurate_rnd:param0=0:param1=.5 -f rawvideo -pix_fmt gray pipe:1");double sum=0;
   for(int i=1;i<raw.Length;i++)sum+=Math.Abs(raw[i]-raw[i-1]);
   return sum;
  }).ToArray();
  return sums[1]/sums[0];
 }
 // On a busy computer the program that takes the pictures in 8K can fall behind, also when only the last ones are missing.
 static void Late(){
  const int count=3;                               // so few that all of them are still inside when the work ends
  var noise=new byte[count*2560*1440*3/2];new Random(1).NextBytes(noise);
  using(var p=Tools.Begin(Tools.Overlay,"--enlarge 2560x1440 7680x4320 60/1 100",At("x"),true)){
   var errors=p.StandardError.ReadToEndAsync();var all=new MemoryStream();
   p.StandardInput.BaseStream.Write(noise,0,noise.Length);p.StandardInput.Close();
   Thread.Sleep(5500);
   p.StandardOutput.BaseStream.CopyTo(all);p.WaitForExit();
   var made=all.ToArray();int came=0;
   for(int at=32;at+12<=made.Length;at+=12+BitConverter.ToInt32(made,at))came++;
   Expect(p.ExitCode==0&&came==count,"and it waits for a slow program",came+" "+errors.Result);
  }
 }

 // Clips of the overlay are cut without encoding them again.
 static void Direct(int codec){
  string file=Record("clip.mp4",codec,1200);
  var film=Film.Read(file);
  Expect(film.Voice&&film.Straight&&film.Even&&film.Speed==120&&Export.CodecOf(film)==codec,"a clip of the overlay",film.Kind+", keys at "+String.Join(" ",Enumerable.Range(0,film.Count).Where(i=>film.Key[i])));
  Save(file,Quality.Original,codec,"37-100 130-250 251-252 360-500 1100-1200","five parts",copied:true);
  Save(file,Quality.Original,codec,"0-450 900-1101","the voice is left out",copied:true,voice:false);
  Save(file,Quality.Original,codec,"0-end","all of it",copied:true);
  Save(file,Quality.Original,(codec+1)%3,"100-300 1000-1200","with another codec",copied:false);
  Save(file,Quality.Original,codec,"100-300 1000-1200","with a rate of its own",RateMode.Constant,30,false);
 }

 // ---- the editor without a window
 static readonly System.Reflection.BindingFlags any=System.Reflection.BindingFlags.Instance|System.Reflection.BindingFlags.Static|System.Reflection.BindingFlags.NonPublic|System.Reflection.BindingFlags.Public;
 static void Put(object o,string name,object value){o.GetType().GetField(name,any).SetValue(o,value);}
 static object Peek(object o,string name){return o.GetType().GetField(name,any).GetValue(o);}
 static object Call(object o,string name,params object[] with){return o.GetType().GetMethod(name,any).Invoke(o,with);}
 // Shows nothing, for the bar alone.
 sealed class Blind:Viewer {
  public override void Open(string path,long from,bool play){}
  public override void Close(){}
  public override void Play(bool on){Playing=on;}
  public override void Seek(long to,bool dragging){Position=to;}
  public override void Follow(long[] ends){}
  public override void Sound(int volume,bool voice){}
  public override void Beat(){}
  public override void Dispose(){}
 }
 // A player with a film in its editor. Nothing plays, and there is no window: `draw` makes the next picture of its bar.
 static Frame Editor(string file,float units,float scale,out Board board,out Canvas canvas,out Action draw){
  Kept.File=At("player.ini");
  var frame=new Frame(new string[0]);var film=Film.Read(file);var bar=(Layer)Peek(frame,"bar");
  Put(frame,"file",file);Put(frame,"view",new Blind());Put(frame,"hasVoice",film.Voice);Put(frame,"reveal",true);Put(frame,"editing",true);Put(frame,"scale",scale);
  frame.film=film;frame.cut=new Cut(film.Count);frame.codec=Export.CodecOf(film);
  var paint=(Action<Board>)Delegate.CreateDelegate(typeof(Action<Board>),frame,"DrawBar");
  var b=board=bar.Board;var c=canvas=bar.Canvas=new Canvas((int)(units*scale),(int)(262*scale),scale);
  draw=()=>{b.Draw(c,paint);foreach(var task in b.Tasks())task();};
  return frame;
 }
 // Draws until nothing moves.
 static void Settle(Board board,Action draw,int most=400){
  for(int i=0;i<most;i++){draw();if(i>3&&!board.Moving)break;Thread.Sleep(8);}
 }
 static void Keep(Canvas c,string file){
  using(var picture=new System.Drawing.Bitmap(c.Width,c.Height,System.Drawing.Imaging.PixelFormat.Format32bppPArgb)){
   var data=picture.LockBits(new System.Drawing.Rectangle(0,0,c.Width,c.Height),System.Drawing.Imaging.ImageLockMode.WriteOnly,System.Drawing.Imaging.PixelFormat.Format32bppPArgb);
   System.Runtime.InteropServices.Marshal.Copy(c.Pixels,0,data.Scan0,c.Pixels.Length);
   picture.UnlockBits(data);picture.Save(file);
  }
 }
 // For a person: how the editor looks. Takes a film and a folder for the pictures.
 static void Pictures(string file,string to){
  Directory.CreateDirectory(to);
  Board b;Canvas c;Action draw;var f=Editor(file,720,1.1667f,out b,out c,out draw);int n=f.film.Count,number=0;
  Action<string> keep=name=>{Settle(b,draw);Keep(c,Path.Combine(to,(++number).ToString("00")+"-"+name+".png"));};
  Action<string,float,float> over=(place,x,y)=>{var r=b.Places[place];b.Move(r.X+r.Width*x,r.Y+r.Height*y);};
  Put(f,"editing",false);f.at=n/5;Put(f,"place",f.film.At(f.at));keep("closed");
  Put(f,"editing",true);
  // It opens.
  for(int i=0;i<4;i++){for(var w=Stopwatch.StartNew();w.ElapsedMilliseconds<(i==0?70:35);Thread.Sleep(2))draw();Keep(c,Path.Combine(to,"02-opening-"+i+".png"));}
  number=2;keep("open");
  f.at=n/4;over("cut",.5f,.5f);keep("scissors");
  Call(f,"Snip");for(int i=0;i<2;i++){Thread.Sleep(50);draw();Keep(c,Path.Combine(to,"05-snip-"+i+".png"));}
  number=5;keep("first-cut");
  f.at=3*n/4;Call(f,"Snip");keep("second-cut");
  over("out 1",.5f,.5f);Settle(b,draw);Thread.Sleep(450);keep("cross");
  Call(f,"Remove",1);Thread.Sleep(60);draw();Keep(c,Path.Combine(to,"09-removing.png"));
  number=9;b.Leave();keep("removed");
  var lane=b.Places["time"];b.Move(lane.X+9+(lane.Width-18)*.25f+4,lane.Y+12);keep("handle");
  b.Press(true);draw();b.Move(lane.X+9+(lane.Width-18)*.31f+4,lane.Y+12);b.Press(false);b.Press(true);keep("pulling");b.Press(false);b.Leave();Settle(b,draw);
  f.mode=RateMode.Constant;f.megabits=160;keep("cbr");
  over("quality",.3f,.5f);b.Press(true);draw();b.Press(false);Settle(b,draw);var q=b.Places["quality"];b.Move(q.X+20,q.Y-30);keep("list");
  b.CloseList();b.Leave();f.mode=RateMode.Auto;Put(f,"busy",true);
  for(int i=0;i<200;i++)f.gauge.Beat(.0021*i,i*.02);
  keep("saving");Put(f,"busy",false);
  foreach(double part in new[]{.04,.06,.075,.08,.3,.33,.5,.505,.51,.6,.62,.9,.97})f.cut.Split((int)(part*n));
  for(int i=f.cut.Parts.Count-1;i>=0;i-=3)f.cut.Remove(i);
  f.at=(int)(.507*n);keep("many");
  f.Dispose();
  f=Editor(file,574,1.1667f,out b,out c,out draw);f.cut.Split(n/2);f.at=n/2;f.mode=RateMode.Variable;keep("narrow");
 }

 // ---- a place where they disturb nobody
 [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]
 struct Beginning {public int Size;public string None,Desktop,Title;public int X,Y,W,H,Wide,High,Fill,Flags;public short Show,More;public IntPtr Rest,In,Out,Error;}
 [StructLayout(LayoutKind.Sequential)] struct Begun {public IntPtr Process,Thread;public int Id,ThreadId;}
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr CreateDesktopW(string name,IntPtr device,IntPtr mode,int flags,uint rights,IntPtr security);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool CreateProcessW(string program,StringBuilder line,IntPtr a,IntPtr b,bool inherit,int flags,IntPtr environment,string folder,ref Beginning how,out Begun begun);
 [DllImport("kernel32.dll")] static extern IntPtr CreateJobObjectW(IntPtr security,IntPtr name);
 [DllImport("kernel32.dll")] static extern bool SetInformationJobObject(IntPtr job,int kind,int[] limits,int size);
 [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job,IntPtr process);
 [DllImport("kernel32.dll")] static extern int ResumeThread(IntPtr thread);
 [DllImport("kernel32.dll")] static extern int WaitForSingleObject(IntPtr what,int ms);
 [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process,out int code);
 [DllImport("kernel32.dll")] static extern IntPtr GetStdHandle(int which);
 [DllImport("kernel32.dll")] static extern IntPtr GetCommandLineW();
 // Starts this program once more, on a desktop that nobody ever sees. No window there can come to the front or take the
 // keyboard away from a game, whatever it does. All that it starts ends with this one.
 static int Apart(){
  Environment.SetEnvironmentVariable("FRAME_APART","1");
  if(CreateDesktopW("Frame checks",IntPtr.Zero,IntPtr.Zero,0,0x10000000,IntPtr.Zero)==IntPtr.Zero)throw new System.ComponentModel.Win32Exception();
  var how=new Beginning{Size=Marshal.SizeOf(typeof(Beginning)),Desktop=@"WinSta0\Frame checks",Flags=0x100,In=GetStdHandle(-10),Out=GetStdHandle(-11),Error=GetStdHandle(-12)};Begun begun;
  if(!CreateProcessW(null,new StringBuilder(Marshal.PtrToStringUni(GetCommandLineW())),IntPtr.Zero,IntPtr.Zero,true,0x08000004,IntPtr.Zero,null,ref how,out begun))throw new System.ComponentModel.Win32Exception();
  var job=CreateJobObjectW(IntPtr.Zero,IntPtr.Zero);var limits=new int[36];limits[4]=0x2000;  // they end when nobody holds it any more
  SetInformationJobObject(job,9,limits,144);AssignProcessToJobObject(job,begun.Process);
  ResumeThread(begun.Thread);WaitForSingleObject(begun.Process,-1);
  int code;GetExitCodeProcess(begun.Process,out code);
  return code;
 }

 [STAThread]
 static int Main(string[] args){
  if(Environment.GetEnvironmentVariable("FRAME_APART")==null)return Apart();
  Tools.Folder=Path.Combine(root,"bin");SetDllDirectory(Tools.Folder);
  CultureInfo.DefaultThreadCurrentCulture=CultureInfo.InvariantCulture;Thread.CurrentThread.CurrentCulture=CultureInfo.InvariantCulture;
  Console.OutputEncoding=Encoding.UTF8;
  Directory.CreateDirectory(own);
  // Whoever uses the computer comes first, and their settings and their log stay as they are.
  Process.GetCurrentProcess().PriorityClass=ProcessPriorityClass.BelowNormal;
  Environment.SetEnvironmentVariable("FRAME_DATA",own);
  // As in the player itself, what follows an await runs on this thread again.
  System.Windows.Forms.WindowsFormsSynchronizationContext.AutoInstall=false;
  SynchronizationContext.SetSynchronizationContext(new System.Windows.Forms.WindowsFormsSynchronizationContext());
  int number;if(args.Length<2||!int.TryParse(args[1],out number))number=0;
  try{
   switch(args.Length>0?args[0]:""){
    case "film":Index();break;
    case "parts":Parts();break;
    case "save":Saving(number);break;
    case "direct":Direct(number);break;
    case "play":Playing(number);break;
    case "hand":Handling(number);break;
    case "speed":Speed(args[1]);break;
    case "load":Load(args[1]);break;
    case "chance":Chance(number,args.Length>2?int.Parse(args[2]):4,args.Length>3?int.Parse(args[3]):-1);break;
    case "clips":Chance(number,args.Length>2?int.Parse(args[2]):4,args.Length>3?int.Parse(args[3]):-1,true);break;
    case "stroll":Stroll(number,args.Length>2?int.Parse(args[2]):4,args.Length>3?int.Parse(args[3]):-1);break;
    // The same with films that our own viewer shows a copy of.
    case "copies":Environment.SetEnvironmentVariable("FRAME_KIND",new[]{"mkv","webm","ts","avi","flv","ogv","mpg","wmv","vob","m2ts"}[number%10]);goto case "stroll";
    // As on a computer without the card.
    case "vlc":Environment.SetEnvironmentVariable("FRAME_VLC","1");Environment.SetEnvironmentVariable("FRAME_KIND",new[]{"mp4","mov","mkv","webm","ts","avi","flv","ogv","mpg","wmv","vob","m2ts"}[number%12]);goto case "stroll";
    case "tints":Tints(number);break;
    case "paused":Paused();break;
    case "whole":Whole(number);break;
    case "mouse":Mouse();break;
    case "drawn":Drawn();break;
    case "look":Look(args[1]);break;
    case "many":Many(args[1],args.Length>2?int.Parse(args[2]):0);break;
    case "pictures":Pictures(args[1],args[2]);break;
    default:Console.WriteLine("film, parts, save 0-3, direct 0-2, play 0-4, hand 0-3, tints 0-3, paused, whole 0-1, mouse, drawn, speed <film>, load <film>, look <folder>, many <film> <quality>, chance <seed> <rounds>, clips <seed> <rounds>, stroll <seed> <rounds>, copies <seed> <rounds>, vlc <seed> <rounds>, pictures <film> <folder>");return 1;
   }
  }catch(Exception e){Expect(false,args.Length>0?args[0]:"",e);}
  finally{try{Directory.Delete(own,true);}catch(IOException){}}
  return bad;
 }
}
