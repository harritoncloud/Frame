using System;
using System.IO;
using System.Linq;
using System.Threading;
using System.Diagnostics;
using System.Threading.Tasks;
using System.Collections.Generic;

// Hard cases: a film in very many parts, and films and parts that chance has made.
static partial class Tests {
 // ---- films, parts and choices that chance has made
 static readonly string[] speeds={"24000/1001","25","30","50","60000/1001","60","90","120","144","165","240"};
 // How they are made, how many pictures may come between others, and what they are put into.
 static readonly string[][] makers={new[]{"libx264 -preset veryfast","4","mp4 mov mkv ts flv"},new[]{"libx264 -preset veryfast -x264-params open-gop=1","4","mp4 mov mkv"},
  new[]{"libx265 -preset ultrafast -x265-params log-level=error","4","mp4 mov mkv"},new[]{"h264_nvenc","4","mp4 mkv"},new[]{"hevc_nvenc -tag:v hvc1","4","mp4 mov"},new[]{"av1_nvenc","4","mp4 mkv"},
  new[]{"mpeg4 -q:v 3","3","mp4 mkv avi"},new[]{"libvpx-vp9 -deadline realtime -cpu-used 8 -b:v 2M","0","webm"},new[]{"mjpeg -q:v 3 -pix_fmt yuvj420p","0","mov avi mkv"},new[]{"prores_ks -profile:v 0","0","mov"},new[]{"mpeg2video -q:v 3","2","mpg ts vob"},
  new[]{"libtheora -q:v 6","0","ogv"},new[]{"wmv2 -q:v 3","0","wmv"},new[]{"libx264 -preset veryfast","3","m2ts ts"}};
 static string AnyFilm(Random r,string name,out string about,bool mute=false,bool clip=false){
  if(clip){
   int by=r.Next(3),many=r.Next(130,900);about=many+" pictures by the overlay, "+Export.Codecs[by];
   return Record(name+"0.mp4",by,many);
  }
  string given=Environment.GetEnvironmentVariable("FRAME_FILE");
  if(given!=null){recorded=false;about=given;File.Copy(given,At(name+"0"+Path.GetExtension(given)),true);return At(name+"0"+Path.GetExtension(given));}
  // Only files of one kind, or by one maker, if that is asked for.
  string kind=Environment.GetEnvironmentVariable("FRAME_KIND");var able=kind==null?makers:makers.Where(m=>m[2].Split(' ').Contains(kind)||m[0].StartsWith(kind)).ToArray();
  var maker=able[r.Next(mute&&kind==null?6:able.Length)];string how=maker[0],codec=how.Split(' ')[0];var into=(kind==null&&mute?"mp4":kind!=null&&maker[2].Split(' ').Contains(kind)?kind:maker[2]).Split(' ');
  int count=r.Next(30,700),keys=new[]{1,12,60,250,900}[r.Next(5)],between=keys<12?0:r.Next(int.Parse(maker[1])+1);
  if(keys==1&&codec.EndsWith("_nvenc"))keys=2;     // the card wants that
  string speed=speeds[r.Next(codec=="mpeg2video"?6:speeds.Length)],ending=into[r.Next(into.Length)];
  bool sound=r.Next(5)>0;
  string file=name+"0."+ending;about=String.Format("{0} pictures of {1} at {2}, keys {3}, between {4}, {5}{6}",count,how.Contains("open")?"libx264 open":codec,speed,keys,between,ending,sound?"":", silent");
  // Some are for bright monitors. Only VLC shows these.
  string curve=codec=="libx265"&&Environment.GetEnvironmentVariable("FRAME_VLC")!=null?new[]{"smpte2084","arib-std-b67",null}[count%3]:null;
  if(curve!=null){about+=", "+curve;how="libx265 -preset ultrafast -x265-params log-level=error:colorprim=bt2020:transfer="+curve+":colormatrix=bt2020nc -vf setparams=color_primaries=bt2020:color_trc="+curve+":colorspace=bt2020nc,format=yuv420p10le";}
  recorded=false;
  File.WriteAllBytes(At(name+"v"),Numbered(count));
  var two=speed.Split('/');double seconds=count/double.Parse(two[0])*(two.Length>1?1001:1);
  if(sound)File.WriteAllBytes(At(name+"a"),mute?new byte[(int)(seconds*48000)*4]:Noise(seconds));
  Ask("-f rawvideo -pix_fmt yuv420p -s "+W+"x"+H+" -r "+speed+" -i "+name+"v "+(sound?"-f s16le -ar 48000 -ac 2 -i "+name+"a ":"")+"-map 0:v "+(sound?"-map 1:a -c:a "+(ending=="webm"?"libopus":ending=="avi"?"pcm_s16le":ending=="mpg"||ending=="vob"?"mp2":ending=="ogv"?"libvorbis":ending=="wmv"?"wmav2":"aac")+" -b:a 256k ":"")+
   "-c:v "+how+" -g "+keys+(maker[1]!="0"?" -bf "+between:"")+" "+file);
  File.Delete(At(name+"v"));File.Delete(At(name+"a"));
  // What other programs do to films.
  string next=name+"1."+ending;
  switch(r.Next(8)){
   case 3:
    if(!sound)break;
    double wait=.05+r.NextDouble()*.4;about+=", the sound "+wait.ToString("0.000")+" s later";
    Ask("-i "+file+" -itsoffset "+wait.ToString("0.000")+" -i "+file+" -map 0:v -map 1:a -c copy "+next);file=next;
    break;
   case 0:double from=r.NextDouble()*seconds*.4;about+=", without its first "+from.ToString("0.000")+" s";Ask("-ss "+from.ToString("0.000")+" -i "+file+" -c copy "+next);
    if(new FileInfo(At(next)).Length>2000)file=next; // nothing is left if it had only one key frame
    break;
   case 1:double late=.05+r.NextDouble()*.4;about+=", the pictures "+late.ToString("0.000")+" s later";
    if(sound){Ask("-i "+file+" -itsoffset "+late.ToString("0.000")+" -i "+file+" -map 1:v -map 0:a -c copy "+next);file=next;}
    break;
   case 2:
    if("webm avi ogv wmv mpg vob".Contains(ending)||count<60)break;
    int gap=r.Next(3,9);about+=", every "+gap+"th picture is missing";
    Ask("-i "+file+" -vf select='not(eq(mod(n,"+gap+"),1))+lt(n,20)' -fps_mode passthrough -c:v libx264 -preset veryfast -bf 0 -c:a copy "+next);file=next;
    break;
  }
  // Everything in it can begin later than the file.
  if((count+keys)%6==0){double late=.02+count%50/100.0;about+=", all of it "+late.ToString("0.000")+" s later";Ask("-itsoffset "+late.ToString("0.000")+" -i "+file+" -map 0 -c copy "+name+"3."+ending);file=name+"3."+ending;}
  if(Environment.GetEnvironmentVariable("FRAME_VLC")!=null){Ask("-i "+file+" -map 0 -c copy -aspect 4:3 "+name+"2."+ending);file=name+"2."+ending;}  // our own viewer leaves these to VLC
  return At(file);
 }
 // Parts in their order, between which something is missing.
 static Part[] AnyParts(Random r,int count){
  int n=Math.Max(1,Math.Min(count/3,r.Next(6)==0?r.Next(15,60):r.Next(1,7)));
  var places=new SortedSet<int>();
  if(r.Next(4)==0)places.Add(0);
  if(r.Next(4)==0)places.Add(count);
  while(places.Count<2*n)places.Add(r.Next(count+1));
  var all=places.ToArray();
  return Enumerable.Range(0,n).Select(i=>new Part(all[2*i],all[2*i+1])).ToArray();
 }
 // A film with which something went wrong, for a closer look.
 static void Saved(string file){
  string keep=Environment.GetEnvironmentVariable("FRAME_KEEP");
  if(keep!=null)File.Copy(file,Path.Combine(keep,Path.GetFileName(file)),true);
 }
 // clips: only films that the overlay has made. They are cut without encoding.
 static void Chance(int seed,int rounds,int only=-1,bool clips=false){
  for(int round=0;round<rounds;round++){
   if(only>=0&&round!=only)continue;
   var r=new Random(seed*1000+round);string about;
   var watch=Stopwatch.StartNew();
   string file=AnyFilm(r,"any"+round+"-",out about,false,clips);
   Console.WriteLine((seed*1000+round)+": "+about+"  ("+watch.ElapsedMilliseconds+" ms)");
   Film film;
   try{film=Film.Read(file);}
   catch(IOException e){if(!about.Contains("without"))throw;Console.WriteLine("   "+e.Message);continue;}  // only its sound is left
   if(file.EndsWith(".mp4")||file.EndsWith(".mov")){
    string different=Different(film,file);
    if(different!=null)Saved(file);
    Expect(different==null,"its table",different);
   }
   int[] names=Numbers(file);
   if(!clips&&(film.Width!=W||film.Height!=H))Expect(false,"its size",film.Width+"x"+film.Height);
   // Its first pictures refer to others that are not there any more, and such a stream does not tell which of them can be shown.
   if((film.Loose||film.Adrift)&&about.Contains("without")&&names.Length!=film.Count){Console.WriteLine("   "+film.Count+" pictures, ffmpeg shows "+names.Length);continue;}
   if(names.Length!=film.Count){Saved(file);Expect(false,"the pictures of the film",film.Count+" found, ffmpeg shows "+names.Length);continue;}
   for(int again=0;again<2;again++){
    if(clips){
     var c=new Order{Film=film,Quality=Quality.Original,Codec=Export.CodecOf(film),Voice=r.Next(2)==0,Target=At("result.mp4"),Parts=AnyParts(r,film.Count)};
     File.Delete(c.Target);
     var cut=new Export(c);watch.Restart();cut.Make();
     Compare(c,String.Join(" ",c.Parts.Take(9).Select(p=>p.From+"-"+p.To))+(c.Parts.Length>9?" and "+(c.Parts.Length-9)+" more":""),watch.Elapsed.TotalSeconds,cut.Copied);
     if(!cut.Copied)Expect(false,"without encoding");
     continue;
    }
    int way=r.Next(9);var mode=way==0||way==1||r.Next(3)>0?RateMode.Auto:(RateMode)r.Next(1,4);
    var o=new Order{Film=film,Quality=way==0?Quality.Small:way==1?Quality.Discord:Quality.Original,Codec=r.Next(3),Mode=mode,Megabits=r.Next(5,60),Target=At("result.mp4"),Parts=AnyParts(r,film.Count)};
    File.Delete(o.Target);
    var export=new Export(o);watch.Restart();
    string what=o.Quality+" "+Export.Codecs[o.Codec]+" "+mode+" "+String.Join(" ",o.Parts.Take(9).Select(p=>p.From+"-"+p.To))+(o.Parts.Length>9?" and "+(o.Parts.Length-9)+" more":"");
    int before=bad;
    try{export.Make();Compare(o,what,watch.Elapsed.TotalSeconds,export.Copied);}
    catch(Exception e){Expect(false,what,e.Message);}
    if(bad>before){Saved(file);Console.WriteLine("   "+Export.Encode(o,"result.mp4",true));}
   }
  }
 }

