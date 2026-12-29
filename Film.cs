using System;
using System.IO;
using System.Text;
using System.Linq;
using System.Threading;
using System.Globalization;
using System.Collections.Generic;
using System.Text.RegularExpressions;

// What is in a film: when each of its pictures is shown, which of them need no others, and what else the editor asks for.
sealed class Film {
 public string Path;
 public long[] Times;            // when each picture is shown, in microseconds from the beginning, in this order
 public bool[] Key;
 public long Length;             // microseconds
 public int Width,Height;        // as it is seen: turned the way the file asks for
 public string Kind="";          // the name of the codec
 public int Rate=60,Part=1;      // pictures a second, as a fraction
 public bool Even;               // the pictures follow each other at this rate
 public bool Straight;           // no picture refers to a later one
 public double Megabits;         // a second, only the pictures
 public bool Sound,Voice;        // Voice: a clip of the overlay, which has the microphone on a track of its own
 public bool Premiere;           // exported by it, see the filter for 8K
 public bool Plain;              // neither turned nor with pixels that are not square
 public long Decoded;            // when the last picture of an MP4 has been decoded, by the same clock. VLC finds no place behind it
 // Moments by the file's own clock: the beginning of this film, what ffmpeg calls its beginning, and where it begins to
 // count if it reads nothing but the pictures or nothing but the sound.
 public long Zero,Start,Seen,Heard;
 public bool Indexed;            // the file says where its key frames are
 public bool Loose;              // an MPEG stream: after a jump, neither the first pictures nor their times are right
 public bool Adrift;             // an Ogg file: after a jump, nobody knows for sure to which moment the sound belongs
 public int Count{get{return Times.Length;}}
 public double Speed{get{return Rate/(double)Part;}}
 // When a picture begins. The one after the last is the end of the film.
 public long At(int picture){return picture>=Times.Length?Length:Times[Math.Max(0,picture)];}
 // The picture that is on the screen at this moment.
 public int On(long time){
  int i=Array.BinarySearch(Times,time);
  return Math.Max(0,Math.Min(Times.Length-1,i>=0?i:~i-1));
 }
 int[] keys;                     // the key frame that each picture needs
 public int KeyBefore(int picture){return keys[picture];}
 public const long Shy=135000;   // so close to the beginning it is not sent anywhere: it could look for a place before that
 const int Few=9;                // so many pictures are no way to go. An AVI whose pictures begin later than its sound miscounts after a jump to them
 // What ffmpeg has to be told to begin at this moment. For it, that is 0 then, or else a moment that comes back here.
 public string Jump(long moment,bool sound,out long zero){
  long to=moment<Shy?0:Math.Max(0,moment+Zero-Start);
  zero=Math.Max(Start+to,sound?Heard:Seen)-Zero;
  return to>0?"-ss "+Seconds(to)+" ":"";
 }
 public static string Seconds(long us){return (us/1000000M).ToString("0.######",CultureInfo.InvariantCulture);}
 // A filter that puts the sound where it belongs if ffmpeg counts from another moment.
 public static string Later(long us){return us>0?"asetpts=PTS+"+Seconds(us)+"/TB,":"";}
 // Tells ffmpeg where to begin for a picture, and how to find pictures from there on.
 public struct Way {
  public string Jump;
  public long From;              // the moment that ffmpeg calls 0
  int first;                     // the picture that it counts from
  public static Way To(Film film,int picture){
   var way=new Way();long from=0;
   // An MPEG stream is read from its beginning: nobody knows for sure where a jump ends.
   if(!film.Loose){
    // It goes to a key frame that is stored before that moment, and if pictures are stored in another order than they are
    // shown, that can already be the next one.
    int key=film.keys[picture];
    way.first=film.Straight&&film.Indexed?picture:film.At(key)<Shy?0:key;
    if(way.first<Few)way.first=0;
    // Some files count time in whole pictures, and what is told is rounded to that.
    if(way.first>0)from=(film.At(way.first-1)+3*film.At(way.first))/4;
   }
   way.Jump=film.Jump(from,false,out way.From);
   if(way.Jump=="")way.first=0;
   return way;
  }
  // For the filter trim: these pictures and no others.
  public string Trim(int from,int to){return "trim=start_frame="+(from-first)+":end_frame="+(to-first);}
 }
 // Not every film says what its numbers mean. Players go by the size then, and what is made of a film can have another one.
 // So this says it, a filter for ffmpeg. A film in red, green and blue gets the numbers that all others have.
 string tint;
 // The rest is known when Tint has been asked for: how the pixels are stored, as ffmpeg calls it, what the film says about its
 // matrix, its primaries and its curve, and whether it was made for bright monitors. Hybrid: in the way of television.
 public string Pixels="",Matrix="",Primaries="",Curve="";
 public bool Bright,Hybrid;
 public string Tint{get{
  if(tint==null)using(var p=Tools.Begin(Tools.Ffmpeg,"-nostdin -hide_banner -i \""+Path+"\"",Path)){tint=Meaning(p.StandardError.ReadToEnd());p.WaitForExit();}
  return tint;
 }}
 string Meaning(string words){
  var said=Regex.Match(words,@": Video: .*?, (\w+)(?:\((.*?)\))?, \d+x\d+");string kind=Pixels=said.Groups[1].Value,more=said.Groups[2].Value;
  var three=Regex.Match(more,@"([\w-]+)/([\w-]+)/([\w-]+)");string all=Regex.Match(more,@"(?:^|, )((?:bt|smpte|fcc|ycgco)[\w-]*)").Groups[1].Value;
  Func<int,string> name=i=>(three.Success?three.Groups[i].Value:all).Replace("unknown","");
  Matrix=name(1);Primaries=name(2);Curve=name(3);Hybrid=Curve=="arib-std-b67";Bright=Hybrid||Curve=="smpte2084";
  if(Regex.IsMatch(kind,"^(0|a|x2)?(rgb|bgr|gbr)|^pal8")){
   Matrix="gbr";
   return ",scale=out_color_matrix=bt709:out_range=tv:flags=bicubic+accurate_rnd+full_chroma_inp,format=yuv420p,setparams=color_primaries=bt709:color_trc=bt709";
  }
  if(Regex.IsMatch(more,@"(^|, )(bt|smpte|fcc|ycgco|chroma|ictcp)"))return "";
  string usual=(Plain?Height:Math.Min(Width,Height))<720?"smpte170m":"bt709";
  return ",setparams=range="+(more.StartsWith("pc")?"pc":"tv")+":colorspace="+usual+":color_primaries="+usual+":color_trc="+usual;
 }
 // Only what a table in the file tells, that is a matter of milliseconds. Null if there is none.
 public static Film Quick(string path){
  Film film=null;
  try{film=new Table(path).Read();}
  catch(InvalidDataException){}catch(IOException){}catch(UnauthorizedAccessException){}catch(IndexOutOfRangeException){}catch(ArgumentException){}catch(OverflowException){}
  if(film!=null){film.Path=path;film.Indexed=true;film.Measure();}
  return film;
 }
 // Throws if the file has no pictures or cannot be read.
 public static Film Read(string path,CancellationToken stop=default(CancellationToken)){
  var film=Quick(path);
  if(film!=null)return film;
  film=Listed(path,stop);
  film.Path=path;
  film.Measure();
  return film;
 }
 static readonly int[][] usual={new[]{24000,1001},new[]{24,1},new[]{25,1},new[]{30000,1001},new[]{30,1},new[]{48,1},new[]{50,1},new[]{60000,1001},new[]{60,1},new[]{72,1},new[]{75,1},
  new[]{90,1},new[]{100,1},new[]{120000,1001},new[]{120,1},new[]{144,1},new[]{165,1},new[]{240,1}};
 // The rate follows from the times. Files often round them, some to a thousandth of a second.
 void Measure(){
  int n=Times.Length;
  keys=new int[n];
  for(int i=1;i<n;i++)keys[i]=Key[i]?i:keys[i-1];
  if(n<2){Even=true;return;}
  double each=(Times[n-1]-Times[0])/(double)(n-1);
  if(!Fits(each)){
   // Uneven: the usual distance counts, not the average of all. It can be rounded, so it is the average of those like it.
   var gaps=new long[n-1];
   for(int i=1;i<n;i++)gaps[i-1]=Times[i]-Times[i-1];
   Array.Sort(gaps);double usually=gaps[gaps.Length/2];
   each=Math.Max(1000,gaps.Where(g=>Math.Abs(g-usually)<=Math.Max(.1*usually,1100)&&g>.5*usually).Average());
  }else Even=true;
  double rate=1e6/each;
  // How far off the measured rate can be because of the rounding.
  double loose=Even?Math.Max(2e-5,2000.0/Math.Max(1,Times[n-1]-Times[0])):.02;
  var near=usual.OrderBy(u=>Math.Abs(u[0]/(double)u[1]/rate-1)).First();
  if(Math.Abs(near[0]/(double)near[1]/rate-1)<loose){Rate=near[0];Part=near[1];}
  else if(Math.Abs(Math.Round(rate)/rate-1)<loose&&Math.Round(rate)>=1){Rate=(int)Math.Round(rate);Part=1;}
  else{Rate=(int)Math.Round(rate*1000);Part=1000;}
 }
 // For the copy of an MPEG stream. Now and then a time in there is wrong, and a jump to such a place ends beside it. So only
 // those key frames count that have even times around them, the same as in the film.
 public void Doubt(Film film){
  double usual=1e6/Speed;var key=Key.Select((k,i)=>k&&film.Key[i]).ToArray();
  for(int i=0;i<Count;i++)if(Math.Abs(Times[i]-film.Times[i])>usual/4||i>0&&Math.Abs(Times[i]-Times[i-1]-usual)>usual/2)
   for(int near=Math.Max(0,i-5);near<Math.Min(Count,i+5);near++)key[near]=false;
  Key=key;Straight=false;Measure();
 }
 bool Fits(double each){
  double most=Math.Min(.3*each,2500);
  for(int i=0;i<Times.Length;i++)if(Math.Abs(Times[i]-Times[0]-i*each)>most)return false;
  return true;
 }

