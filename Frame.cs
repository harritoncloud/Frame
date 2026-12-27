using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Windows.Forms;
using System.Runtime.InteropServices;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Threading.Tasks;
using System.Linq;
using P=System.IntPtr;

class VLC {
 const string dll="libvlc.dll";
 [DllImport(dll)] static extern P libvlc_new(int n,P[] args);
 // VLC looks into all of its plugins at every start, unless it finds a list of them. The first start writes it.
 public static P Open(){
  if(File.Exists(Path.Combine(Application.StartupPath,@"plugins\plugins.dat")))return libvlc_new(0,null);
  P option=Marshal.StringToHGlobalAnsi("--reset-plugins-cache");
  try{return libvlc_new(1,new[]{option});}finally{Marshal.FreeHGlobal(option);}
 }
 [DllImport(dll)] public static extern P libvlc_media_player_new(P v);
 [DllImport(dll)] public static extern void libvlc_media_player_set_video_title_display(P p,int position,uint timeout);
 [DllImport(dll)] public static extern void libvlc_media_add_option(P media,byte[] option);
 [DllImport(dll)] public static extern P libvlc_media_new_path(P v,byte[] name);
 [DllImport(dll)] public static extern void libvlc_media_player_set_media(P p,P m);
 [DllImport(dll)] public static extern void libvlc_media_release(P m);
 [DllImport(dll)] public static extern void libvlc_media_player_set_hwnd(P p,P hwnd);
 [DllImport(dll)] public static extern int libvlc_media_player_play(P p);
 [DllImport(dll)] public static extern void libvlc_media_player_stop(P p);
 [DllImport(dll)] public static extern void libvlc_media_player_set_pause(P p,int paused);
 [DllImport(dll)] public static extern void libvlc_media_player_pause(P p);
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
// The look of the overlay's menu. Its colour and its size are chosen there and hold here too.
static class Skin {
 public const int Dark=0x0C0C0C,Light=0x3C3C3C,Rim=0x323232,Group=0x171717,Text=0xCDCDCD,Dim=0x989898,Red=0xD8403A;
 public static int Accent=0x9FCA2B;
 static int percent=100;
 // How many pixels one unit has: more on a finer monitor, though not in proportion.
 public static float Scale(int screen){return (.5f+screen/2160f)*percent/100;}
 public static void Load(){
  string path=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),@"Frame\settings.ini");
  try{
   using(var reader=new StreamReader(new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))){
    for(string line;(line=reader.ReadLine())!=null;){
     var parts=line.Split('=');int value;
     if(parts.Length!=2||!int.TryParse(parts[1],out value))continue;
     if(parts[0]=="color")Accent=value&0xFFFFFF;
     if(parts[0]=="panelScale")percent=Math.Max(60,Math.Min(160,value));
    }
   }
  }catch(IOException){}catch(UnauthorizedAccessException){}
 }
 public static int Gray(float value){return (int)value*0x10101;}
 public static int Shade(int rgb,float by){
  int made=0;
  for(int s=0;s<24;s+=8)made|=Math.Max(0,Math.Min(255,(rgb>>s&255)+(int)by))<<s;
  return made;
 }
 public static int Mix(int from,int to,float t){
  int made=0;
  for(int s=0;s<24;s+=8){int a=from>>s&255,b=to>>s&255;made|=(int)(a+(b-a)*t+.5f)<<s;}
  return made;
 }
}
[StructLayout(LayoutKind.Sequential)]
struct BitmapHeader {
 public int size,width,height;
 public ushort planes,bits;
 public int compression,bytes,x,y,used,important;
 // Four bytes for a pixel, the first line on top.
 public BitmapHeader(int w,int h){
  size=40;width=w;height=-h;planes=1;bits=32;
  compression=bytes=x=y=used=important=0;
 }
}
static class Gdi {
 const string dll="gdi32.dll";
 [DllImport(dll)] public static extern P CreateCompatibleDC(P dc);
 [DllImport(dll)] public static extern P SelectObject(P dc,P thing);
 [DllImport(dll)] public static extern bool DeleteObject(P thing);
 [DllImport(dll)] public static extern bool DeleteDC(P dc);
 [DllImport(dll)] public static extern bool GdiFlush();
 [DllImport(dll)] public static extern int SetTextColor(P dc,int color);
 [DllImport(dll)] public static extern int SetBkMode(P dc,int mode);
 [DllImport(dll)] public static extern P CreateDIBSection(P dc,ref BitmapHeader header,uint usage,out P data,P section,uint offset);
 [DllImport(dll)] public static extern int SetDIBitsToDevice(P dc,int x,int y,int w,int h,int fromX,int fromY,int first,int lines,int[] pixels,ref BitmapHeader header,uint usage);
 [DllImport(dll,CharSet=CharSet.Unicode)] public static extern bool GetTextExtentPoint32(P dc,string text,int length,out Size size);
 [DllImport(dll,CharSet=CharSet.Unicode)] public static extern bool ExtTextOut(P dc,int x,int y,int options,P area,string text,int length,P steps);
 [DllImport(dll,CharSet=CharSet.Unicode)] public static extern P CreateFont(int height,int width,int escapement,int orientation,int weight,int italic,int underline,int strike,
  int charset,int precision,int clipping,int quality,int pitch,string face);
}
// Letters as Windows draws them on whole pixels, kept as masks that take any colour.
sealed class Letters {
 public const int Pad=3;  // the strokes of a letter can begin before it
 public int Width,Height;
 public byte[] Cover;
 const int Room=2048,High=96;
 static P dc,data;
 static readonly Dictionary<int,P> fonts=new Dictionary<int,P>();
 static readonly Dictionary<string,Letters> known=new Dictionary<string,Letters>();
 static void Choose(int size,bool bold){
  if(dc==P.Zero){
   var header=new BitmapHeader(Room,High);
   dc=Gdi.CreateCompatibleDC(P.Zero);
   Gdi.SelectObject(dc,Gdi.CreateDIBSection(dc,ref header,0,out data,P.Zero,0));
   Gdi.SetTextColor(dc,0xFFFFFF);Gdi.SetBkMode(dc,1);
  }
  int key=bold?-size:size;P font;
  if(!fonts.TryGetValue(key,out font))fonts[key]=font=Gdi.CreateFont(-size,0,0,0,bold?700:400,0,0,0,1,0,0,5,0,"Verdana");
  Gdi.SelectObject(dc,font);
 }
 public static Size Measure(string text,int size,bool bold){
  Choose(size,bold);
  Size room;Gdi.GetTextExtentPoint32(dc,text,text.Length,out room);
  return room;
 }
 public static Letters Of(string text,int size,bool bold){
  string key=(bold?"b":"r")+size+" "+text;Letters made;
  if(known.TryGetValue(key,out made))return made;
  if(known.Count>300)known.Clear();
  var room=Measure(text,size,bold);
  made=new Letters{Width=Math.Min(Room,room.Width+2*Pad),Height=Math.Min(High,room.Height)};
  made.Cover=new byte[made.Width*made.Height];
  var line=new int[made.Width];
  for(int y=0;y<made.Height;y++)Marshal.Copy(line,0,data+y*Room*4,line.Length);
  Gdi.ExtTextOut(dc,Pad,0,0,P.Zero,text,text.Length,P.Zero);Gdi.GdiFlush();
  for(int y=0;y<made.Height;y++){
   Marshal.Copy(data+y*Room*4,line,0,line.Length);
   // The three colours are thirds of a pixel. Their average is what the menu shows.
   for(int x=0;x<line.Length;x++)made.Cover[y*made.Width+x]=(byte)(((line[x]>>16&255)+(line[x]>>8&255)+(line[x]&255)+1)/3);
  }
  return known[key]=made;
 }
 // The symbols of Windows are smooth and need no whole pixels.
 public static Letters Symbol(char symbol,float size){
  string key="s"+size+symbol;Letters made;
  if(known.TryGetValue(key,out made))return made;
  int n=(int)Math.Ceiling(size)+2;
  made=new Letters{Width=n,Height=n,Cover=new byte[n*n]};
  using(var picture=new Bitmap(n,n,PixelFormat.Format32bppArgb))
  using(var font=new Font("Segoe MDL2 Assets",size,GraphicsUnit.Pixel)){
   using(var g=Graphics.FromImage(picture)){
    g.TextRenderingHint=TextRenderingHint.AntiAlias;
    g.DrawString(symbol.ToString(),font,Brushes.White,(n-size)/2,(n-size)/2,StringFormat.GenericTypographic);
   }
   for(int y=0;y<n;y++)for(int x=0;x<n;x++)made.Cover[y*n+x]=picture.GetPixel(x,y).A;
  }
  return known[key]=made;
 }
}
enum Side {Left,Middle,Right}
// A picture in memory, drawn with rectangles and letters only. It counts in units, and every edge falls on a whole pixel.
sealed class Canvas {
 public readonly int Width,Height;      // in pixels
 public readonly int[] Pixels;          // premultiplied
 public readonly float Scale,W,H,Line;  // Line: the width of a thin line
 public static List<string> Shortened=null;  // checks collect here what did not fit
 Rectangle clip;
 public Canvas(int width,int height,float scale){
  Width=width;Height=height;Scale=scale;Pixels=new int[width*height];
  W=width/scale;H=height/scale;Line=Thin(scale)/scale;clip=new Rectangle(0,0,width,height);
 }
 public static int Thin(float scale){return Math.Max(1,(int)Math.Round(scale*.8f));}
 public void Clear(){Array.Clear(Pixels,0,Pixels.Length);}
 int At(float v){return (int)Math.Floor(v*Scale+.5f);}
 public float Snap(float v){return At(v)/Scale;}
 public RectangleF Snap(RectangleF r){return new RectangleF(Snap(r.X),Snap(r.Y),Snap(r.Width),Snap(r.Height));}
 Rectangle Whole(RectangleF r){return new Rectangle(At(r.X),At(r.Y),At(r.Width),At(r.Height));}
 static int Ink(int rgb,int a){
  if(a>=255)return rgb|unchecked((int)0xFF000000);
  return a<<24|((rgb>>16&255)*a+127)/255<<16|((rgb>>8&255)*a+127)/255<<8|((rgb&255)*a+127)/255;
 }
 static uint Part(uint two,uint a){two=two*a+0x800080;return two+(two>>8&0xFF00FF);}
 static int Weaken(int pixel,uint a){
  return (int)(Part((uint)pixel&0xFF00FF,a)>>8&0xFF00FF|Part((uint)pixel>>8&0xFF00FF,a)&0xFF00FF00);
 }
 static int Over(int under,int ink){
  uint rest=255-((uint)ink>>24);
  return rest==0?ink:ink+Weaken(under,rest);
 }
 public void Fill(RectangleF r,int rgb,float a=1){Gradient(r,rgb,rgb,a);}
 public void Gradient(RectangleF r,int upper,int lower,float a=1){
  var whole=Whole(r);var part=Rectangle.Intersect(whole,clip);
  for(int y=part.Top;y<part.Bottom;y++){
   int ink=Ink(upper==lower?upper:Skin.Mix(upper,lower,(y-whole.Top+.5f)/whole.Height),(int)(a*255+.5f));
   int i=y*Width+part.Left,end=i+part.Width;
   if(a>=1)for(;i<end;i++)Pixels[i]=ink;
   else for(;i<end;i++)Pixels[i]=Over(Pixels[i],ink);
  }
 }
 // A frame on the inner side.
 public void Edge(RectangleF r,int rgb,int lines=1,float a=1){
  r=Snap(r);float d=Line*lines;
  Fill(new RectangleF(r.X,r.Y,r.Width,d),rgb,a);Fill(new RectangleF(r.X,r.Bottom-d,r.Width,d),rgb,a);
  Fill(new RectangleF(r.X,r.Y+d,d,r.Height-2*d),rgb,a);Fill(new RectangleF(r.Right-d,r.Y+d,d,r.Height-2*d),rgb,a);
 }
 // The coloured line along the top of a window, two lines high.
 public void Rainbow(RectangleF r){
  var whole=Whole(r);int d=Thin(Scale);
  for(int x=Math.Max(whole.Left,clip.Left);x<Math.Min(whole.Right,clip.Right);x++){
   float t=2*(x-whole.Left+.5f)/whole.Width;
   int color=t<1?Skin.Mix(0x37B1DA,0xCC46CD,t):Skin.Mix(0xCC46CD,0xCCE335,t-1),dark=Skin.Mix(0,color,.53f);
   for(int y=Math.Max(whole.Top,clip.Top);y<Math.Min(whole.Top+2*d,clip.Bottom);y++)Pixels[y*Width+x]=Ink(y<whole.Top+d?color:dark,255);
  }
 }
 // The background of the menu.
 static readonly int[] pattern={8,10,2,10};
 public void Dots(RectangleF r){
  var whole=Whole(r);var part=Rectangle.Intersect(whole,clip);
  int d=Thin(Scale),light=Ink(0x141414,255),dark=Ink(0x0C0C0C,255);
  for(int y=part.Top;y<part.Bottom;y++){
   int line=pattern[(y-whole.Top)/d&3];
   for(int x=part.Left;x<part.Right;x++)Pixels[y*Width+x]=(line&8>>((x-whole.Left)/d&3))!=0?dark:light;
  }
 }
 void Stamp(Letters mask,int left,int top,int rgb,float a){
  int strength=(int)(a*255+.5f);
  for(int y=Math.Max(0,clip.Top-top);y<Math.Min(mask.Height,clip.Bottom-top);y++)
   for(int x=Math.Max(0,clip.Left-left);x<Math.Min(mask.Width,clip.Right-left);x++){
    int cover=mask.Cover[y*mask.Width+x]*strength/255;
    if(cover==0)continue;
    int i=(top+y)*Width+left+x;
    Pixels[i]=Over(Pixels[i],Ink(rgb,cover));
   }
 }
 int Tall(float size){return Math.Max(6,(int)Math.Round(size*Scale));}
 public float Measure(string text,float size,bool bold=false){return Letters.Measure(text,Tall(size),bold).Width/Scale;}
 // One line, vertically centred, shortened if it does not fit. An outline keeps it readable on anything.
 public void Write(string text,RectangleF r,float size,int rgb,bool bold=false,Side side=Side.Left,bool shadow=false,bool outline=false,float a=1){
  if(String.IsNullOrEmpty(text))return;
  int tall=Tall(size),width=Letters.Measure(text,tall,bold).Width,d=Thin(Scale);
  var area=Whole(r);
  if(width>area.Width){
   if(Shortened!=null)Shortened.Add(text);
   int length=text.Length;
   while(length>1&&(width=Letters.Measure(text.Substring(0,length)+"…",tall,bold).Width)>area.Width)length--;
   text=text.Substring(0,length)+"…";
  }
  var mask=Letters.Of(text,tall,bold);
  int left=(side==Side.Left?area.Left:side==Side.Right?area.Right-width:area.Left+(area.Width-width)/2)-Letters.Pad,top=area.Top+(area.Height-mask.Height)/2;
  if(shadow)Stamp(mask,left+d,top+d,0,.75f*a);
  if(outline)foreach(var by in new[]{new Point(-d,0),new Point(d,0),new Point(0,-d),new Point(0,d),new Point(d,d)})Stamp(mask,left+by.X,top+by.Y,0,.7f*a);
  Stamp(mask,left,top,rgb,a);
 }
 // The lines that a text needs in this width.
 public List<string> Wrap(string text,float width,float size){
  var lines=new List<string>();
  foreach(string part in text.Split('\n')){
   string line="";
   foreach(string word in part.Trim().Split(' ')){
    string longer=line.Length==0?word:line+" "+word;
    if(line.Length>0&&Measure(longer,size)>width){lines.Add(line);line=word;}else line=longer;
   }
   lines.Add(line);
  }
  return lines;
 }
 public const char Pause='\uF8AE';
 public void Sign(char symbol,float x,float y,float size,int rgb,float a=1){
  if(symbol==Pause){
   // Two equal strokes. Those of the font lie between the pixels.
   float w=Snap(size*.15f),gap=Snap(size*.22f),h=Snap(size*.74f),left=Snap(x-w-gap/2),top=Snap(y-h/2);
   Fill(new RectangleF(left,top,w,h),rgb,a);Fill(new RectangleF(left+w+gap,top,w,h),rgb,a);
   return;
  }
  var mask=Letters.Symbol(symbol,size*Scale);
  Stamp(mask,(int)Math.Round(x*Scale-mask.Width/2f),(int)Math.Round(y*Scale-mask.Height/2f),rgb,a);
 }
 public void Picture(Bitmap picture,float x,float y){
  int left=At(x),top=At(y);
  for(int j=0;j<picture.Height;j++)for(int i=0;i<picture.Width;i++){
   if(!clip.Contains(left+i,top+j))continue;
   var c=picture.GetPixel(i,j);int at=(top+j)*Width+left+i;
   Pixels[at]=Over(Pixels[at],Ink(c.ToArgb()&0xFFFFFF,c.A));
  }
 }
 public void Clip(RectangleF r,Action draw){
  var before=clip;clip=Rectangle.Intersect(clip,Whole(r));
  draw();clip=before;
 }
 // What is drawn inside this area shines through as a whole.
 public void Veil(RectangleF r,float opacity,Action draw){
  if(opacity>=1){draw();return;}
  var area=Rectangle.Intersect(Whole(r),clip);
  var under=new int[area.Width*area.Height];
  for(int y=0;y<area.Height;y++){
   int i=(area.Top+y)*Width+area.Left;
   Array.Copy(Pixels,i,under,y*area.Width,area.Width);Array.Clear(Pixels,i,area.Width);
  }
  draw();
  for(int y=0,k=0;y<area.Height;y++)for(int x=0;x<area.Width;x++,k++){
   int i=(area.Top+y)*Width+area.Left+x;
   Pixels[i]=Over(under[k],Weaken(Pixels[i],(uint)(opacity*255+.5f)));
  }
 }
}
struct Touch {public bool Hover,Held,Began,Ended,Clicked;public float Glow;}
// Controls in the manner of the menu. Every picture is drawn from scratch, and a control reacts while it is being drawn.
sealed class Board {
 static readonly Stopwatch clock=Stopwatch.StartNew();
 public Canvas C;
 public Cursor Pointer=Cursors.Default;
 public bool Above;                                // hints appear above the pointer instead of below it
 public float Top;                                 // the highest thing in the picture, only kept if there is room above
 public readonly Dictionary<string,RectangleF> Places=new Dictionary<string,RectangleF>();  // where the controls are
 readonly Dictionary<string,float> values=new Dictionary<string,float>();
 readonly List<Action> after=new List<Action>();
 float x=-9999,y=-9999,step;                       // the pointer, and the seconds since the last picture
 bool down,pressed,released,again;
 string active;
 long time,due;
 public float X{get{return x;}}
 public void Move(float toX,float toY){x=toX;y=toY;due=0;}
 public void Leave(){if(!down)Move(-9999,-9999);}
 public void Press(bool on){
  if(on==down)return;
  down=on;due=0;
  if(on)pressed=true;else released=true;
 }
 public bool Due{get{return clock.ElapsedMilliseconds>=due;}}   // time for the next picture
 public bool Resting{get{return due==long.MaxValue;}}
 public void Wake(long ms){due=Math.Min(due,time+Math.Max(0,ms));}
 public void Later(Action task){after.Add(task);}               // what a click does waits until the picture is finished
 public Action[] Tasks(){var all=after.ToArray();after.Clear();return all;}
 public void Draw(Canvas canvas,Action<Board> paint){
  for(int i=0;i<3;i++){
   long now=clock.ElapsedMilliseconds;
   step=now-time>60?.016f:(now-time)/1000f;        // after a rest a movement begins now
   time=now;due=long.MaxValue;again=false;
   C=canvas;C.Clear();Top=C.H;Pointer=Cursors.Default;
   Places.Clear();hint=null;
   paint(this);
   List();Explain();
   if(released)active=null;
   pressed=released=false;
   if(!again)break;                                // a click has changed something that was drawn before
  }
 }
 // Lights up and goes out evenly.
 public float Fade(string id,bool on,float ms=90){
  float v;values.TryGetValue(id,out v);
  values[id]=v=Math.Max(0,Math.Min(1,v+(on?step:-step)*1000/ms));
  if(v!=(on?1:0))due=0;
  return v;
 }
 public Touch On(string id,RectangleF r,bool enabled=true){
  var t=new Touch();
  Places[id]=r;
  bool within=enabled&&(open==null||inList)&&r.Contains(x,y);
  t.Hover=within&&(active==null||active==id);
  if(t.Hover)Pointer=Cursors.Hand;
  if(t.Hover&&pressed&&active==null){active=id;t.Began=true;}
  t.Held=active==id&&down;
  t.Ended=active==id&&released;
  t.Clicked=t.Ended&&within;
  if(t.Clicked)again=true;
  t.Glow=Fade(id,t.Hover||t.Held);
  return t;
 }
 public static RectangleF Inset(RectangleF r,float dx,float dy){return new RectangleF(r.X+dx,r.Y+dy,r.Width-2*dx,r.Height-2*dy);}
 static RectangleF Inset(RectangleF r,float d){return Inset(r,d,d);}
 // A symbol that can be clicked.
 public bool Sign(string id,RectangleF r,char symbol,float size,string hint=null,bool enabled=true,bool lit=false){
  var t=On(id,r,enabled);
  C.Sign(symbol,r.X+r.Width/2,r.Y+r.Height/2,size,lit?Skin.Accent:Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow),enabled?1:.35f);
  if(hint!=null)Hint(r,hint);
  return t.Clicked;
 }
 public bool Button(string id,RectangleF r,string label,string note=null,bool enabled=true){
  var t=On(id,r,enabled);r=C.Snap(r);
  float d=C.Line;int light=t.Held?-6:(int)(8*t.Glow);
  C.Fill(r,Skin.Dark);C.Fill(Inset(r,d),Skin.Rim);
  C.Gradient(Inset(r,2*d),Skin.Gray(0x23+light),Skin.Gray(0x1E+light));
  int color=enabled?Skin.Shade(Skin.Text,20*t.Glow):Skin.Gray(0x5A);
  if(note==null)C.Write(label,r,12,color,true,Side.Middle,true);
  else{
   C.Write(note,new RectangleF(r.X,r.Y,r.Width-9,r.Height),10,Skin.Gray(enabled?0x80:0x4A),false,Side.Right);
   C.Write(label,new RectangleF(r.X+11,r.Y,r.Width-11,r.Height),12,color,true,Side.Left,true);
  }
  return t.Clicked;
 }
 // A little square and what it stands for, y is the middle. Returns the value after the click.
 public bool Tick(string id,float left,float middle,string label,bool value,bool enabled=true){
  float width=C.Measure(label,12);
  var t=On(id,new RectangleF(left-5,middle-10,30+width,20),enabled);
  if(t.Clicked)value=!value;
  float on=Fade(id+" on",value),live=enabled?1:.4f,d=C.Line;int light=(int)(14*t.Glow);
  var box=C.Snap(new RectangleF(left,middle-4,8,8));
  C.Fill(box,Skin.Dark);
  C.Gradient(Inset(box,d),Skin.Mix(Skin.Gray(0x4E+light),Skin.Shade(Skin.Accent,light-3),on),Skin.Mix(Skin.Gray(0x34+light),Skin.Shade(Skin.Accent,light-37),on),live);
  C.Write(label,new RectangleF(left+20,middle-10,width+4,19),12,Skin.Shade(Skin.Text,22*t.Glow),false,Side.Left,false,false,live);
  return value;
 }
 public void Meter(RectangleF r,float part,string text=null,float glow=0){
  r=C.Snap(r);var inside=Inset(r,C.Line);
  C.Fill(r,Skin.Dark);C.Gradient(inside,Skin.Gray(0x34),Skin.Gray(0x44));
  float full=C.Snap(inside.Width*Math.Max(0,Math.Min(1,part)));
  Bar(new RectangleF(inside.X,inside.Y,full,inside.Height),glow);
  if(text==null)return;
  float half=C.Measure(text,11,true)/2+1,at=Math.Max(r.X+half,Math.Min(r.Right-half,inside.X+full));
  C.Write(text,new RectangleF(at-half,r.Y+r.Height/2-6,2*half+4,17),11,Skin.Gray(0xE6),true,Side.Left,false,true);
 }
 // The lit part of a meter.
 public void Bar(RectangleF r,float glow=0){C.Gradient(r,Skin.Shade(Skin.Accent,10*glow-6),Skin.Shade(Skin.Accent,10*glow-54));}
 // The frame of the menu with its coloured line. Returns the room inside.
 public RectangleF Window(RectangleF r){
  float d=C.Line;r=C.Snap(r);
  C.Edge(r,Skin.Dark);C.Edge(Inset(r,d),Skin.Light);C.Edge(Inset(r,2*d),Skin.Gray(0x28),3);C.Edge(Inset(r,5*d),Skin.Light);
  var inside=Inset(r,6*d);
  C.Dots(inside);
  C.Fill(new RectangleF(inside.X,inside.Y,inside.Width,4*d),Skin.Gray(0x06));
  C.Rainbow(new RectangleF(inside.X+d,inside.Y+d,inside.Width-2*d,2*d));
  return new RectangleF(inside.X,inside.Y+4*d,inside.Width,inside.Height-4*d);
 }
 // A frame with its name in the upper line.
 public void Group(RectangleF r,string title,int color=0x282828){
  r=C.Snap(r);
  float d=C.Line,from=C.Snap(r.X+10),to=C.Snap(from+C.Measure(title,12,true)+9);
  C.Fill(Inset(r,2*d),Skin.Group);
  for(int i=0;i<2;i++){
   var b=Inset(r,i*d);int line=i==0?Skin.Dark:color;
   C.Fill(new RectangleF(b.X,b.Y,from-b.X,d),line);C.Fill(new RectangleF(to,b.Y,b.Right-to,d),line);
   C.Fill(new RectangleF(b.X,b.Y,d,b.Height),line);C.Fill(new RectangleF(b.Right-d,b.Y,d,b.Height),line);
   C.Fill(new RectangleF(b.X,b.Bottom-d,b.Width,d),line);
  }
  C.Write(title,new RectangleF(from+4,r.Y-9,r.Width-14,19),12,Skin.Gray(0xCB),true,Side.Left,true);
 }
 // A box that tells what is chosen. A click opens a list.
 sealed class Choice {public string Id;public RectangleF At;public string[] Names;public int Chosen;}
 Choice open;
 bool inList;
 string answered;
 int answer;
 public bool Listing{get{return open!=null;}}
 public void CloseList(){open=null;due=0;}
 public int Drop(string id,RectangleF r,string[] names,int chosen,bool enabled=true){
  if(answered==id){chosen=answer;answered=null;}
  var t=On(id,r,enabled);
  if(t.Clicked){open=new Choice{Id=id};pressed=false;}
  bool mine=open!=null&&open.Id==id;
  r=C.Snap(r);
  float d=C.Line;int light=mine?10:(int)(8*t.Glow),color=Skin.Gray(enabled?0x98+2*light:0x50);
  C.Fill(r,Skin.Dark);C.Gradient(Inset(r,d),Skin.Gray(0x1F+light),Skin.Gray(0x24+light));
  C.Write(names[chosen],new RectangleF(r.X+8,r.Y,r.Width-25,r.Height-1),12,color);
  float dot=1/C.Scale,left=C.Snap(r.Right-13),top=C.Snap(r.Y+r.Height/2-1);
  int rows=(int)Math.Round(3*C.Scale);
  for(int i=0;i<rows;i++)C.Fill(new RectangleF(left+i*dot,top+i*dot,(2*(rows-i)-1)*dot,dot),color);
  if(mine){open.At=r;open.Names=names;open.Chosen=chosen;}
  return chosen;
 }
 // The open list lies above everything else.
 void List(){
  if(open==null)return;
  if(open.Names==null){open=null;return;}          // its box is not there any more
  const float height=20;
  float d=C.Line,width=open.At.Width;
  foreach(string name in open.Names)width=Math.Max(width,C.Measure(name,12,true)+18);
  var r=new RectangleF(open.At.Right-width,open.At.Bottom-d,width,height*open.Names.Length+2*d);
  if(r.Bottom>C.H-6)r.Y=open.At.Y-r.Height+d;
  r=C.Snap(r);Top=Math.Min(Top,r.Y);
  C.Fill(r,Skin.Dark);C.Fill(Inset(r,d),Skin.Gray(0x23));
  inList=true;
  for(int i=0;i<open.Names.Length;i++){
   float from=C.Snap(r.Y+d+i*height);
   var line=new RectangleF(r.X+d,from,r.Width-2*d,C.Snap(r.Y+d+(i+1)*height)-from);
   var t=On("list"+i,line);
   bool chosen=i==open.Chosen;
   if(t.Hover||chosen)C.Fill(line,Skin.Gray(0x1A));
   C.Write(open.Names[i],new RectangleF(line.X+7,line.Y,line.Width-10,line.Height-1),12,chosen?Skin.Accent:Skin.Gray(t.Hover?0xE2:0xCD),chosen||t.Hover);
   if(t.Clicked){answered=open.Id;answer=i;}
  }
  inList=false;
  if(answered!=null||pressed&&!r.Contains(x,y)){open=null;again=true;}
  else open.Names=null;
 }
 // Words that appear when the pointer rests on something for a moment, or at once and moving with it.
 string hint,hintKey;
 long hintSince;
 float hintX,hintY;
 public void Hint(RectangleF r,string text,bool live=false){
  if(!r.Contains(x,y)||open!=null||active!=null&&!live)return;
  string key=live?"live":text+r;
  if(key!=hintKey){hintKey=key;hintSince=time;values["hint"]=0;}
  hint=text;
  long rest=live?0:hintSince+400-time;
  if(rest>0){hint="";Wake(rest);}
  if(rest>0||live){hintX=x;hintY=y;}
 }
 void Explain(){
  if(hint==null)hintKey=null;
  if(String.IsNullOrEmpty(hint))return;
  var lines=C.Wrap(hint,260,11);
  const float height=15;
  float width=0;
  foreach(string line in lines)width=Math.Max(width,C.Measure(line,11));
  var r=new RectangleF(hintX+10,hintY+18,width+16,height*lines.Count+7);
  if(Above)r.Location=new PointF(hintX+4,hintY-10-r.Height);
  r.X=Math.Max(2,Math.Min(C.W-2-r.Width,r.X));
  r=C.Snap(r);Top=Math.Min(Top,r.Y);
  C.Veil(r,Fade("hint",true),()=>{
   C.Fill(r,Skin.Gray(0x45));C.Fill(Inset(r,C.Line),Skin.Gray(0x20));
   for(int i=0;i<lines.Count;i++)C.Write(lines[i],new RectangleF(r.X+7,r.Y+3+i*height,width+4,height),11,Skin.Gray(0xC7));
  });
 }
}
// A window above the player that shows a canvas. It takes the mouse but never the keyboard.
sealed class Layer:NativeWindow {
 [StructLayout(LayoutKind.Sequential,Pack=1)]
 struct Blend {public byte op,flags,alpha,format;}
 [StructLayout(LayoutKind.Sequential)]
 struct Track {public int size,flags;public P window;public int time;}
 const string dll="user32.dll";
 [DllImport(dll)] static extern bool UpdateLayeredWindow(P window,P target,ref Point at,ref Size size,P source,ref Point from,int key,ref Blend blend,int flags);
 [DllImport(dll)] static extern bool ShowWindow(P window,int how);
 [DllImport(dll)] static extern bool TrackMouseEvent(ref Track track);
 [DllImport(dll)] static extern P SetCapture(P window);
 [DllImport(dll)] static extern bool ReleaseCapture();
 public static bool Quiet=false;                     // checks draw everything but never put a window on the screen
 public readonly Board Board=new Board{Above=true};
 public Canvas Canvas;
 readonly Form owner;
 readonly Action<Board> paint;
 Rectangle place;
 int offset;                                       // the window begins this many pixels lower than the canvas
 P dc,data,bitmap;
 public bool Visible{get;private set;}
 public Layer(Form owner,Action<Board> paint){this.owner=owner;this.paint=paint;}
 public void Place(Rectangle r,float scale){
  if(Canvas==null||Canvas.Width!=r.Width||Canvas.Height!=r.Height||Canvas.Scale!=scale){
   Canvas=new Canvas(r.Width,r.Height,scale);
   if(dc!=P.Zero)Gdi.DeleteDC(dc);
   if(bitmap!=P.Zero)Gdi.DeleteObject(bitmap);
   var header=new BitmapHeader(r.Width,r.Height);
   dc=Gdi.CreateCompatibleDC(P.Zero);
   bitmap=Gdi.CreateDIBSection(dc,ref header,0,out data,P.Zero,0);
   Gdi.SelectObject(dc,bitmap);
  }
  place=r;
  Draw();
 }
 public bool Touched{get{return Visible&&Board.X>-9999;}}
 public bool Contains(Point p){return Visible&&new Rectangle(place.X,place.Y+offset,place.Width,place.Height-offset).Contains(p);}
 public void Draw(){
  if(Handle==P.Zero)CreateHandle(new CreateParams{Caption="Frame",Style=unchecked((int)0x80000000),ExStyle=0x80000|0x8000000|0x80,Parent=owner.Handle});
  Board.Draw(Canvas,paint);
  foreach(var task in Board.Tasks())owner.BeginInvoke(task);
  int top=Math.Max(0,(int)Math.Round(Board.Top*Canvas.Scale));
  if(top<Canvas.Height&&data!=P.Zero){
   offset=top;
   Marshal.Copy(Canvas.Pixels,top*Canvas.Width,data+top*Canvas.Width*4,(Canvas.Height-top)*Canvas.Width);
   var at=new Point(place.X,place.Y+top);var size=new Size(Canvas.Width,Canvas.Height-top);var from=new Point(0,top);
   var blend=new Blend{alpha=255,format=1};
   UpdateLayeredWindow(Handle,P.Zero,ref at,ref size,dc,ref from,0,ref blend,2);
  }
  bool show=top<Canvas.Height;
  if(show==Visible)return;
  Visible=show;
  if(!show)Board.Leave();                          // Windows does not tell when it hides a window below the pointer
  if(!Quiet)ShowWindow(Handle,show?4:0);
 }
 protected override void WndProc(ref Message m){
  switch(m.Msg){
   case 0x20:Cursor.Current=Board.Pointer;m.Result=(P)1;return;      // WM_SETCURSOR
   case 0x21:m.Result=(P)3;return;                                  // WM_MOUSEACTIVATE
   case 0x10:return;                                                // WM_CLOSE: only the player decides
   case 0x200:case 0x201:case 0x202:                                // the mouse moves, the left button goes down and up
    int at=unchecked((int)(long)m.LParam);
    Board.Move((short)at/Canvas.Scale,((short)(at>>16)+offset)/Canvas.Scale);
    if(m.Msg==0x200){
     var track=new Track{size=Marshal.SizeOf(typeof(Track)),flags=2,window=Handle};
     TrackMouseEvent(ref track);
     return;
    }
    Board.Press(m.Msg==0x201);
    if(m.Msg==0x201){SetCapture(Handle);if(!Quiet&&Form.ActiveForm!=owner)owner.Activate();}
    else ReleaseCapture();
    Draw();
    return;
   case 0x215:Board.Press(false);break;                             // WM_CAPTURECHANGED
   case 0x2A3:Board.Leave();return;                                 // WM_MOUSELEAVE
  }
  base.WndProc(ref m);
 }
}
class Frame:Form {
 [STAThread] static void Main(string[] args){
  SetProcessDPIAware();Application.EnableVisualStyles();
  Application.Run(new Frame(args));
 }
 [StructLayout(LayoutKind.Sequential)]
 struct Sides {public int Left,Top,Right,Bottom;}
 [StructLayout(LayoutKind.Sequential)]
 struct Taskbar {public int size;public P window;public int message,edge;public Sides place;public P data;}
 const string dll="user32.dll";
 [DllImport(dll)] static extern bool SetProcessDPIAware();
 [DllImport(dll)] static extern bool IsZoomed(P window);
 [DllImport(dll)] static extern int GetSystemMetrics(int what);
 [DllImport(dll)] static extern P SendMessage(P window,int message,P w,P l);
 [DllImport(dll,CharSet=CharSet.Unicode)] static extern P LoadImage(P module,P name,int type,int width,int height,int flags);
 [DllImport("shell32.dll")] static extern P SHAppBarMessage(int message,ref Taskbar bar);
 readonly Panel stage=new Panel(),video=new Panel();
 readonly PictureBox photo=new PictureBox();
 readonly Board board=new Board();                 // the window itself: the title and the start page
 readonly Layer bar;
 readonly Layer[] sides;                           // the arrows beside the picture
 Canvas canvas;
 Bitmap sign;                                      // the icon in the title
 float scale;
 int rim,top;                                      // the frame, and everything above the picture, in pixels
 bool dropping;
 readonly Timer tick=new Timer{Interval=16};
 readonly Stopwatch timeline=Stopwatch.StartNew(),idle=Stopwatch.StartNew();
 Point lastMouse;
 bool reveal;
 string look;
 long duration,pos,start,end;                      // of the clip and the part to export, in milliseconds
 int drag;                                         // 1: the start is being moved, 2: the end, 3: the position
 float grip;
 long lastSample=-1,sampledAt,lastPoll=-100,nextPreview,pending=-1,holdUntil;
 int lastState=-1;
 P vlc,player;
 string file;
 string[] near=new string[0];                      // the files of its kind in its folder, in the order of Explorer
 int spot=-1;                                      // which of them it is
 bool arrows;
 string sideLook;
 bool picture,busy,wide,editing,cutting;           // cutting: the editor opens as soon as the clip is there
 Rectangle normal;
 FormWindowState previous;
 int volume=85,restore=85;
 bool voice=true,hasVoice,voiceDue;
 static readonly string[] codecs={"H.264","HEVC","AV1"},qualities={"Original","1080p 60 FPS","10 MB (Discord)"};
 int preset,codec;
 bool fastTrim;
 Process job;
 bool cancel;
 int progress;
 string said,detail,saved;                         // the message above the bar, and the file it is about
 bool bad;
 long saidUntil;
 Frame(string[] args){
  Skin.Load();
  SetStyle(ControlStyles.UserPaint|ControlStyles.AllPaintingInWmPaint|ControlStyles.Opaque|ControlStyles.ResizeRedraw,true);
  Text="Frame";BackColor=Color.Black;
  Icon=Mark(SystemInformation.IconSize.Width);
  var area=Screen.FromPoint(MousePosition).WorkingArea;
  float first=Skin.Scale(Screen.FromPoint(MousePosition).Bounds.Height);
  Size=new Size(Math.Min(area.Width,(int)(960*first)),Math.Min(area.Height,(int)(620*first)));
  StartPosition=FormStartPosition.CenterScreen;
  bar=new Layer(this,DrawBar);
  sides=new[]{new Layer(this,b=>DrawSide(b,0)),new Layer(this,b=>DrawSide(b,1))};
  stage.BackColor=video.BackColor=photo.BackColor=Color.Black;
  stage.Visible=video.Visible=photo.Visible=false;
  video.Dock=photo.Dock=DockStyle.Fill;photo.SizeMode=PictureBoxSizeMode.Zoom;
  stage.Controls.AddRange(new Control[]{video,photo});Controls.Add(stage);
  photo.DoubleClick+=(s,e)=>Wide();
  AllowDrop=true;
  DragEnter+=(s,e)=>{if(!busy&&e.Data.GetDataPresent(DataFormats.FileDrop)){e.Effect=DragDropEffects.Copy;Drop(true);}};
  DragLeave+=(s,e)=>Drop(false);
  DragDrop+=(s,e)=>{Drop(false);LoadFile(((string[])e.Data.GetData(DataFormats.FileDrop))[0]);};
  Resize+=(s,e)=>Arrange();
  Move+=(s,e)=>Arrange();
  Activated+=(s,e)=>{Skin.Load();Arrange();Survey();};  // the colour may have been changed in the menu, and there may be new clips
  Load+=(s,e)=>{if(args.Length>0&&!args.Contains("--cut"))Wide();else Arrange();};
  Shown+=(s,e)=>Start(args);
  FormClosing+=(s,e)=>{if(busy){e.Cancel=true;Say("An export is running","Cancel it or let it finish first.");}};
  FormClosed+=(s,e)=>{
   tick.Stop();
   if(player!=P.Zero){VLC.libvlc_media_player_stop(player);VLC.libvlc_media_player_release(player);}
   if(vlc!=P.Zero)VLC.libvlc_release(vlc);
  };
 }
 // The menu adds --cut behind the name of a clip: it then opens in a window, with the editor.
 void Start(string[] args){
  vlc=VLC.Open();
  if(vlc==P.Zero){MessageBox.Show(this,"The player cannot start. Please install Frame again.","Frame");Close();return;}
  player=VLC.libvlc_media_player_new(vlc);VLC.libvlc_media_player_set_hwnd(player,video.Handle);
  VLC.libvlc_media_player_set_video_title_display(player,-1,0);
  tick.Tick+=(s,e)=>Beat();tick.Start();
  if(args.Length>0)LoadFile(args[0],args.Contains("--cut"));
 }
 static Icon Mark(int size){
  P made=LoadImage(Marshal.GetHINSTANCE(typeof(Frame).Module),(P)32512,1,size,size,0);
  return made==P.Zero?null:Icon.FromHandle(made);
 }
 void Drop(bool on){dropping=on;Invalidate();}
 // ---- the window
 protected override CreateParams CreateParams{get{var p=base.CreateParams;p.Style|=0x02000000;return p;}}  // never paints over the video
 protected override void OnHandleCreated(EventArgs e){
  base.OnHandleCreated(e);
  var small=Mark(SystemInformation.SmallIconSize.Width);
  if(small!=null)SendMessage(Handle,0x80,P.Zero,small.Handle);
 }
 protected override void OnPaintBackground(PaintEventArgs e){}
 protected override void OnPaint(PaintEventArgs e){
  int w=ClientSize.Width,h=ClientSize.Height;
  if(w<=0||h<=0||scale==0)return;
  if(canvas==null||canvas.Width!=w||canvas.Height!=h||canvas.Scale!=scale)canvas=new Canvas(w,h,scale);
  board.Draw(canvas,DrawWindow);
  foreach(var task in board.Tasks())BeginInvoke(task);
  if(Cursor!=board.Pointer)Cursor=board.Pointer;
  var header=new BitmapHeader(w,h);
  P dc=e.Graphics.GetHdc();
  Gdi.SetDIBitsToDevice(dc,0,0,w,h,0,0,0,h,canvas.Pixels,ref header,0);
  e.Graphics.ReleaseHdc(dc);
 }
 void Point(MouseEventArgs e){board.Move(e.X/scale,e.Y/scale);tick.Interval=16;Invalidate();}
 protected override void OnMouseMove(MouseEventArgs e){Point(e);base.OnMouseMove(e);}
 protected override void OnMouseDown(MouseEventArgs e){if(e.Button==MouseButtons.Left){Point(e);board.Press(true);Update();}base.OnMouseDown(e);}
 protected override void OnMouseUp(MouseEventArgs e){if(e.Button==MouseButtons.Left){Point(e);board.Press(false);Update();}base.OnMouseUp(e);}
 protected override void OnMouseLeave(EventArgs e){board.Leave();Invalidate();base.OnMouseLeave(e);}
 protected override void WndProc(ref Message m){
  switch(m.Msg){
   case 0x83:                                      // WM_NCCALCSIZE: the window draws its own frame
    if(!wide&&IsZoomed(Handle)){
     // When it is maximised, Windows puts the frame outside of the screen.
     var r=(Sides)Marshal.PtrToStructure(m.LParam,typeof(Sides));
     int outside=GetSystemMetrics(32)+GetSystemMetrics(92);
     r.Left+=outside;r.Top+=outside;r.Right-=outside;r.Bottom-=outside;
     var asked=new Taskbar{size=Marshal.SizeOf(typeof(Taskbar))};
     if(((int)SHAppBarMessage(4,ref asked)&1)!=0)r.Bottom--;  // a taskbar that hides only comes back if a line is left free
     Marshal.StructureToPtr(r,m.LParam,false);
    }
    m.Result=P.Zero;return;
   case 0x84:                                      // WM_NCHITTEST
    int at=unchecked((int)(long)m.LParam);
    m.Result=(P)Grasp(PointToClient(new Point((short)at,(short)(at>>16))));return;
   case 0x85:m.Result=P.Zero;return;               // WM_NCPAINT
   case 0x86:m.LParam=(P)(-1);break;               // WM_NCACTIVATE: without drawing anything
  }
  base.WndProc(ref m);
 }
 // What the mouse takes hold of here, in the numbers of Windows: 1 content, 2 title, from 10 on the edges.
 int Grasp(Point p){
  if(wide)return 1;
  int w=ClientSize.Width,h=ClientSize.Height,corner=(int)(16*scale);
  if(!IsZoomed(Handle)&&(p.X<rim||p.Y<rim||p.X>=w-rim||p.Y>=h-rim))
   return 9+(p.Y<corner?3:p.Y>=h-corner?6:0)+(p.X<corner?1:p.X>=w-corner?2:0);
  foreach(var place in board.Places.Values)if(place.Contains(p.X/scale,p.Y/scale))return 1;
  return file==null||p.Y<top?2:1;
 }
 void Arrange(){
  if(WindowState==FormWindowState.Minimized)return;
  float now=Skin.Scale(Screen.FromControl(this).Bounds.Height);
  int thin=Canvas.Thin(now),w=ClientSize.Width,h=ClientSize.Height;
  if(now!=scale){
   scale=now;
   MinimumSize=new Size((int)(600*now),(int)(380*now));
   var icon=Mark(now<1.1f?16:now<1.35f?20:now<1.8f?24:32);
   sign=icon==null?null:icon.ToBitmap();
  }
  rim=6*thin;top=rim+4*thin+(int)Math.Round(28*now);
  stage.Bounds=wide?ClientRectangle:new Rectangle(rim,top,w-2*rim,h-top-rim);
  stage.Visible=file!=null;
  int width=Math.Min((int)(720*now),w-2*rim-(int)(16*now)),height=(int)(262*now);
  bar.Place(new Rectangle(PointToScreen(new Point((w-width)/2,h-height-(int)(19*now))),new Size(width,height)),now);
  // The hints of the arrows need room beside and above them.
  var area=stage.Bounds;
  int broad=(int)(290*now),tall=(int)((SideHigh+64)*now),gap=(int)((wide?20:9)*now);
  for(int i=0;i<2;i++)
   sides[i].Place(new Rectangle(PointToScreen(new Point(i==0?area.Left+gap:area.Right-gap-broad,area.Top+(area.Height+(int)(SideHigh*now))/2-tall)),new Size(broad,tall)),now);
  Invalidate();
 }
 void Wide(){
  if(busy)return;
  idle.Restart();
  wide=!wide;
  if(wide){
   editing=false;previous=WindowState;normal=previous==FormWindowState.Normal?Bounds:RestoreBounds;
   var screen=Screen.FromControl(this);
   WindowState=FormWindowState.Normal;FormBorderStyle=FormBorderStyle.None;Bounds=screen.Bounds;
  }else{FormBorderStyle=FormBorderStyle.Sizable;Bounds=normal;WindowState=previous;}
  Arrange();
 }
 void DrawWindow(Board b){
  var c=b.C;
  if(wide){c.Fill(new RectangleF(0,0,c.W,c.H),0);return;}
  var r=b.Window(new RectangleF(0,0,c.W,c.H));
  float d=c.Line,x=r.Right-3,y=r.Y+14;
  if(b.Sign("close",new RectangleF(x-=30,r.Y+1,30,26),'\uE8BB',10))b.Later(Close);
  if(b.Sign("size",new RectangleF(x-=30,r.Y+1,30,26),WindowState==FormWindowState.Maximized?'\uE923':'\uE922',10))
   b.Later(()=>WindowState=WindowState==FormWindowState.Maximized?FormWindowState.Normal:FormWindowState.Maximized);
  if(b.Sign("down",new RectangleF(x-=30,r.Y+1,30,26),'\uE921',10))b.Later(()=>WindowState=FormWindowState.Minimized);
  if(sign!=null)c.Picture(sign,r.X+8,y-sign.Height/scale/2);
  c.Write(file==null?"Frame":Path.GetFileName(file),new RectangleF(r.X+33,y-10,x-r.X-40,19),12,Skin.Text,file==null,Side.Left,true);
  c.Fill(new RectangleF(r.X,top/scale-2*d,r.Width,d),0);
  c.Fill(new RectangleF(r.X,top/scale-d,r.Width,d),Skin.Gray(0x28));
  if(file!=null)return;
  var g=new RectangleF(r.X+(r.Width-264)/2,(top/scale+r.Bottom-138)/2,264,138);
  b.Group(g,"Open",dropping?Skin.Accent:Skin.Gray(0x28));
  c.Sign('\uED25',c.W/2,g.Y+40,34,Skin.Gray(dropping?0xCD:0x68));
  if(b.Button("open",new RectangleF(g.X+34,g.Y+70,g.Width-68,25),"Open file","Ctrl+O"))b.Later(Browse);
  c.Write("or drop it here",new RectangleF(g.X,g.Y+103,g.Width,16),11,Skin.Gray(0x80),false,Side.Middle);
 }
 // ---- the bar at the bottom, and above it room for lists, hints and messages
 void DrawBar(Board b){
  var c=b.C;
  float on=b.Fade("bar",reveal&&file!=null,180),open=b.Fade("editor",editing,180);
  open=open<.5f?4*open*open*open:1-(2-2*open)*(2-2*open)*(2-2*open)/2;  // the same way the pages of the menu move
  float width=picture?Math.Min(c.W,286):c.W,height=picture?51:71+76*open,above=c.H+8;
  if(on>0){
   var r=c.Snap(new RectangleF((c.W-width)/2,c.H-height,width,height));
   above=b.Top=r.Y;
   c.Veil(r,on,()=>{
    var inside=b.Window(r);
    c.Clip(inside,()=>{if(picture)DrawPhoto(b,inside);else DrawVideo(b,inside,open);});
   });
  }
  DrawMessage(b,above-8);
 }
 // An arrow at the side of the picture leads to the file before this one or to the next.
 const float SideWide=38,SideHigh=74;
 void DrawSide(Board b,int side){
  var c=b.C;
  float on=b.Fade("on",arrows&&Beside(side)!=null,160);
  if(on<=0)return;
  var r=c.Snap(new RectangleF(side==0?0:c.W-SideWide,c.H-SideHigh,SideWide,SideHigh));
  b.Top=r.Y;
  c.Veil(r,on,()=>{
   var t=b.On("go",r);
   float d=c.Line;
   c.Fill(r,Skin.Dark);c.Fill(Board.Inset(r,d,d),Skin.Rim);c.Fill(Board.Inset(r,2*d,2*d),Skin.Gray(0x17+(t.Held?-4:(int)(10*t.Glow))));
   c.Sign(side==0?'\uE76B':'\uE76C',r.X+r.Width/2,r.Y+r.Height/2,17,Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow));
   if(t.Clicked)b.Later(()=>Go(side));
   if(Beside(side)!=null)b.Hint(r,Path.GetFileNameWithoutExtension(Beside(side))+(side==0?"\nPage Up":"\nPage Down"));
  });
 }
 // Opens a file and switches full screen, at the right end. Returns where the next symbol goes.
 float DrawCommon(Board b,float x,float y){
  if(b.Sign("wide",new RectangleF(x-=29,y-13,29,26),wide?'\uE73F':'\uE740',14,(wide?"Leave full screen":"Full screen")+"\nF11",!busy))b.Later(Wide);
  if(b.Sign("open",new RectangleF(x-=29,y-13,29,26),'\uED25',15,"Open file\nCtrl+O",!busy))b.Later(Browse);
  return x;
 }
 void DrawPhoto(Board b,RectangleF r){
  float x=r.X+8,y=r.Y+r.Height/2;
  if(b.Sign("left",new RectangleF(x,y-13,30,26),'\uE7A7',15,"Rotate left"))Spin(false);
  if(b.Sign("right",new RectangleF(x+30,y-13,30,26),'\uE7A6',15,"Rotate right"))Spin(true);
  if(b.Button("copy",new RectangleF(x+72,y-12,100,24),"Save copy"))b.Later(SavePhoto);
  DrawCommon(b,r.Right-6,y);
 }
 void DrawVideo(Board b,RectangleF r,float open){
  var c=b.C;
  float x=r.X+8,right=r.Right-6,y=r.Y+17;
  DrawTimeline(b,new RectangleF(r.X+20,y-4.5f,r.Width-40,9),open);
  y+=24+13*open;
  bool playing=lastState==3;
  if(b.Sign("play",new RectangleF(x,y-13,32,26),playing?Canvas.Pause:'\uF5B0',16,(playing?"Pause":"Play")+"\nSpace"))b.Later(Toggle);
  if(b.Sign("mute",new RectangleF(x+=34,y-13,28,26),volume==0?'\uE74F':volume<34?'\uE993':volume<67?'\uE994':'\uE995',15,volume==0?"Sound on":"Mute")){
   if(volume>0){restore=volume;Loud(0);}else Loud(restore);
  }
  var lane=new RectangleF(x+=33,y-3.5f,74,7);
  var t=b.On("volume",Board.Inset(lane,-4,-8));
  if(t.Held||t.Ended)Loud((int)Math.Round((b.X-lane.X)/lane.Width*100));
  b.Meter(lane,volume/100f,null,t.Glow);
  b.Hint(Board.Inset(lane,-4,-8),volume+"%",true);
  x+=90;
  right=DrawCommon(b,right,y);
  if(b.Sign("cut",new RectangleF(right-=29,y-13,29,26),'\uE8C6',14,"Cut and export",duration>0&&!busy,editing))Edit(!editing);
  if(hasVoice&&b.Sign("voice",new RectangleF(right-=29,y-13,29,26),voice?'\uE720':'\uF781',14,voice?"Your voice is on":"Your voice is off",!busy)){
   voice=!voice;VLC.ChooseSound(player,voice?0:1);
  }
  var clock=new RectangleF(x,y-10,right-x-6,19);
  if(lastState==7)c.Write("Cannot play this file",clock,12,Skin.Shade(Skin.Red,24));
  else c.Write(Time(pos)+" / "+Time(duration),clock,12,Skin.Dim);
  if(open>0)DrawExport(b,c.Snap(new RectangleF(r.X+13,y+27,r.Width-26,45)),open);
 }
 void DrawExport(Board b,RectangleF g,float open){
  var c=b.C;
  c.Veil(Board.Inset(g,0,-10),open,()=>{
   b.Group(g,"Export");
   float x=g.X+17,y=g.Y+25,right=g.Right-17;
   if(b.Button("save",new RectangleF(right-=96,y-12,96,24),busy?"Cancel":"Save"))b.Later(Export);
   if(busy){b.Meter(new RectangleF(x,y-3.5f,right-x-20,7),progress/100f,progress+"%");return;}
   int chosen=b.Drop("quality",new RectangleF(x,y-10,154,20),qualities,preset);
   if(chosen!=preset){preset=chosen;if(preset!=0)fastTrim=false;}
   codec=b.Drop("codec",new RectangleF(x+166,y-10,84,20),codecs,codec,!fastTrim);
   b.Hint(new RectangleF(x+166,y-10,84,20),"H.264 plays everywhere. HEVC and AV1 make smaller files.");
   bool fast=b.Tick("fast",x+270,y,"Fast cut",fastTrim);
   b.Hint(new RectangleF(x+265,y-10,90,20),"Copies the video without encoding it if both ends allow that");
   if(fast!=fastTrim){fastTrim=fast;if(fast)preset=0;}
  });
 }
 // The whole clip from left to right. While the editor is open, both ends of the part to export can be moved.
 void DrawTimeline(Board b,RectangleF lane,float open){
  var c=b.C;lane=c.Snap(lane);
  Func<long,float> at=ms=>(float)(lane.X+lane.Width*(double)ms/Math.Max(1,duration));
  var area=Board.Inset(lane,-9,-8);
  var t=b.On("time",area,duration>0&&!busy);
  float toStart=Math.Abs(b.X-at(start)+3),toEnd=Math.Abs(b.X-at(end)-3);
  int near=!editing||Math.Min(toStart,toEnd)>9?3:toStart<toEnd||toStart==toEnd&&b.X<at(start)?1:2;
  if(t.Began){
   drag=near;grip=near==1?b.X-at(start):near==2?b.X-at(end):0;nextPreview=0;
   if(editing)Pause();
  }
  if(drag!=0){
   long ms=Math.Max(0,Math.Min(duration,(long)((b.X-grip-lane.X)/lane.Width*duration))),gap=Math.Min(100,duration);
   if(drag==1)ms=start=Math.Min(ms,end-gap);
   if(drag==2)ms=end=Math.Max(ms,start+gap);
   if(ms!=pos)pos=pending=ms;
   near=drag;
   if(!t.Held){drag=0;if(pending>=0)Seek(pending);}
  }
  if((t.Hover||t.Held)&&near!=3)b.Pointer=Cursors.SizeWE;
  else if(duration>0)b.Hint(area,Time((long)(Math.Max(0,Math.Min(1,(b.X-lane.X)/lane.Width))*duration)),true);
  b.Meter(lane,0);
  if(duration<=0)return;
  // The lit part grows from what was played to what will be exported.
  float from=c.Snap(lane.X+c.Line+(at(start)-lane.X-c.Line)*open),to=c.Snap(at(pos)+(at(end)-at(pos))*open);
  if(to>lane.Right-c.Line)to=lane.Right-c.Line;
  if(to>from)b.Bar(new RectangleF(from,lane.Y+c.Line,to-from,lane.Height-2*c.Line),t.Glow);
  float d=c.Line,mark=c.Snap(at(pos)),over=c.Snap(3);  // whole pixels, so that it stands out equally far above and below
  c.Fill(new RectangleF(mark-2*d,lane.Y-over,4*d,lane.Height+2*over),Skin.Dark);
  c.Fill(new RectangleF(mark-d,lane.Y-over+d,2*d,lane.Height+2*over-2*d),Skin.Gray(0xF0));
  if(open<=0)return;
  over=c.Snap(5);
  for(int side=1;side<3;side++){
   var h=c.Snap(new RectangleF(side==1?at(start)-6:at(end),lane.Y-over,6,lane.Height+2*over));
   int light=near==side&&(t.Hover||t.Held)?0x30:0;
   c.Fill(h,Skin.Dark,open);c.Gradient(Board.Inset(h,d,d),Skin.Gray(0xB4+light),Skin.Gray(0x78+light),open);
  }
  string[] words={Stamp(start),((end-start)/1000d).ToString("0.00",CultureInfo.InvariantCulture)+" s",Stamp(end)};
  float w0=c.Measure(words[0],10),w1=c.Measure(words[1],10),w2=c.Measure(words[2],10),low=lane.X-9,high=lane.Right+9;
  float middle=Math.Max(low+w0+12,Math.Min(high-w2-12-w1,(at(start)+at(end)-w1)/2)),line=lane.Bottom+7;
  c.Write(words[1],new RectangleF(middle,line,w1+2,13),10,Skin.Text,a:open);
  c.Write(words[0],new RectangleF(Math.Max(low,Math.Min(at(start)-w0/2,middle-12-w0)),line,w0+2,13),10,Skin.Dim,a:open);
  c.Write(words[2],new RectangleF(Math.Min(high-w2,Math.Max(at(end)-w2/2,middle+w1+12)),line,w2+2,13),10,Skin.Dim,a:open);
 }
 // Tells what happened, for a few seconds.
 void Say(string title,string more=null,bool wrong=true,string about=null){
  said=title;detail=more;bad=wrong;saved=about;
  saidUntil=timeline.ElapsedMilliseconds+(wrong?7000:5000);
 }
 void DrawMessage(Board b,float bottom){
  var c=b.C;
  long left=saidUntil-timeline.ElapsedMilliseconds;
  float on=b.Fade("said",left>0,160);
  if(on<=0)return;
  b.Wake(left);
  var lines=detail==null?new List<string>():c.Wrap(detail,Math.Min(400,c.W-80),11);
  if(lines.Count>5)lines.RemoveRange(5,lines.Count-5);
  float width=c.Measure(said,12.5f,true),height=lines.Count==0?40:36+15*lines.Count;
  foreach(string line in lines)width=Math.Max(width,c.Measure(line,11));
  width=Math.Min(c.W,Math.Max(180,width+64+(saved==null?0:28)));
  var r=c.Snap(new RectangleF((c.W-width)/2,bottom-height,width,height));
  b.Top=Math.Min(b.Top,r.Y);
  c.Veil(r,on,()=>{
   float d=c.Line;
   var inside=Board.Inset(r,2*d,2*d);
   c.Edge(r,Skin.Dark);c.Edge(Board.Inset(r,d,d),Skin.Light);c.Fill(inside,Skin.Group);
   c.Rainbow(new RectangleF(inside.X,inside.Y,inside.Width,2*d));
   var t=saved==null?new Touch():b.On("folder",new RectangleF(r.Right-36,r.Y+r.Height/2-13,28,26));
   if(saved!=null)c.Sign('\uED25',r.Right-22,r.Y+r.Height/2+1,15,Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow));
   if(t.Clicked){string path=saved;b.Later(()=>Process.Start("explorer.exe","/select,\""+path+"\""));}
   if(!t.Hover&&b.On("message",r).Clicked)saidUntil=0;
   c.Sign(bad?'\uE7BA':'\uE73E',r.X+24,r.Y+r.Height/2+1,17,bad?Skin.Red:Skin.Accent);
   c.Write(said,new RectangleF(r.X+47,lines.Count==0?r.Y+d:r.Y+7,r.Width-54,lines.Count==0?r.Height:18),12.5f,Skin.Gray(0xE2),true,Side.Left,true);
   for(int i=0;i<lines.Count;i++)c.Write(lines[i],new RectangleF(r.X+47,r.Y+25+15*i,r.Width-47-(saved==null?8:38),15),11,Skin.Dim);
  });
 }
 // Everything the bar shows. It is drawn again when this changes or when something in it moves.
 string Look(){
  long place=duration<=0?0:pos*bar.Canvas.Width/duration;
  return String.Join(" ",file,reveal,wide,editing,busy,lastState,place,pos/1000,duration,start,end,volume,hasVoice,progress,saidUntil);
 }
 void Beat(){
  Watch();RefreshTime();
  string now=Look();
  if(now!=look||bar.Board.Due){look=now;bar.Draw();}
  now=arrows+Beside(0)+"|"+Beside(1);
  if(now!=sideLook){sideLook=now;foreach(var side in sides)side.Draw();}
  else foreach(var side in sides)if(side.Board.Due)side.Draw();
  if(!wide&&board.Due)Invalidate();
  tick.Interval=bar.Visible||!wide&&!board.Resting?16:file==null?80:50;
 }
 // In full screen the bar goes away while the mouse rests, in the window only the arrows do.
 void Watch(){
  bool show=file!=null,free=!editing&&!busy;
  var mouse=Cursor.Position;
  if(mouse!=lastMouse){lastMouse=mouse;idle.Restart();}
  bool moved=idle.ElapsedMilliseconds<2200||MouseButtons!=MouseButtons.None||sides.Any(s=>s.Touched);
  if(show&&wide&&free)show=moved||bar.Contains(mouse);
  if(show&&!reveal)lastPoll=-100;
  reveal=show;
  arrows=show&&free&&(wide||moved&&Bounds.Contains(mouse));
 }
 void Edit(bool on){
  if(busy||on&&duration<=0)return;
  editing=on;idle.Restart();
  if(on)Pause();
 }
 void Pause(){VLC.libvlc_media_player_set_pause(player,1);}
 void Loud(int value){
  value=Math.Max(0,Math.Min(100,value));
  if(value==volume)return;
  volume=value;VLC.libvlc_audio_set_volume(player,volume);
 }
 protected override bool ProcessCmdKey(ref Message m,Keys k){
  if(k==(Keys.Control|Keys.O)){Browse();return true;}
  if(k==Keys.Escape&&bar.Board.Listing){bar.Board.CloseList();return true;}
  if(k==Keys.Escape&&editing&&!busy){Edit(false);return true;}
  if(wide&&k==Keys.Escape||k==Keys.F11&&(wide||file!=null)){Wide();return true;}
  if(file!=null&&!editing&&(k==Keys.PageUp||k==Keys.PageDown||picture&&(k==Keys.Left||k==Keys.Right))){Go(k==Keys.PageUp||k==Keys.Left?0:1);return true;}
  if(file!=null&&!picture){
   if(k==Keys.Space){Toggle();return true;}
   if(k==Keys.Left||k==Keys.Right){Seek(pos+(k==Keys.Right?5000:-5000));return true;}
  }
  return base.ProcessCmdKey(ref m,k);
 }
 void Browse(){
  if(busy)return;
  using(var d=new OpenFileDialog{Filter="Videos and photos|*.mp4;*.mov;*.webm;*.mkv;*.avi;*.m4v;*.wmv;*.ts;*.jpg;*.jpeg;*.png;*.bmp;*.tif;*.tiff;*.gif;*.heic;*.heif;*.webp;*.avif|All files|*.*"})
   if(d.ShowDialog()==DialogResult.OK)LoadFile(d.FileName);
 }
 // ---- the files beside the open one
 static readonly string[] photos=".jpg .jpeg .bmp .png .tif .tiff .gif .heic .heif .avif .webp".Split(' '),videos=".mp4 .mov .webm .mkv .avi .m4v .wmv .ts".Split(' ');
 static bool Among(string[] kinds,string path){return kinds.Contains(Path.GetExtension(path).ToLowerInvariant());}
 [DllImport("shlwapi.dll",CharSet=CharSet.Unicode)] static extern int StrCmpLogicalW(string a,string b);
 int Find(string path){return Array.FindIndex(near,f=>String.Equals(f,path,StringComparison.OrdinalIgnoreCase));}
 string Beside(int side){
  int i=spot+(side==0?-1:1);
  return spot>=0&&i>=0&&i<near.Length?near[i]:null;
 }
 static string[] Alike(string path,string[] kinds){
  try{
   var found=Directory.GetFiles(Path.GetDirectoryName(path)).Where(f=>Among(kinds,f)).ToArray();
   Array.Sort(found,(a,b)=>StrCmpLogicalW(Path.GetFileName(a),Path.GetFileName(b)));
   return found;
  }catch(IOException){}catch(UnauthorizedAccessException){}
  return new string[0];
 }
 async void Survey(){
  if(file==null)return;
  string path=file;var kinds=picture?photos:videos;
  var found=await Task.Run(()=>Alike(path,kinds));
  if(IsDisposed||path!=file)return;
  near=found;spot=Find(file);
 }
 void Go(int side){
  if(busy||editing)return;
  string to=Beside(side);
  if(to!=null&&!File.Exists(to)){near=near.Where(f=>File.Exists(f)).ToArray();spot=Find(file);to=Beside(side);}
  if(to!=null)LoadFile(to);
 }
 int loadVersion;
 async void LoadFile(string path,bool cut=false){
  if(busy)return;
  try{
   path=Path.GetFullPath(path);if(!File.Exists(path))throw new IOException("The file is not there.");
   int version=++loadVersion;
   bool pic=Among(photos,path);
   Bitmap img=pic?await Task.Run(()=>ReadPhoto(path)):null;
   if(version!=loadVersion||IsDisposed||busy){if(img!=null)img.Dispose();return;}
   VLC.libvlc_media_player_stop(player);
   if(photo.Image!=null){var old=photo.Image;photo.Image=null;old.Dispose();}
   bool first=file==null;
   file=path;picture=pic;editing=false;cutting=cut&&!pic;
   spot=Find(path);Survey();
   lastSample=pending=-1;lastState=-1;lastPoll=-100;holdUntil=0;
   duration=start=end=pos=0;drag=0;
   voice=true;hasVoice=false;
   idle.Restart();photo.Visible=picture;video.Visible=!picture;
   if(first&&!wide&&!cut)Wide();else Arrange();
   if(pic){photo.Image=img;return;}
   P media=VLC.libvlc_media_new_path(vlc,System.Text.Encoding.UTF8.GetBytes(path+"\0"));
   if(media==P.Zero)throw new IOException("The video cannot be read.");
   VLC.libvlc_media_add_option(media,System.Text.Encoding.UTF8.GetBytes(":avcodec-hw=any\0"));
   VLC.libvlc_media_player_set_media(player,media);VLC.libvlc_media_release(media);
   if(VLC.libvlc_media_player_play(player)<0)throw new IOException("The video cannot be played.");
   VLC.libvlc_audio_set_volume(player,cutting?0:volume);
   bool found=await Task.Run(()=>HasVoice(path));
   if(version==loadVersion&&!IsDisposed)hasVoice=found;
  }catch(Exception ex){
   Say("Cannot open "+Path.GetFileName(path),ex.Message);
   if(file==null&&wide)Wide();
  }
 }
 public static Bitmap ReadPhoto(string path){
  if(new[]{".webp",".heic",".heif",".avif"}.Contains(Path.GetExtension(path).ToLowerInvariant())){
   var info=new ProcessStartInfo(Path.Combine(Application.StartupPath,"ffmpeg.exe"),
    "-nostdin -v error -i \""+path+"\" -frames:v 1 -c:v png -compression_level 1 -f image2pipe pipe:1"){
    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};
   using(var p=Process.Start(info))
   using(var bytes=new MemoryStream()){
    var errors=p.StandardError.ReadToEndAsync();
    p.StandardOutput.BaseStream.CopyTo(bytes);
    p.WaitForExit();
    if(p.ExitCode!=0||bytes.Length==0)throw new IOException("Unable to decode photo. "+errors.Result);
    bytes.Position=0;
    using(var image=Image.FromStream(bytes))return new Bitmap(image);
   }
  }
  using(var i=Image.FromFile(path)){
   if(i.PropertyIdList.Contains(274)){
    int o=i.GetPropertyItem(274).Value[0];
    int[] map={0,0,4,2,6,5,1,7,3};if(o<map.Length)i.RotateFlip((RotateFlipType)map[o]);
   }
   return new Bitmap(i);
  }
 }
 void Spin(bool right){photo.Image.RotateFlip(right?RotateFlipType.Rotate90FlipNone:RotateFlipType.Rotate270FlipNone);photo.Invalidate();}
 void SavePhoto(){
  using(var d=new SaveFileDialog{Filter="PNG|*.png|JPEG|*.jpg",FileName=Path.GetFileNameWithoutExtension(file)+"-rotated"}){
   if(d.ShowDialog()!=DialogResult.OK||Same(d.FileName))return;
   try{
    photo.Image.Save(d.FileName,d.FilterIndex==1?ImageFormat.Png:ImageFormat.Jpeg);
    Saved(d.FileName);
   }catch(Exception ex){Say("The copy was not saved",ex.Message);}
  }
 }
 void Saved(string path){Say("Saved",Path.GetFileName(path)+"  ·  "+(new FileInfo(path).Length/1000000.0).ToString("0.0",CultureInfo.InvariantCulture)+" MB",false,path);}
 bool Same(string target){
  if(!String.Equals(target,file,StringComparison.OrdinalIgnoreCase))return false;
  Say("Choose another name","The original stays as it is.");return true;
 }
 void Toggle(){
  int state=VLC.libvlc_media_player_get_state(player);
  if(state==6||state==7){VLC.libvlc_media_player_stop(player);VLC.libvlc_media_player_play(player);}
  else VLC.libvlc_media_player_pause(player);
 }
 void Seek(long t){
  if(duration<=0)return;
  if(VLC.libvlc_media_player_get_state(player)==6){Toggle();if(editing)Pause();}
  t=Math.Max(0,Math.Min(duration,t));
  pending=-1;lastSample=-1;holdUntil=timeline.ElapsedMilliseconds+160;
  pos=t;
  VLC.libvlc_media_player_set_time(player,Math.Max(0,Math.Min(duration-1,t)));
 }
 static string Time(long ms){return TimeSpan.FromMilliseconds(ms).ToString(ms<3600000?@"m\:ss":@"h\:mm\:ss");}
 static string Stamp(long ms){return TimeSpan.FromMilliseconds(ms).ToString(ms<3600000?@"m\:ss\.ff":@"h\:mm\:ss\.ff");}
 void RefreshTime(){
  if(file==null||picture||WindowState==FormWindowState.Minimized)return;
  long now=timeline.ElapsedMilliseconds;
  if(drag!=0){
   // The mark follows every move. Only decode the most recent preview.
   if(pending>=0&&now>=nextPreview){Seek(pending);nextPreview=now+120;}
   return;
  }
  if(!bar.Visible&&now-lastPoll<400)return;
  if(now-lastPoll>=80){
   lastPoll=now;
   int state=VLC.libvlc_media_player_get_state(player);
   if(duration==0){
    long len=VLC.libvlc_media_player_get_length(player);
    if(len>0)duration=end=len;
   }
   if(state!=lastState){
    lastState=state;lastSample=-1;
    voiceDue=!voice;  // a file that starts over begins with its first track
   }
   if(voiceDue&&state==3)voiceDue=!VLC.ChooseSound(player,1);
   if(now>=holdUntil){
    long sample=state==6?duration:Math.Max(0,VLC.libvlc_media_player_get_time(player));
    if(sample!=lastSample){lastSample=sample;sampledAt=now;}
    if(cutting&&state==3&&sample>0){cutting=false;Edit(true);VLC.libvlc_audio_set_volume(player,volume);Seek(0);}
   }
  }
  if(lastSample<0)return;
  long elapsed=lastState==3?Math.Min(350,now-sampledAt):0;
  pos=Math.Min(duration,lastSample+elapsed);
 }
 public static string Args(string src,string dest,long from,long to,int mode,int attempt,bool gpu=false,int codec=0,int sound=0){
  double seconds=(to-from)/1000d;
  int audio=160;
  string options="-crf 18 -fps_mode passthrough";
  string filter="pad=ceil(iw/2)*2:ceil(ih/2)*2";
  if(mode==1){
   options="-crf 23";
   filter="scale=1920:1080:force_original_aspect_ratio=decrease:force_divisible_by=2,pad=1920:1080:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=60";
  }
  if(mode==2){
   double budget=75200/seconds;
   audio=budget>900?96:budget>350?64:32;
   int rate=(int)Math.Min(16000,(budget-audio)*Math.Pow(.78,attempt));
   if(rate<48)throw new IOException("Select a shorter clip to fit 10 MB.");
   int height=rate>3500?1080:rate>1200?720:rate>500?480:rate>200?360:240;
   filter="scale=-2:'min("+height+",trunc(ih/2)*2)',fps="+(rate>3500?60:rate>350?30:20);
   options="-b:v "+rate+"k -maxrate "+rate+"k -bufsize "+rate+"k";
  }
  string encoder=new[]{"libx264 -preset fast","libx265 -preset fast","libaom-av1 -cpu-used 8 -row-mt 1"+(mode==2?"":" -b:v 0")}[codec];
  if(gpu){
   encoder=new[]{"h264_nvenc","hevc_nvenc","av1_nvenc"}[codec]+" -preset p4 -tune hq -rc vbr";
   if(mode==0)options="-cq 27 -b:v 0 -fps_mode passthrough";
   if(mode==1)options="-cq 31 -b:v 0 -maxrate 5M -bufsize 10M";
  }
  if(codec==1)encoder+=" -tag:v hvc1";
  return String.Format(CultureInfo.InvariantCulture,
   "-nostdin -hide_banner -loglevel error -progress pipe:1 -ss {0} -i \"{1}\" -t {2} -map 0:v:0 -map 0:a:{8}? -c:v {7} -pix_fmt yuv420p {3} -vf \"{4}\" -c:a aac -ac 2 -b:a {5}k -movflags +faststart -n \"{6}\"",
   from/1000M,src,seconds,options,filter,audio,dest,encoder,sound);
 }
 static string Ask(string path,string seek,string flags){
  var info=new ProcessStartInfo(Path.Combine(Application.StartupPath,"ffmpeg.exe"),
   "-nostdin -v error -copyts "+seek+" -i \""+path+"\" "+flags+" -"){
   UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};
  using(var p=Process.Start(info)){
   var output=p.StandardOutput.ReadToEndAsync();
   var errors=p.StandardError.ReadToEndAsync();
   if(!p.WaitForExit(8000)){p.Kill();return "";}
   return p.ExitCode==0?output.Result.Trim():"";
  }
 }
 // The video packets from a moment on: when the first one begins, when the last one ends, both in seconds.
 static bool Packets(string path,long from,bool one,out double first,out double last,out bool key){
  first=double.MaxValue;last=0;key=false;
  double unit=0;
  foreach(string line in Ask(path,from>0?"-ss "+(from/1000M).ToString(CultureInfo.InvariantCulture):"","-map 0:v:0 -c copy"+(one?" -frames:v 1":"")+" -f framecrc").Split('\n')){
   if(line.StartsWith("#tb 0: ")){
    var parts=line.Substring(7).Trim().Split('/');
    unit=double.Parse(parts[0],CultureInfo.InvariantCulture)/double.Parse(parts[1],CultureInfo.InvariantCulture);
   }
   var fields=line.Split(',');
   long at,lasts;
   if(line.StartsWith("#")||fields.Length<6||!long.TryParse(fields[2],out at)||!long.TryParse(fields[3],out lasts))continue;
   if(first==double.MaxValue)key=!line.Contains("F=");  // only packets that are no key frames have flags there
   first=Math.Min(first,at*unit);last=Math.Max(last,(at+lasts)*unit);
  }
  return unit>0&&first<double.MaxValue;
 }
 // Clips of the overlay keep the game and the voice on tracks of their own behind the one with everything.
 public static bool HasVoice(string path){
  return String.Join("/",Ask(path,"","-map 0:a? -c copy -t 0 -f ffmetadata").Split('\n').Select(s=>s.Trim()).Where(s=>s.StartsWith("handler_name=")))=="handler_name=All sound/handler_name=Game/handler_name=Microphone";
 }
 public static bool Aligned(string path,long ms){
  if(ms==0)return true;
  double first,last;bool key;
  return Packets(path,ms,true,out first,out last,out key)&&key&&Math.Abs(first*1000-ms)<1;
 }
 public static bool ClipMatches(string path,long length){
  double start,end,unused;bool key;
  return Packets(path,0,true,out start,out unused,out key)&&Packets(path,Math.Max(0,length-1000),false,out unused,out end,out key)&&
   Math.Abs(start)<.002&&Math.Abs((end-start)*1000-length)<2;
 }
 public static string CopyArgs(string src,string dest,long from,long to,int sound=0){
  return String.Format(CultureInfo.InvariantCulture,
   "-nostdin -v error -progress pipe:1 -ss {0} -i \"{1}\" -t {2} -map 0:v:0 -map 0:a:{4}? -c:v copy -c:a aac -b:a 192k -movflags +faststart -n \"{3}\"",
   from/1000M,src,(to-from)/1000M,dest,sound);
 }
 readonly bool[] gpuFailed=new bool[3];
 void Export(){
  if(busy){cancel=true;try{if(job!=null)job.Kill();}catch(InvalidOperationException){}return;}
  if(end<=start)return;
  using(var d=new SaveFileDialog{Filter="MP4|*.mp4",FileName=Path.GetFileNameWithoutExtension(file)+"-edit.mp4"}){
   if(d.ShowDialog()!=DialogResult.OK||Same(d.FileName))return;
   if(!d.FileName.EndsWith(".mp4",StringComparison.OrdinalIgnoreCase)){Say("The name must end in .mp4");return;}
   ExportTo(d.FileName);
  }
 }
 async void ExportTo(string target){
  string tmp=Path.Combine(Path.GetDirectoryName(target),Guid.NewGuid().ToString("N")+".mp4");
  decimal length=(end-start)/1000M;
  busy=true;cancel=false;progress=0;
  try{
   bool tryGpu=!gpuFailed[codec];
   bool copyClip=fastTrim&&await Task.Run(()=>Aligned(file,start)&&(end==duration||Aligned(file,end)));
   if(cancel)return;
   for(int attempt=0;;)using(job=new Process()){
    job.StartInfo=new ProcessStartInfo(Path.Combine(Application.StartupPath,"ffmpeg.exe"),
     copyClip?CopyArgs(file,tmp,start,end,voice?0:1):Args(file,tmp,start,end,preset,attempt,tryGpu,codec,voice?0:1)){
     UseShellExecute=false,CreateNoWindow=true,RedirectStandardError=true,RedirectStandardOutput=true};
    progress=0;
    job.Start();
    var errors=job.StandardError.ReadToEndAsync();
    string line;
    while((line=await job.StandardOutput.ReadLineAsync())!=null){
     long us;
     if(line.StartsWith("out_time_us=")&&long.TryParse(line.Substring(12),out us))progress=(int)Math.Min(99,Math.Max(0,us/(length*10000)));
    }
    await Task.Run(()=>job.WaitForExit());
    string message=await errors;
    if(cancel)return;
    if(copyClip){
     bool valid=job.ExitCode==0&&await Task.Run(()=>ClipMatches(tmp,end-start));
     if(cancel)return;
     if(!valid){copyClip=false;File.Delete(tmp);continue;}
    }
    if(job.ExitCode!=0&&tryGpu){tryGpu=false;File.Delete(tmp);continue;}  // the processor takes over
    if(job.ExitCode!=0)throw new IOException(message.Length==0?"The video could not be encoded.":message.Substring(0,Math.Min(500,message.Length)));
    if(preset==2&&new FileInfo(tmp).Length>=10000000){
     if(attempt++>=3)throw new IOException("Select a shorter clip to fit 10 MB.");
     File.Delete(tmp);continue;
    }
    if(!copyClip&&!tryGpu)gpuFailed[codec]=true;
    if(File.Exists(target))File.Replace(tmp,target,null);else File.Move(tmp,target);
    Saved(target);break;
   }
  }catch(Exception ex){Say("The export failed",ex.Message);}
  finally{
   job=null;busy=false;
   try{File.Delete(tmp);}catch(IOException){}
  }
 }
}