 // What our own viewer has said last.
 static string Logged(){
  string file=At("overlay.log");
  if(!File.Exists(file))return "no log";
  using(var log=new StreamReader(new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))){string all=log.ReadToEnd(),keep=Environment.GetEnvironmentVariable("FRAME_LOG");if(keep!=null)File.WriteAllText(keep,all);return String.Join(" | ",all.Trim().Split('\n').Reverse().Take(5).Select(s=>s.Trim()));}
 }
 // How much wider than high a film is on the screen. If the file says something else than its pictures, that stands behind it.
 static double Aspect(string file){
  using(var p=Tools.Begin(Tools.Ffmpeg,"-hide_banner -i \""+file+"\"",At("x"))){
   var said=System.Text.RegularExpressions.Regex.Match(p.StandardError.ReadToEnd(),@"DAR (\d+):(\d+)",System.Text.RegularExpressions.RegexOptions.RightToLeft);p.WaitForExit();
   return said.Success?double.Parse(said.Groups[1].Value)/double.Parse(said.Groups[2].Value):0;
  }
 }
 // Looking at films that chance has made: any place, many places in a hurry, and any parts. FRAME_KIND=mkv: those that our
 // own viewer shows a copy of. FRAME_VLC=1: by VLC, as on a computer without the card. It needs a while for every joint and
 // is not asked for more than the right picture where it stands still.
 static void Stroll(int seed,int rounds,int only=-1){
  OwnView.Off=Environment.GetEnvironmentVariable("FRAME_VLC")!=null;
  for(int round=0;round<rounds;round++){
   if(only>=0&&round!=only)continue;
   var r=new Random(seed*1000+round);string about;
   string file=AnyFilm(r,"walk"+round+"-",out about,true);
   Console.WriteLine((seed*1000+round)+": "+about);
   Film table;
   try{table=Film.Read(file);}catch(IOException e){if(!about.Contains("without"))throw;Console.WriteLine("   "+e.Message);continue;}  // only its sound is left
   bool ours=OwnView.Can(table),twin=!ours&&OwnView.Here;if(twin)ours=true;
   // VLC gives the picture itself, and the number in it is not its place if some are missing in the film.
   var names=ours?null:Numbers(file);Func<int,int> place=number=>ours||number<0?number:Array.IndexOf(names,number);Func<int> now=()=>place(sight.Last);
   var f=Player(file,true);Func<Viewer> view=()=>(Viewer)Peek(f,"view");
   if(!ours)sight.Aspect=Aspect(file);
   var opened=Stopwatch.StartNew();
   if(!Wait(twin?40:8,()=>(bool)Peek(f,"editing")&&sight.Last>=0&&(!twin||view()==Peek(f,"own")&&((OwnView)view()).Shown>=0))||(view()==Peek(f,"own"))!=ours){
    // Such a stream does not tell which of its first pictures can be shown, if those that they refer to are not there any more.
    if(twin&&table.Loose&&about.Contains("without")&&Numbers(file).Length!=table.Count)Console.WriteLine("   nobody knows its first pictures, VLC shows it");
    else Expect(false,ours?"our own viewer shows it":"VLC shows it",String.Format("{0} {1}, editing {2}, picture {3}, own {4} | {5}",Peek(f,"said"),Peek(f,"detail"),Peek(f,"editing"),sight.Last,view()==Peek(f,"own"),Logged()));
    if(bad>0)Saved(file);
    sight.Owner=null;f.Close();continue;
   }
   var film=f.film;int wrong=0,faults=bad;var took=new List<double>();var watch=new Stopwatch();string copy=null;
   if(twin){
    copy=((OwnView)view()).Twin.Path;double after=opened.Elapsed.TotalMilliseconds;int[] a=Numbers(file),b=Numbers(copy);
    string keep=Environment.GetEnvironmentVariable("FRAME_TWIN");if(keep!=null){File.Copy(file,keep+Path.GetExtension(file),true);File.Copy(copy,keep+".mp4",true);}
    Expect(a.SequenceEqual(b),"its copy",after.ToString("0")+" ms"+(a.SequenceEqual(b)?"":", "+a.Length+" pictures became "+b.Length+", the first other one is "+Enumerable.Range(0,Math.Min(a.Length,b.Length)).FirstOrDefault(i=>a[i]!=b[i])));
   }
   for(int i=0;i<14;i++){
    int n=i==0?film.Count-1:r.Next(film.Count);
    watch.Restart();Note("ask for "+n);f.Show(n);
    bool good=Wait(ours?1.5:5,()=>now()==n);
    took.Add(watch.Elapsed.TotalMilliseconds);
    Wait(ours?.03:.4);
    if(!good||now()!=n){
     Console.WriteLine("   asked for "+n+", got "+now()+(view().Playing?", and it plays":"")+(ours?"":String.Format(", still {0}, {1} read, end {2}, lame {3}, copy {4}",sight.Stood.Shown,((System.Collections.ICollection)Peek(sight.Stood,"have")).Count,Peek(sight.Stood,"end"),Peek(sight.Stood,"lame"),view().Twin!=null)));
     if(++wrong==3)break;
    }
   }
   var other=ours?null:view().Twin;
   Expect(wrong==0,"any picture",took.Average().ToString("0")+" ms, "+took.Max().ToString("0")+" at most"+(other==null?film.Loose&&!ours?", without a copy":"":String.Format(", {0} of {1} key frames are places to go to",other.Key.Count(k=>k),film.Key.Count(k=>k))));
   int last=0;wrong=0;
   for(int again=0;again<3;again++){
    for(int i=0;i<25;i++){f.Show(last=r.Next(film.Count),true);Wait(r.Next(12)/1000.0);}
    f.Show(last);
    if(!Wait(ours?1.5:5,()=>now()==last)){wrong++;Console.WriteLine("   ended at "+last+", got "+now());}
   }
   Expect(wrong==0,"in a hurry");
   // Parts of less than half a second.
   var parts=AnyParts(r,film.Count).Take(8).Select(p=>new Part(p.From,Math.Min(p.To,p.From+Math.Max(1,(int)(film.Speed*.4))))).ToArray();
   foreach(var p in parts){f.cut.Split(p.From);f.cut.Split(p.To);}
   for(int i=f.cut.Parts.Count-1;i>=0;i--)if(!parts.Any(p=>p.From==f.cut.Parts[i].From))f.cut.Remove(i);
   bool right=f.cut.Joined().Select(p=>p.From+"-"+p.To).SequenceEqual(parts.Select(p=>p.From+"-"+p.To));
   f.Show(parts[0].From);Wait(1.5,()=>now()==parts[0].From);if(!ours)Wait(.4);
   sight.Taken();watch.Restart();bool ran=view().Playing;
   Call(f,"PlayParts");
   double should=parts.Sum(p=>film.At(p.To)-film.At(p.From))/1e6;int end=parts[parts.Length-1].To-1;
   bool done=Wait(should+2.5+(ours?0:.3*parts.Length),()=>now()==end&&!view().Playing);double lasted=watch.Elapsed.TotalSeconds;
   var all=sight.Taken().Select(s=>place(s.Number)).ToList();
   int foreign=all.Count(n=>!parts.Any(p=>p.Has(n))),back=Enumerable.Range(1,Math.Max(0,all.Count-1)).Count(i=>all[i]<all[i-1]);
   var missed=parts.Where(p=>p.Count/film.Speed>.05&&!all.Concat(new[]{parts[0].From}).Any(n=>p.Has(n))).Select(p=>p.From+"-"+p.To).ToList();
   Expect(right&&done&&(!ours||foreign==0&&back==0&&missed.Count==0&&Math.Abs(lasted-should)<.35),"any parts",
    String.Format("{0} parts, {1:0.00} s instead of {2:0.00}, {3} pictures, {4} foreign, {5} back, missed: {6}",parts.Length,lasted,should,all.Count,foreign,back,String.Join(" ",missed)));
   if(ours&&foreign>0){Console.WriteLine("   seen: "+String.Join(" ",all.Take(80)));var o=(OwnView)view();if(o.Twin!=null)Console.WriteLine("   film "+String.Join(" ",film.Times.Skip(parts[0].From).Take(20))+"\n   copy "+String.Join(" ",o.Twin.Times.Skip(parts[0].From).Take(20)));}
   if(!done||ours&&foreign>0)Console.WriteLine("   "+String.Join(" ",parts.Select(p=>p.From+"-"+p.To))+"   at "+now()+", playing "+view().Playing+(ran?", and it had been playing before":"")+" | "+Logged());
   if(ours&&view()!=Peek(f,"own"))Expect(false,"our own viewer has given up",Logged());
   if(sight.Apart>0)Expect(false,"both count from the same moment");
   sight.Owner=null;f.Close();Wait(.05);
   if(copy!=null&&File.Exists(copy))Expect(false,"the copy is taken away");
   if(bad>faults)Saved(file);
  }
 }

 // ---- colours. A film can say in several ways what its numbers mean, or not at all. What is made of it has to look the same.
 // The matrix and the range that a player takes: what the file says, or what is usual for its size.
 static string[] Meaning(string file,out string said){
  string words;
  using(var p=Tools.Begin(Tools.Ffmpeg,"-hide_banner -i \""+file+"\"",At("x"))){words=p.StandardError.ReadToEnd();p.WaitForExit();}
  string line=words.Split('\n').First(s=>s.Contains(": Video: "));
  var named=System.Text.RegularExpressions.Regex.Match(line,@", (?:yuv|gbr)\w+\(([^)]*)\)");said=named.Success?named.Groups[1].Value:"nothing";
  var size=System.Text.RegularExpressions.Regex.Match(line,@", \d+x(\d+)");
  string matrix=named.Groups[1].Value.Split(',').Select(s=>s.Trim().Split('/')[0]).FirstOrDefault(s=>s=="bt709"||s=="smpte170m"||s=="bt470bg"||s.StartsWith("bt2020"));
  return new[]{matrix??(int.Parse(size.Groups[1].Value)<720?"smpte170m":"bt709"),said.Split(',')[0]=="pc"?"pc":"tv"};
 }
 static byte[] Shades(string file,string matrix,string range){
  return Ask("-i \""+file+"\" -map 0:v:0 -frames:v 1 -vf scale=64:36:"+(matrix=="gbr"?"":"in_color_matrix="+matrix+":in_range="+range+":out_range=pc:")+"flags=area+accurate_rnd+full_chroma_int,setsar=1 -f rawvideo -pix_fmt rgb24 pipe:1");
 }
 static void Tints(int quality){
  foreach(var kind in new[]{"said|1280x720|bt709|tv|1","unsaid|1280x720|bt709|tv|0","full|1280x720|bt709|pc|1","old|1280x720|smpte170m|tv|1","telephone|1280x720|smpte170m|pc|1","small unsaid|640x360|smpte170m|tv|0","small new|640x360|bt709|tv|1","deep|1280x720|bt709|tv|2","red green blue|1280x720|gbr|pc|3"}.Select(s=>s.Split('|'))){
   string file=At(kind[4]=="3"?"tint.mkv":"tint.mp4");
   if(kind[4]=="3")Ask("-f lavfi -i testsrc=s="+kind[1]+":r=10:d=70 -c:v libx264rgb -preset ultrafast -crf 5 "+file);
   else Ask("-f lavfi -i testsrc=s="+kind[1]+":r=10:d=70 -vf scale=out_color_matrix="+kind[2]+":out_range="+kind[3]+":flags=bicubic+accurate_rnd+full_chroma_inp,format="+(kind[4]=="2"?"yuv420p10le":"yuv420p")+
    ",setparams="+(kind[4]=="0"?"range=unknown:colorspace=unknown:color_primaries=unknown:color_trc=unknown":"range="+kind[3]+":colorspace="+kind[2]+":color_primaries="+kind[2]+":color_trc="+kind[2])+
    " -c:v "+(kind[4]=="2"?"libx265 -preset ultrafast -x265-params log-level=error -tag:v hvc1":"libx264 -preset ultrafast")+" -crf 10 "+file);
   var film=Film.Read(file);string said,after;Meaning(file,out said);
   var before=Shades(file,kind[2],kind[3]);
   var o=new Order{Film=film,Quality=(Quality)quality,Codec=quality==1?1:0,Mode=quality==0?RateMode.Average:RateMode.Auto,Megabits=20,Target=At("result.mp4"),Parts=new[]{new Part(0,quality==(int)Quality.Discord?film.Count:10)}};
   File.Delete(o.Target);new Export(o).Make();
   var now=Meaning(o.Target,out after);var got=Shades(o.Target,now[0],now[1]);var made=Film.Read(o.Target);
   double off=0;int most=0;
   for(int i=0;i<got.Length;i++){int d=Math.Abs(got[i]-before[i]);off+=d;most=Math.Max(most,d);}
   off/=got.Length;
   Expect(off<(quality==1?3:2),kind[0]+" ("+said+") as "+(Quality)quality,String.Format("{0}x{1} ({2}), {3:0.0} of 255 apart, {4} at most",made.Width,made.Height,after,off,most));
  }
 }

 // Where VLC plays a film, the picture that stands still comes from ffmpeg. It has to have the same colours. This is what VLC 3
 // calculates on an ordinary monitor (d3d11_shaders.c), from the red, green and blue that are stored to those on the screen.
 // It has the same curve for bt709 and smpte170m. That of a monitor stays as it is, even if the primaries are others. Whatever
 // is darker than black is cut off before the curve, what is brighter than white only behind it.
 static double[] ByVlc(double[] c,string primaries,string curve){
  double[] to=primaries=="bt2020"?new[]{1.660491,-.587641,-.072850,-.124550,1.132900,-.008349,-.018151,-.100579,1.118730}:primaries=="smpte170m"?new[]{.939542,.050181,.010277,.017772,.965793,.016435,-.001622,-.004370,1.005991}:
   primaries=="bt470bg"?new[]{1.044043,-.044043,0,0,1,0,0,.011793,.988207}:new double[]{1,0,0,0,1,0,0,0,1};
  Func<double,double> hable=x=>(x*(.15*x+.05)+.004)/(x*(.15*x+.5)+.06)-.02/.3,dark=v=>v;double[] light;double shown=2.2;
  if(curve=="smpte2084"){light=c.Select(v=>{double p=Math.Pow(v,32/2523.0);return 100*Math.Pow(Math.Max(p-3424/4096.0,0)/(2413/128.0-2392/128.0*p),16384/2610.0);}).ToArray();dark=v=>hable(v)/hable(11.2);}
  else if(curve=="arib-std-b67"){
   light=c.Select(v=>v<=.5?4*v*v:Math.Exp((v-.55991073)/.17883277)+.28466892).ToArray();
   double all=Math.Pow(2000*(.2627*light[0]+.6780*light[1]+.0593*light[2]),.2);light=light.Select(v=>v*all/10).ToArray();dark=v=>hable(v)/hable(11.2);
  }else if(curve=="bt470m"){light=c;shown=1;}
  else light=c.Select(v=>Math.Pow(v,curve=="bt470bg"?2.8:1/.45)).ToArray();
  return Enumerable.Range(0,3).Select(i=>255*Math.Pow(Math.Max(0,Math.Min(1,dark(Math.Max(0,to[3*i]*light[0]+to[3*i+1]*light[1]+to[3*i+2]*light[2])))),1/shown)).ToArray();
 }
 static void Paused(){
  // The name, the size, the matrix, the primaries, the curve, the range and the pixels. What it does not say, VLC takes from its height.
  foreach(var kind in new[]{"said 1280 720 bt709 bt709 bt709 tv yuv420p","unsaid 1280 720 bt709 bt709 - tv yuv420p","unsaid 1136 640 bt709 bt709 - tv yuv420p","unsaid 1024 576 smpte170m bt470bg - tv yuv420p","unsaid 640 480 smpte170m smpte170m - tv yuv420p",
   "said 640 480 bt709 bt709 bt709 tv yuv420p","said 640 480 smpte170m smpte170m smpte170m tv yuv420p","said 720 576 bt470bg bt470bg bt470bg tv yuv420p","said 1280 720 bt709 bt709 bt470bg tv yuv420p","said 1280 720 smpte170m smpte170m bt470m tv yuv420p",
   "full 1280 720 smpte170m smpte170m smpte170m pc yuv420p","deep 1280 720 bt2020nc bt2020 bt709 tv yuv420p10le","bright 1280 720 bt2020nc bt2020 smpte2084 tv yuv420p10le","television 1280 720 bt2020nc bt2020 arib-std-b67 tv yuv420p10le",
   "red-green-blue 1280 720 gbr bt709 - pc gbrp","red-green-blue 640 480 gbr smpte170m - pc gbrp"}.Select(s=>s.Split(' '))){
   int w=int.Parse(kind[1]),h=int.Parse(kind[2]);string matrix=kind[3],curve=kind[5],pixels=kind[7],file=At(matrix=="gbr"?"paused.mkv":"paused.mp4");bool deep=pixels.EndsWith("10le"),full=kind[6]=="pc",said=curve!="-";
   double most=curve=="smpte2084"?.75:1,kr=matrix=="bt709"?.2126:matrix=="bt2020nc"?.2627:.299,kb=matrix=="bt709"?.0722:matrix=="bt2020nc"?.0593:.114,unit=deep?4:1,low=full?0:16*unit,high=full?255*unit:219*unit,wide=full?255*unit:224*unit;
   // 64 colours beside each other, and what is left of them in the numbers of the file.
   var colors=Enumerable.Range(0,64).Select(i=>new[]{i%4,i/4%4,i/16}.Select(n=>n*most/3).ToArray()).ToArray();
   var stored=colors.Select(c=>{
    if(matrix=="gbr")return new[]{c[1],c[2],c[0]}.Select(v=>Math.Round(255*v)).ToArray();
    double y=kr*c[0]+(1-kr-kb)*c[1]+kb*c[2];return new[]{low+high*y,128*unit+wide*(c[2]-y)/2/(1-kb),128*unit+wide*(c[0]-y)/2/(1-kr)}.Select(v=>Math.Min(256*unit-1,Math.Round(v))).ToArray();
   }).ToArray();
   var raw=new MemoryStream();
   for(int plane=0;plane<3;plane++){
    int less=plane>0&&matrix!="gbr"?2:1;
    for(int y=0;y<h/less;y++)for(int x=0;x<w/less;x++){int v=(int)stored[y*less*8/h*8+x*less*8/w][plane];raw.WriteByte((byte)v);if(deep)raw.WriteByte((byte)(v>>8));}
   }
   File.WriteAllBytes(At("paused.raw"),raw.ToArray());
   Ask("-f rawvideo -pix_fmt "+pixels+" -s "+w+"x"+h+" -r 10 -i paused.raw -vf loop=9:1:0,setparams="+(said?"range="+kind[6]+":colorspace="+matrix+":color_primaries="+kind[4]+":color_trc="+curve:"range=unknown:color_primaries=unknown:color_trc=unknown"+(matrix=="gbr"?"":":colorspace=unknown"))+
    " -c:v "+(matrix=="gbr"?"libx264rgb -qp 0":deep?"libx265 -preset ultrafast -x265-params log-level=error:lossless=1 -tag:v hvc1":"libx264 -preset ultrafast -qp 0")+" "+file);
   var film=Film.Read(file);double off=0,worst=0;int all=0;string where="";
   using(var form=new System.Windows.Forms.Form{ClientSize=new System.Drawing.Size(961,541)}){
    var stills=new Stills();form.Controls.Add(stills.Panel);IntPtr handle=form.Handle;handle=stills.Panel.Handle;
    if(!Wait(8,()=>stills.Show(film,3,false))){Expect(false,kind[0]+" "+h,"there is no picture");stills.Dispose();continue;}
    var b=(System.Drawing.Bitmap)Peek(stills,"held");double width=Math.Min(b.Width,b.Height*w/(double)h),height=width*h/w;
    for(int i=0;i<64;i++){
     var s=stored[i];double[] c;
     if(matrix=="gbr")c=new[]{s[2]/255,s[0]/255,s[1]/255};
     else{
      // Black is always 16 for VLC, whatever the film says, and its green of BT.2020 is not the right one.
      double y=(s[0]-16*unit)/219/unit,cb=(s[1]-128*unit)/224/unit,cr=(s[2]-128*unit)/224/unit;
      c=new[]{y+2*(1-kr)*cr,y-(2*kb*(1-kb)*cb+2*kr*(1-kr)*cr)/(1-kr-kb)*(deep?.678:1),y+2*(1-kb)*cb};
     }
     var should=ByVlc(c.Select(v=>Math.Max(0,v)).ToArray(),kind[4],said?curve:h>576?"bt709":"bt470m");var p=b.GetPixel((int)((b.Width-width)/2+(i%8+.5)*width/8),(int)((b.Height-height)/2+(i/8+.5)*height/8));var got=new double[]{p.R,p.G,p.B};
     for(int k=0;k<3;k++,all++){double d=Math.Abs(got[k]-should[k]);off+=d;if(d>worst){worst=d;where=String.Join(" ",should.Select(v=>v.ToString("0")))+" is "+String.Join(" ",got);}}
    }
    stills.Dispose();
   }
   Expect(off/all<1.5&&worst<12,kind[0]+" "+h+" ("+(said?matrix+" "+kind[4]+" "+curve:"nothing said")+")",String.Format("{0:0.0} of 255 apart, {1:0} at most: {2}",off/all,worst,where));
  }
 }

 // ---- all films of a folder. Nothing is written there.
 static void Look(string folder){
  foreach(string file in Directory.GetFiles(folder,"*",SearchOption.AllDirectories).Where(f=>".mp4 .mov .mkv .webm .avi .ts .m4v .wmv".Split(' ').Contains(Path.GetExtension(f).ToLowerInvariant())).OrderBy(f=>f)){
   var watch=Stopwatch.StartNew();Film film;
   try{film=Film.Read(file);}catch(IOException e){Expect(false,Path.GetFileName(file),e.Message);continue;}
   double took=watch.Elapsed.TotalMilliseconds;
   string about=String.Format("{0} pictures, {1:0.###} a second, {2}x{3} {4}, {5:0.0} Mbit/s, even {6}, straight {7}, {8:0} ms",film.Count,film.Speed,film.Width,film.Height,film.Kind,film.Megabits,film.Even,film.Straight,took);
   string different=file.EndsWith(".mp4")||file.EndsWith(".mov")?Different(film,file):null;
   Expect(different==null,Path.GetFileName(file),about+(different==null?"":"\n   "+different));
   var random=new Random(film.Count);
   if(OwnView.Can(film))Glance(film,random);
   // Two parts of it, saved as the editor does it. Each picture has to be the one that was asked for.
   int each=Math.Min(film.Count/4,(int)(1.5*film.Speed));
   if(each<4)continue;
   int one=random.Next(film.Count/2-each),two=film.Count/2+random.Next(film.Count/2-each);
   var o=new Order{Film=film,Codec=Export.CodecOf(film),Target=At("result.mp4"),Parts=new[]{new Part(one,one+each),new Part(two,two+each)}};
   File.Delete(o.Target);var export=new Export(o);watch.Restart();
   try{export.Make();}catch(IOException e){Expect(false,"   two parts",e.Message);continue;}
   took=watch.Elapsed.TotalSeconds;
   var got=Grays("-i \""+o.Target+"\"");var result=Film.Read(o.Target);int at=0,wrong=0;double worst=0;
   foreach(var p in o.Parts){
    int from=Math.Max(0,p.From-2);
    var was=Grays("-ss "+Film.Seconds(Math.Max(0,film.At(from)-2000))+" -i \""+file+"\" -frames:v "+(p.To-from+2));
    int n=film.Even?p.Count:(int)Math.Round((film.At(p.To)-film.At(p.From))*film.Speed/1e6);
    for(int i=0;i<n&&at<got.Count;i++,at++){
     int which=(film.Even?p.From+i:film.On(film.At(p.From)+(long)((i+.5)*1e6/film.Speed)))-from;
     Func<int,double> off=k=>{if(k<0||k>=was.Count)return 255;double all=0;for(int j=0;j<was[k].Length;j++)all+=Math.Abs(was[k][j]-got[at][j]);return all/was[k].Length;};
     // If one of its neighbours fits better, it is another picture. Those that are not evenly spaced may come one step earlier or later.
     double here=off(which),beside=Math.Min(off(which-1),off(which+1));
     if(!film.Even)here=Math.Min(here,beside);
     worst=Math.Max(worst,here);
     if(beside<here-.2||here>4)wrong++;
    }
   }
   Expect(wrong==0&&at==got.Count&&result.Even,"   two parts",String.Format("{0}-{1} {2}-{3} {4} in {5:0.0} s, {6} pictures, {7} wrong, {8:0.00} of 255 apart at most, {9:0} Mbit/s",one,one+each,two,two+each,export.Copied?"copied":"encoded",took,got.Count,wrong,worst,result.Megabits));
  }
 }
 // The first picture, the last one and some between them in our own viewer. It stands still all the time, so nothing can be heard.
 static void Glance(Film film,Random random){
  SetDllDirectory(Tools.Folder);Environment.SetEnvironmentVariable("FRAME_SILENT","1");
  var watch=new Stopwatch();double most=0;string wrong="";int moments=0;
  using(var form=new System.Windows.Forms.Form()){
   var own=new OwnView{Film=film};form.Controls.Add(own.Panel);IntPtr handle=form.Handle;handle=own.Panel.Handle;
   own.Open(film.Path,0,false);
   foreach(int n in new[]{0,film.Count-1}.Concat(Enumerable.Range(0,8).Select(i=>random.Next(film.Count)))){
    own.Seek((film.At(n)+film.At(n+1))/2,false);
    for(watch.Restart();watch.Elapsed.TotalSeconds<6;Thread.Sleep(1)){System.Windows.Forms.Application.DoEvents();own.Beat();if(own.Failed||!own.Busy&&own.Number==n&&own.Shown>=0)break;}
    most=Math.Max(most,watch.Elapsed.TotalMilliseconds);
    if(own.Failed||own.Number!=n)wrong+=" "+n+"="+(own.Failed?"failed":own.Number.ToString());
    else if(film.On(own.Shown+1)!=n)moments++;
   }
   if(Math.Abs(own.Length-film.Length)>1000)wrong+=" length "+own.Length+" instead of "+film.Length;
   own.Dispose();
  }
  Expect(wrong==""&&moments==0,"   our own viewer",most.ToString("0")+" ms at most"+(moments>0?", "+moments+" at another moment":"")+(wrong==""?"":", asked for and shown:"+wrong+" | "+Logged()));
 }
 static List<byte[]> Grays(string args){
  const int size=160*90;var raw=Ask(args+" -map 0:v:0 -fps_mode passthrough -vf setparams=range=tv,scale=160:90:flags=area+accurate_rnd -f rawvideo -pix_fmt gray pipe:1");
  return Enumerable.Range(0,raw.Length/size).Select(i=>{var one=new byte[size];Buffer.BlockCopy(raw,i*size,one,0,size);return one;}).ToList();
 }

 // ---- a film in very many parts
 // Saves and watches how much memory the programs take at most, in MB.
 static double Watched(Export export,out double took){
  var watch=Stopwatch.StartNew();var work=Task.Run((Action)export.Make);double most=0;
  var running=(List<Process>)Peek(export,"running");var gate=Peek(export,"gate");
  while(!work.Wait(20)){
   double all=0;
   lock(gate)foreach(var p in running)try{p.Refresh();all+=p.PagedMemorySize64/1e6;}catch(InvalidOperationException){}
   most=Math.Max(most,all);
  }
  took=watch.Elapsed.TotalSeconds;
  return most;
 }
 // The same number of pictures in more and more parts. Takes a film.
 static void Many(string file,int quality){
  var film=Film.Read(file);const int pictures=600;
  foreach(int n in new[]{1,5,20,60,300}){
   var parts=new List<Part>();int each=pictures/n,step=(film.Count-7)/n;
   if(each>=step)break;
   for(int i=0;i<n;i++)parts.Add(new Part(i*step+7,i*step+7+each));
   var o=new Order{Film=film,Quality=(Quality)quality,Codec=1,Mode=RateMode.Average,Megabits=60,Target=At("many.mp4"),Parts=parts.ToArray()};
   File.Delete(o.Target);double took;
   double most=Watched(new Export(o),out took);
   Console.WriteLine("   {0,3} parts: {1:0.0} s, {2:0} MB, {3} pictures",n,took,most,Film.Read(o.Target).Count);
  }
 }
}