 // ---- MP4 and MOV have a table of all pictures at the beginning or at the end, so that nothing else has to be read
 sealed class Table {
  struct Box {public string Name;public int From,To;}
  sealed class Track {public string Handler,Name="";public long[] Times;public bool[] Key;public long Start,Length,Decoded,Bytes;public int Width,Height;public string Kind;public bool Straight,Plain;}
  readonly byte[] all;
  readonly string path;
  long scale;
  public Table(string path){this.path=path;all=Movie(path);}
  static byte[] Movie(string path){
   using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
    var head=new byte[16];
    for(long at=0;at+8<=file.Length;){
     file.Position=at;
     int got=file.Read(head,0,16);
     if(got<8)break;
     long size=Number(head,0,4);int skip=8;
     string name=Encoding.ASCII.GetString(head,4,4);
     if(at==0&&name!="ftyp"&&name!="moov"&&name!="mdat"&&name!="wide"&&name!="free")break;
     if(size==1){size=Number(head,8,8);skip=16;}
     if(size==0)size=file.Length-at;
     if(size<skip)break;
     if(name=="moov"){
      if(size>400000000||at+size>file.Length)break;
      var all=new byte[size-skip];
      file.Position=at+skip;
      for(int n=0;n<all.Length;){int part=file.Read(all,n,all.Length-n);if(part<=0)throw new InvalidDataException();n+=part;}
      return all;
     }
     at+=size;
    }
   }
   throw new InvalidDataException();
  }
  static long Number(byte[] from,int at,int bytes){
   long value=0;
   for(int i=0;i<bytes;i++)value=value<<8|from[at+i];
   return value;
  }
  long U(int at,int bytes=4){return Number(all,at,bytes);}
  int I(int at){return unchecked((int)U(at));}
  IEnumerable<Box> Inside(int from,int to){
   while(from+8<=to){
    long size=U(from);int skip=8;
    if(size==1){size=U(from+8,8);skip=16;}
    if(size==0)size=to-from;
    if(size<skip||from+size>to)yield break;
    yield return new Box{Name=Encoding.ASCII.GetString(all,from+4,4),From=from+skip,To=(int)(from+size)};
    from+=(int)size;
   }
  }
  bool Find(Box parent,string name,out Box found){
   foreach(var box in Inside(parent.From,parent.To))if(box.Name==name){found=box;return true;}
   found=new Box();return false;
  }
  Box Need(Box parent,string name){Box found;if(!Find(parent,name,out found))throw new InvalidDataException();return found;}
  public Film Read(){
   var whole=new Box{From=0,To=all.Length};Box box;
   if(Find(whole,"mvex",out box))return null;       // the table goes on between the pictures
   box=Need(whole,"mvhd");
   scale=U(box.From+(all[box.From]==1?20:12));
   var tracks=Inside(0,all.Length).Where(b=>b.Name=="trak").Select(One).Where(t=>t!=null).ToList();
   var video=tracks.FirstOrDefault(t=>t.Handler=="vide");
   if(video==null||video.Times.Length==0)return null;
   var sound=tracks.Where(t=>t.Handler=="soun").ToList();
   long start=sound.Select(t=>t.Start).Concat(new[]{video.Times[0]}).Min();
   var film=new Film{Zero=start,Start=start,Seen=start,Heard=start,Times=video.Times.Select(t=>t-start).ToArray(),Key=video.Key,Length=video.Length-start,Decoded=video.Decoded-start,Width=video.Width,Height=video.Height,Kind=video.Kind,Straight=video.Straight,Plain=video.Plain,
    Sound=sound.Count>0,Voice=sound.Count==3&&sound[0].Name=="All sound"&&sound[1].Name=="Game"&&sound[2].Name=="Microphone"};
   film.Megabits=video.Bytes*8.0/Math.Max(1,video.Length-video.Times[0]);
   film.Premiere=tracks.Any(t=>t.Name.IndexOf("Mainconcept",StringComparison.OrdinalIgnoreCase)>=0)||Has("Adobe Premiere")||Named(path,"Adobe Premiere");
   return film;
  }
  bool Has(string text){return Holds(all,all.Length,text);}
  static bool Holds(byte[] all,int length,string text){
   for(int i=0;i+text.Length<=length;i++){
    int n=0;
    while(n<text.Length&&all[i+n]==text[n])n++;
    if(n==text.Length)return true;
   }
   return false;
  }
  // Premiere writes its name into a box behind the pictures.
  static bool Named(string path,string text){
   using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
    var part=new byte[Math.Min(file.Length,200000)];
    file.Position=file.Length-part.Length;
    return Holds(part,file.Read(part,0,part.Length),text);
   }
  }
  Track One(Box trak){
   Box mdia=Need(trak,"mdia"),hdlr=Need(mdia,"hdlr"),mdhd=Need(mdia,"mdhd"),tkhd=Need(trak,"tkhd"),box;
   var made=new Track{Handler=Encoding.ASCII.GetString(all,hdlr.From+8,4)};
   if(made.Handler!="vide"&&made.Handler!="soun")return null;
   if(hdlr.To>hdlr.From+24)made.Name=Encoding.UTF8.GetString(all,hdlr.From+24,hdlr.To-hdlr.From-24).Trim('\0',' ');
   long unit=U(mdhd.From+(all[mdhd.From]==1?20:12)),empty=0,first=0,room=-1;
   if(unit<=0)throw new InvalidDataException();
   // An edit can make the track begin later or leave out its first pictures.
   Box edts;
   if(Find(trak,"edts",out edts)&&Find(edts,"elst",out box)){
    int version=all[box.From],wide=version==1?8:4;
    long edits=U(box.From+4);
    for(int i=0,at=box.From+8;i<edits;i++,at+=2*wide+4){
     long lasts=U(at,wide),from=wide==8?U(at+8,8):I(at+4);
     if(from<0&&room<0)empty+=lasts;
     else if(room<0){first=from;room=lasts;}
     else throw new InvalidDataException();          // several parts of the track: rare, and ffmpeg knows how
    }
   }
   made.Start=scale>0?empty*1000000/scale:0;
   if(made.Handler=="soun")return made;
   Box stbl=Need(Need(mdia,"minf"),"stbl"),stts=Need(stbl,"stts"),stsd=Need(stbl,"stsd"),stsz=Need(stbl,"stsz");
   int count=(int)U(stsz.From+8);
   if(U(stsz.From+4)>0)made.Bytes=U(stsz.From+4)*count;
   else for(int i=0;i<count;i++)made.Bytes+=U(stsz.From+12+4*i);
   made.Kind=Encoding.ASCII.GetString(all,stsd.From+12,4);
   made.Width=(int)U(stsd.From+40,2);made.Height=(int)U(stsd.From+42,2);
   int matrix=tkhd.From+(all[tkhd.From]==1?52:40);
   if(I(matrix)==0&&I(matrix+4)!=0){int side=made.Width;made.Width=made.Height;made.Height=side;}
   made.Plain=I(matrix)==65536&&I(matrix+4)==0&&I(matrix+12)==0&&I(matrix+16)==65536;
   foreach(var more in Inside(stsd.From+94,(int)(stsd.From+8+U(stsd.From+8))))if(more.Name=="pasp"&&U(more.From)!=U(more.From+4))made.Plain=false;
   var shown=new long[count];var lasting=new long[count];
   long time=0;int n=0;
   for(int i=0;i<U(stts.From+4);i++){
    long many=U(stts.From+8+8*i),each=U(stts.From+12+8*i);
    for(long k=0;k<many&&n<count;k++,n++){shown[n]=time;lasting[n]=each;time+=each;}
   }
   if(n<count)throw new InvalidDataException();
   if(Find(stbl,"ctts",out box))
    for(int i=0,k=0;i<U(box.From+4);i++){
     long many=U(box.From+8+8*i);int by=I(box.From+12+8*i);
     for(long j=0;j<many&&k<count;j++)shown[k++]+=by;
    }
   var alone=new bool[count];
   if(!Find(stbl,"stss",out box))for(int i=0;i<count;i++)alone[i]=true;
   else for(int i=0;i<U(box.From+4);i++){long at=U(box.From+8+4*i)-1;if(at>=0&&at<count)alone[at]=true;}
   made.Straight=true;
   for(int i=1;i<count;i++)if(shown[i]<=shown[i-1]){made.Straight=false;break;}
   long last=room<0||scale<=0?long.MaxValue:first+(room*unit+scale/2)/scale;
   var order=Enumerable.Range(0,count).Where(i=>shown[i]>=first&&(room<=0||shown[i]<last)).ToArray();
   if(!made.Straight)order=order.OrderBy(i=>shown[i]).ToArray();
   if(order.Length==0)throw new InvalidDataException();
   first=shown[order[0]];                            // an edit that begins between two pictures: ffmpeg shows the next one at once
   // What comes before the first key frame refers to pictures that are not there.
   long begins=shown[Math.Max(0,Array.IndexOf(alone,true))];
   if(begins>first)order=order.Where(i=>shown[i]>=begins).ToArray();
   if(order.Length==0)throw new InvalidDataException();
   made.Times=order.Select(i=>made.Start+Micro(shown[i]-first,unit)).ToArray();
   made.Key=order.Select(i=>alone[i]).ToArray();
   int end=order[order.Length-1];
   made.Length=made.Start+Micro(shown[end]+lasting[end]-first,unit);made.Decoded=made.Start+Micro(time-first,unit);
   return made;
  }
  static long Micro(long time,long unit){return time/unit*1000000+(time%unit*1000000+unit/2)/unit;}
 }

 // ---- every other file has to be read from the beginning to the end
 static Film Listed(string path,CancellationToken stop){
  var film=new Film();
  var shown=new List<long>();var alone=new List<bool>();var decoded=new List<long>();
  double unit=0;long end=0,bytes=0,begins=long.MaxValue;string words;   // begins: the first key frame, even if it is not to be shown
  bool blind=false;var known=new List<bool>();     // blind: it only says when each picture is decoded, not when it is shown
  film.Straight=true;
  using(var p=Tools.Begin(Tools.Ffmpeg,"-nostdin -hide_banner -copyts -i \""+path+"\" -map 0:v:0 -c copy -f framecrc -",path))
  using(stop.Register(()=>Tools.Kill(p))){
   var told=p.StandardError.ReadToEndAsync();
   for(string line;(line=p.StandardOutput.ReadLine())!=null;){
    if(line.StartsWith("#")){
     string value=line.Substring(line.IndexOf(':')+1).Trim();
     var two=value.Split('/','x');
     if(line.StartsWith("#tb 0"))unit=1e6*double.Parse(two[0],CultureInfo.InvariantCulture)/double.Parse(two[1],CultureInfo.InvariantCulture);
     if(line.StartsWith("#codec_id 0"))film.Kind=value;
     if(line.StartsWith("#dimensions 0")){film.Width=int.Parse(two[0]);film.Height=int.Parse(two[1]);}
     continue;
    }
    var fields=line.Split(',');
    long at,lasts,size,put;
    if(fields.Length<6||!long.TryParse(fields[1],out put)||!long.TryParse(fields[2],out at)||!long.TryParse(fields[3],out lasts)||!long.TryParse(fields[4],out size))continue;
    bool timed=at!=long.MinValue;
    if(!timed){blind=true;at=put;}
    int flags=1;
    // Only packets that are no plain key frames have flags there.
    foreach(string field in fields.Skip(6))if(field.Trim().StartsWith("F=0x"))flags=int.Parse(field.Trim().Substring(4),NumberStyles.HexNumber);
    bytes+=size;
    long time=(long)Math.Round(at*unit);
    if((flags&1)!=0&&begins==long.MaxValue)begins=time;
    if((flags&4)!=0)continue;                        // not to be shown
    if(shown.Count>0&&time<=shown[shown.Count-1])film.Straight=false;
    shown.Add(time);alone.Add((flags&1)!=0);decoded.Add((long)Math.Round(put*unit));known.Add(timed);
    end=Math.Max(end,(long)Math.Round((at+lasts)*unit));
   }
   p.WaitForExit();
   stop.ThrowIfCancellationRequested();
   words=told.Result;
   if(shown.Count==0)throw new IOException("There is no video in this file.");
   // Streams put together, one behind the other: a moment is not enough to find a picture.
   foreach(Match m in Regex.Matches(words,@"Non-monotonic DTS; previous: (-?\d+), current: (-?\d+)"))
    if((long.Parse(m.Groups[1].Value)-long.Parse(m.Groups[2].Value))*unit>1000000)throw new IOException("Its clock jumps back.");
   film.Sound=words.Contains(": Audio: ");
   film.Voice=String.Join("/",words.Split('\n').Select(s=>s.Trim()).Where(s=>s.StartsWith("handler_name")).Select(s=>s.Substring(s.IndexOf(':')+1).Trim()).Skip(1))=="All sound/Game/Microphone";
   film.Premiere=words.Contains("Adobe Premiere");
   // A film of a telephone that was held upright lies on its side in the file.
   int turned=words.IndexOf("rotation of ");
   if(turned>0){
    double by;
    if(double.TryParse(words.Substring(turned+12).Split(' ')[0],NumberStyles.Float,CultureInfo.InvariantCulture,out by)&&Math.Abs(Math.Abs(by)-90)<1){int side=film.Width;film.Width=film.Height;film.Height=side;}
   }
  }
  var times=shown.ToArray();var key=alone.ToArray();
  film.Loose=words.Contains("Input #0, mpeg");
  if(blind){
   if(film.Loose){
    // A picture that waits for others has no time of its own: it is shown when the next one that waits is decoded.
    long next=end;
    for(int i=times.Length-1;i>=0;i--){
     bool waits=!known[i]||times[i]>decoded[i];
     if(!known[i])times[i]=next;
     if(waits)next=decoded[i];
    }
    end+=times.Length>1?(end-decoded[0])/times.Length:0;
   }else{Guess(path,times,key,known,unit);end=Math.Max(end,times.Max()+(long)Math.Round(unit));}
   film.Straight=false;begins=long.MaxValue;
  }
  int one=Math.Max(0,Array.IndexOf(key,true));
  if(begins==long.MaxValue)begins=times[one];
  film.Indexed=words.Contains("Input #0, mov,")||words.Contains("Input #0, matroska,")||words.Contains("Input #0, avi,")&&!blind;
  // All times count from where the file begins, no matter which of its streams that is.
  film.Start=film.Seen=film.Heard=film.Zero=Said(words,", start: ");
  film.Adrift=words.Contains("Input #0, ogg");
  if(film.Loose||film.Adrift){                       // these begin with whatever is read of them
   film.Seen=Math.Max(film.Start,Said(words.Split('\n').FirstOrDefault(s=>s.Contains(": Video: ")),", start "));
   film.Heard=Math.Max(film.Start,Said(words.Split('\n').FirstOrDefault(s=>s.Contains(": Audio: ")),", start "));
  }
  end-=film.Start;begins-=film.Start;
  for(int i=0;i<times.Length;i++)times[i]-=film.Start;
  // What is shown before the first key frame refers to pictures that are not there.
  var there=Enumerable.Range(0,times.Length).Where(i=>times[i]>begins||i==one&&times[i]==begins).ToArray();
  if(there.Length<times.Length){times=there.Select(i=>times[i]).ToArray();key=there.Select(i=>key[i]).ToArray();}
  if(!film.Straight){
   // Those with the same time stay in the order in which they are stored.
   var order=Enumerable.Range(0,times.Length).OrderBy(i=>times[i]).ToArray();
   times=order.Select(i=>times[i]).ToArray();key=order.Select(i=>key[i]).ToArray();
  }
  long first=Math.Min(times[0],0);film.Zero+=first;
  // Two pictures cannot be shown at the same moment.
  for(int i=0;i<times.Length;i++){times[i]-=first;if(i>0&&times[i]<=times[i-1])times[i]=times[i-1]+1;}
  film.Times=times;film.Key=key;
  film.Length=Math.Max(end-first,times[times.Length-1]+1);
  film.Megabits=bytes*8.0/Math.Max(1,film.Length-times[0]);
  if(film.Width<=0||film.Height<=0)words=film.Seek(path);
  film.tint=film.Meaning(words);
  return film;
 }
 // If the first key frame is far from the beginning, only a picture that was decoded tells how large they are.
 string Seek(string path){
  using(var p=Tools.Begin(Tools.Ffmpeg,"-nostdin -hide_banner -i \""+path+"\" -map 0:v:0 -frames:v 1 -f framecrc -",path)){
   var told=p.StandardError.ReadToEndAsync();
   var size=Regex.Match(p.StandardOutput.ReadToEnd(),@"#dimensions 0: (\d+)x(\d+)");p.WaitForExit();
   if(size.Success){Width=int.Parse(size.Groups[1].Value);Height=int.Parse(size.Groups[2].Value);}
   return told.Result;
  }
 }
 // A number of seconds that ffmpeg tells behind this word.
 static long Said(string line,string word){
  int at=line==null?-1:line.LastIndexOf(word);double seconds;
  return at>=0&&double.TryParse(line.Substring(at+word.Length).Split(',',' ','(','\r','\n')[0],NumberStyles.Float,CultureInfo.InvariantCulture,out seconds)?(long)Math.Round(seconds*1e6):0;
 }
 // AVI with pictures between pictures: the others are shown after those that follow them, and ffmpeg shows each one or two
 // places later than it is stored. How many, only the first picture tells.
 static void Guess(string path,long[] times,bool[] key,List<bool> known,double unit){
  using(var p=Tools.Begin(Tools.Ffmpeg,"-nostdin -v error -i \""+path+"\" -map 0:v:0 -frames:v 1 -fps_mode passthrough -f framecrc -",path)){
   p.ErrorDataReceived+=(s,e)=>{};p.BeginErrorReadLine();
   long late=0;
   for(string line;(line=p.StandardOutput.ReadLine())!=null;){
    var fields=line.Split(',');
    if(!line.StartsWith("#")&&fields.Length>=6)long.TryParse(fields[2],out late);
   }
   p.WaitForExit();
   int n=times.Length,by=Math.Max(0,Array.FindIndex(times,t=>t>=(long)Math.Round(late*unit)));
   var stored=(long[])times.Clone();
   for(int i=0;i<n;i++)times[i]=i+by<n?stored[i+by]:stored[n-1]+(long)Math.Round((i+by-n+1)*unit);
  }
  for(int i=key.Length-2;i>=0;i--)if(key[i]){
   int to=i;
   while(to+1<key.Length&&known[to+1]&&!key[to+1])to++;
   if(to!=i){key[i]=false;key[to]=true;}
  }
 }
}
