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
 [DllImport(dll)] public static extern int StretchDIBits(P dc,int x,int y,int w,int h,int fromX,int fromY,int fromW,int fromH,P pixels,ref BitmapHeader header,uint usage,uint how);
 [DllImport(dll)] public static extern int SetStretchBltMode(P dc,int mode);
 [DllImport(dll)] public static extern bool PatBlt(P dc,int x,int y,int w,int h,uint how);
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
 static readonly Dictionary<string,Size> sizes=new Dictionary<string,Size>();
 public static Size Measure(string text,int size,bool bold){
  string key=(bold?"b":"r")+size+" "+text;Size room;
  if(sizes.TryGetValue(key,out room))return room;
  if(sizes.Count>1000)sizes.Clear();
  Choose(size,bold);
  Gdi.GetTextExtentPoint32(dc,text,text.Length,out room);
  return sizes[key]=room;
 }
 public static Letters Of(string text,int size,bool bold){
  string key=(bold?"b":"r")+size+" "+text;Letters made;
  if(known.TryGetValue(key,out made))return made;
  if(known.Count>300)known.Clear();
  var room=Measure(text,size,bold);
  Choose(size,bold);                               // if the size was known already, the font is still another one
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
 // The same letters smaller or larger around their middle, while something is pressed.
 public Letters Zoomed(float by){
  var made=new Letters{Width=Width,Height=Height,Cover=new byte[Cover.Length]};
  for(int y=0,i=0;y<Height;y++)for(int x=0;x<Width;x++,i++){
   float fromX=(x+.5f-Width/2f)/by+Width/2f-.5f,fromY=(y+.5f-Height/2f)/by+Height/2f-.5f;
   int left=(int)Math.Floor(fromX),top=(int)Math.Floor(fromY);
   if(left<-1||top<-1||left>=Width||top>=Height)continue;
   float u=fromX-left,v=fromY-top;
   made.Cover[i]=(byte)((At(left,top)*(1-u)+At(left+1,top)*u)*(1-v)+(At(left,top+1)*(1-u)+At(left+1,top+1)*u)*v+.5f);
  }
  return made;
 }
 int At(int x,int y){return x<0||y<0||x>=Width||y>=Height?0:Cover[y*Width+x];}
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
 public void Show(Graphics g){
  var header=new BitmapHeader(Width,Height);
  P dc=g.GetHdc();
  Gdi.SetDIBitsToDevice(dc,0,0,Width,Height,0,0,0,Height,Pixels,ref header,0);
  g.ReleaseHdc(dc);
 }
 public int At(float v){return (int)Math.Floor(v*Scale+.5f);}  // in whole pixels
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
  if(part.Width<=0)return;
  for(int y=part.Top;y<part.Bottom;y++){
   int i=y*Width+part.Left,end=i+part.Width;
   if(a>=1&&upper==lower&&y>part.Top){Array.Copy(Pixels,i-Width,Pixels,i,part.Width);continue;}
   int ink=Ink(upper==lower?upper:Skin.Mix(upper,lower,(y-whole.Top+.5f)/whole.Height),(int)(a*255+.5f));
   if(a>=1)for(;i<end;i++)Pixels[i]=ink;
   else for(;i<end;i++)Pixels[i]=Over(Pixels[i],ink);
  }
 }
 // A light that is strongest in the middle and fades to the left and to the right.
 public void Light(RectangleF r,float a){
  var whole=Whole(r);var part=Rectangle.Intersect(whole,clip);
  for(int x=part.Left;x<part.Right;x++){
   int ink=Ink(0xFFFFFF,(int)(255*a*(1-Math.Abs(2*(x-whole.Left+.5f)/whole.Width-1))+.5f));
   for(int y=part.Top;y<part.Bottom;y++)Pixels[y*Width+x]=Over(Pixels[y*Width+x],ink);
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
  if(part.Width<=0)return;
  int d=Thin(Scale),light=Ink(0x141414,255),dark=Ink(0x0C0C0C,255);
  for(int y=part.Top;y<part.Bottom;y++){
   int i=y*Width+part.Left;
   if(y>=part.Top+4*d){Array.Copy(Pixels,i-4*d*Width,Pixels,i,part.Width);continue;}  // it repeats itself
   int line=pattern[(y-whole.Top)/d&3];
   for(int x=part.Left;x<part.Right;x++)Pixels[i++]=(line&8>>((x-whole.Left)/d&3))!=0?dark:light;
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
 public void Sign(char symbol,float x,float y,float size,int rgb,float a=1,float zoom=1){
  if(symbol==Pause){
   // Two equal strokes. Those of the font lie between the pixels.
   size*=zoom;
   float w=Snap(size*.15f),gap=Snap(size*.22f),h=Snap(size*.74f),left=Snap(x-w-gap/2),top=Snap(y-h/2);
   Fill(new RectangleF(left,top,w,h),rgb,a);Fill(new RectangleF(left+w+gap,top,w,h),rgb,a);
   return;
  }
  var mask=Letters.Symbol(symbol,size*Scale);
  int atX=(int)Math.Round(x*Scale-mask.Width/2f),atY=(int)Math.Round(y*Scale-mask.Height/2f);
  Stamp(zoom==1?mask:mask.Zoomed(zoom),atX,atY,rgb,a);
 }
 // A triangle that points down when `way` is 1 and up when it is -1. It can turn over in between.
 public void Arrow(float x,float y,float way,int rgb,float a=1){
  float dot=1/Scale;int rows=(int)Math.Round(3*Scale);
  x=Snap(x);y=Snap(y);
  for(int i=0;i<rows;i++)Fill(new RectangleF(x+i*dot,y+(rows-1)*dot/2+(i-(rows-1)/2f)*dot*way,(2*(rows-i)-1)*dot,dot),rgb,a);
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
struct Touch {public bool Hover,Held,Began,Ended,Clicked;public float Glow,Press;}
// Controls in the manner of the menu. Every picture is drawn from scratch, and a control reacts while it is being drawn.
sealed class Board {
 static readonly Stopwatch clock=Stopwatch.StartNew();
 public Canvas C;
 public Cursor Pointer=Cursors.Default;
 public bool Above;                                // hints appear above the pointer instead of below it
 public float Top;                                 // the highest thing in the picture, only kept if there is room above
 public readonly Dictionary<string,RectangleF> Places=new Dictionary<string,RectangleF>();  // where the controls are
 struct Spring {public float At,Speed;}
 readonly Dictionary<string,float> values=new Dictionary<string,float>();
 readonly Dictionary<string,Spring> springs=new Dictionary<string,Spring>();
 readonly List<Action> after=new List<Action>();
 float x=-9999,y=-9999,step,wheel;                 // the pointer, the seconds since the last picture, and how far the wheel was turned
 bool down,pressed,released,again;
 string active;
 long time,due;
 double moment;
 public float X{get{return x;}}
 public float Y{get{return y;}}
 bool turned;long turnedAt;
 public void Turn(float steps){
  long now=clock.ElapsedMilliseconds;
  if(now-turnedAt>700)wheel=0;
  wheel+=steps;turned=true;turnedAt=now;due=0;
 }
 // So many steps the wheel was turned while the pointer was in this area, `fine` of them for each notch. Whoever asks first
 // gets them. Some wheels turn by less than a notch at a time, and that adds up.
 public int Rolled(RectangleF r,int fine=1){
  if(!turned||open!=null||!r.Contains(x,y))return 0;
  turned=false;
  int by=(int)(wheel*fine);wheel-=by/(float)fine;return by;
 }
 public void Move(float toX,float toY){if(toX==x&&toY==y)return;x=toX;y=toY;due=0;}
 public void Leave(){if(!down)Move(-9999,-9999);}
 public void Press(bool on){
  if(on==down)return;
  down=on;due=0;
  if(on)pressed=true;else released=true;
 }
 public bool Due{get{return clock.ElapsedMilliseconds>=due;}}   // time for the next picture
 public bool Resting{get{return due==long.MaxValue;}}
 public bool Moving{get{return due==0;}}                        // it wants to be drawn with every picture of the monitor
 public void Reset(string id){values.Remove(id);}
 public void Wake(long ms){due=ms<=0?0:Math.Min(due,time+ms);}
 public void Later(Action task){after.Add(task);}               // what a click does waits until the picture is finished
 public Action[] Tasks(){var all=after.ToArray();after.Clear();return all;}
 public void Draw(Canvas canvas,Action<Board> paint){
  for(int i=0;i<3;i++){
   double now=clock.Elapsed.TotalSeconds;
   step=(float)(now-moment>.06?.016:now-moment);   // after a rest a movement begins now
   moment=now;time=(long)(now*1000);due=long.MaxValue;again=false;
   C=canvas;C.Clear();Top=C.H;Pointer=Cursors.Default;
   Places.Clear();hint=null;
   paint(this);
   List();Explain();
   if(released)active=null;
   if(typedIn!=null&&!Places.ContainsKey(typedIn))typedIn=null;  // the field is not there any more
   pressed=released=false;if(turned)wheel=0;turned=false;  // nobody wanted it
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
 // Goes towards a value, a part of the way with every picture.
 public float Ease(string id,float to,float speed){
  float v;
  if(!values.TryGetValue(id,out v))return values[id]=to;
  v+=(to-v)*(1-(float)Math.Exp(-speed*step));
  if(Math.Abs(v-to)<.004f)v=to;else due=0;
  return values[id]=v;
 }
 // Follows a value that jumps quickly but smoothly, and at once what the hand moves.
 public float Glide(string id,float to,bool byHand){
  float last,behind;bool known=values.TryGetValue(id,out last);
  values.TryGetValue(id+" behind",out behind);
  if(known&&!byHand)behind+=last-to;
  behind*=(float)Math.Exp(-24*step);
  if(Math.Abs(behind)<.002f)behind=0;else due=0;
  values[id]=to;values[id+" behind"]=behind;
  return to+behind;
 }
 // Runs from 0 to 1 once after its start. 1 also means that nothing is going on.
 public float Effect(string id,bool start,float seconds){
  float v;
  if(start)v=0;
  else if(!values.TryGetValue(id,out v)||v>=1)return 1;
  else v=Math.Min(1,v+step/seconds);
  if(v<1)due=0;
  return values[id]=v;
 }
 // A spring that is pushed down quickly and swings back. Even the shortest click can be seen.
 float Push(string id,bool on,bool clicked){
  Spring s;
  if(!springs.TryGetValue(id,out s)&&!on&&!clicked)return 0;
  if(clicked&&s.At<.8f)s=new Spring{At=.8f};
  float goal=on?1:0,pace=on?60:34,damping=on?.9f:.5f;
  double a=damping*pace,b=pace*Math.Sqrt(1-damping*damping),off=s.At-goal,k=(s.Speed+a*off)/b,fall=Math.Exp(-a*step),cosine=Math.Cos(b*step),sine=Math.Sin(b*step);
  s.At=(float)(goal+fall*(off*cosine+k*sine));s.Speed=(float)(fall*((b*k-a*off)*cosine-(a*k+b*off)*sine));
  if(Math.Abs(s.At-goal)<.012f&&Math.Abs(s.Speed)<.6f){
   if(!on){springs.Remove(id);return 0;}
   s=new Spring{At=1};
  }else due=0;
  springs[id]=s;
  return s.At;
 }
 // While something new is drawn over something old, the old one does not react.
 public bool Passive;
 public Touch On(string id,RectangleF r,bool enabled=true){
  var t=new Touch();
  if(Passive)return t;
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
  t.Press=Push(id,t.Held&&within,t.Clicked);
  return t;
 }
 public static RectangleF Inset(RectangleF r,float dx,float dy){return new RectangleF(r.X+dx,r.Y+dy,r.Width-2*dx,r.Height-2*dy);}
 static RectangleF Inset(RectangleF r,float d){return Inset(r,d,d);}
 // A symbol that can be clicked.
 public bool Sign(string id,RectangleF r,char symbol,float size,string hint=null,bool enabled=true,bool lit=false){
  var t=On(id,r,enabled);
  int color=Skin.Mix(Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow),Skin.Accent,Ease(id+" lit",lit?1:0,24));
  float a=.35f+.65f*Ease(id+" live",enabled?1:0,24);
  // The strokes of a small one are thinner than a pixel and would be faint.
  for(int i=0;i<(size<10?2:1);i++)C.Sign(symbol,r.X+r.Width/2,r.Y+r.Height/2,size,color,a,1-.22f*t.Press);
  if(hint!=null)Hint(r,hint);
  return t.Clicked;
 }
 public bool Button(string id,RectangleF r,string label){
  var t=On(id,r);r=C.Snap(r);
  float d=C.Line,push=Math.Max(0,Math.Min(1,t.Press));int light=(int)(8*t.Glow-18*push);
  C.Fill(r,Skin.Dark);C.Fill(Inset(r,d),Skin.Mix(Skin.Rim,Skin.Accent,.8f*push));
  C.Gradient(Inset(r,2*d),Skin.Gray(0x23+light),Skin.Gray(0x1E+light+12*push));
  r.Y+=d*(float)Math.Round(push);                  // the words go down with it
  C.Write(label,r,12,Skin.Shade(Skin.Text,20*t.Glow),true,Side.Middle,true);
  return t.Clicked;
 }
 // alive: up to this part a light runs along it again and again, so that it is seen to work even if it hardly moves.
 public void Meter(RectangleF r,float part,string text=null,float light=0,float alive=0){
  r=C.Snap(r);var inside=Inset(r,C.Line);
  C.Fill(r,Skin.Dark);Unlit(inside);
  float full=C.Snap(inside.Width*Math.Max(0,Math.Min(1,part)));
  Bar(new RectangleF(inside.X,inside.Y,full,inside.Height),light);
  if(alive>0){
   const float broad=70;
   float run,end=inside.Width*alive;values.TryGetValue("alive",out run);
   run+=step*280;if(run>end+broad+80)run=0;
   values["alive"]=run;due=0;
   C.Clip(new RectangleF(inside.X,inside.Y,end,inside.Height),()=>C.Light(new RectangleF(inside.X+run-broad,inside.Y,broad,inside.Height),.42f));
  }
  if(text==null)return;
  float half=C.Measure(text,11,true)/2+1,at=Math.Max(r.X+half,Math.Min(r.Right-half,inside.X+full));
  C.Write(text,new RectangleF(at-half,r.Y+r.Height/2-6,2*half+4,17),11,Skin.Gray(0xE6),true,Side.Left,false,true);
 }
 // The lit part of a meter, and the other one.
 public void Bar(RectangleF r,float light=0,float a=1){C.Gradient(r,Skin.Shade(Skin.Accent,light-6),Skin.Shade(Skin.Accent,light-54),a);}
 public void Unlit(RectangleF r,float a=1){C.Gradient(r,Skin.Gray(0x34),Skin.Gray(0x44),a);}
 // A meter that the mouse can move. Returns the part that is lit.
 public float Slider(string id,RectangleF r,float part){
  var t=On(id,Inset(r,-4,-8));
  if(t.Held||t.Ended)part=Math.Max(0,Math.Min(1,(x-r.X)/r.Width));
  Meter(r,Glide(id+" at",part,t.Held&&!t.Began),null,10*t.Glow+16*t.Press);
  return part;
 }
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
 // The inside of a box that takes something: lit while it is in use, darker while it is pressed. Returns the colour of the words.
 int Field(RectangleF r,Touch t,float lit,bool enabled){
  float push=Math.Max(0,Math.Min(1,t.Press)),most=Math.Max(t.Glow,lit);int light=(int)(8*most-10*push);
  C.Fill(r,Skin.Mix(Skin.Dark,Skin.Accent,.6f*Math.Max(push,lit)));C.Gradient(Inset(r,C.Line),Skin.Gray(0x1F+light),Skin.Gray(0x24+light));
  return Skin.Mix(Skin.Gray(0x50),Skin.Gray(0x98+16*most),Ease("live "+r.X+r.Y,enabled?1:0,24));
 }
 // A box that tells what is chosen. A click opens a list.
 sealed class Choice {public string Id;public RectangleF At;public string[] Names;public int Chosen;public bool Seen;}
 Choice open,last;                                 // the one that is open, and the one that is still to be seen
 float rolled;
 bool inList;
 string answered;
 int answer;
 public bool Listing{get{return open!=null;}}
 public void CloseList(){open=null;due=0;}
 public int Drop(string id,RectangleF r,string[] names,int chosen,bool enabled=true){
  if(answered==id&&!Passive){chosen=answer;answered=null;}
  var t=On(id,r,enabled);
  if(t.Clicked){open=new Choice{Id=id};pressed=false;}
  bool mine=open!=null&&open.Id==id&&!Passive;
  r=C.Snap(r);
  float turned=Ease(id+" open",mine?1:0,22);
  int color=Field(r,t,turned,enabled);
  C.Write(names[chosen],new RectangleF(r.X+8,r.Y,r.Width-25,r.Height-1),12,color);
  C.Arrow(r.Right-13,r.Y+r.Height/2-1,1-2*turned,color);
  if(mine){open.At=r;open.Names=names;open.Chosen=chosen;open.Seen=true;}
  return chosen;
 }
 // The open list lies above everything else. It rolls out of its box, and back when something was chosen.
 void List(){
  if(open!=null&&!open.Seen)open=null;             // its box is not there any more
  if(open==null&&last==null)return;
  if(open!=null&&last!=open)rolled=0;
  rolled=Math.Max(0,Math.Min(1,rolled+(open!=null?step/.15f:-step/.11f)));
  if(open==null&&rolled<=0){last=null;return;}
  if(rolled!=(open!=null?1:0))due=0;
  if(open!=null)last=open;
  const float height=20;
  float d=C.Line,width=last.At.Width,part=1-(1-rolled)*(1-rolled)*(1-rolled);
  foreach(string name in last.Names)width=Math.Max(width,C.Measure(name,12,true)+18);
  var r=new RectangleF(last.At.Right-width,last.At.Bottom-d,width,height*last.Names.Length+2*d);
  bool upwards=r.Bottom>C.H-6;
  if(upwards)r.Y=last.At.Y-r.Height+d;
  r=C.Snap(r);Top=Math.Min(Top,r.Y);
  float seen=C.Snap(r.Height*part),away=(r.Height-seen)*(upwards?.35f:-.35f);
  var box=new RectangleF(r.X,upwards?r.Bottom-seen:r.Y,r.Width,seen);
  bool live=open!=null;
  C.Veil(box,Math.Min(1,rolled*2.5f),()=>{
   C.Fill(box,Skin.Mix(Skin.Dark,Skin.Accent,.6f*part));C.Fill(Inset(box,d),Skin.Gray(0x23));
   if(box.Height<=2*d)return;
   C.Clip(Inset(box,d),()=>{
    inList=live;
    for(int i=0;i<last.Names.Length;i++){
     float from=C.Snap(r.Y+d+i*height);
     var line=new RectangleF(r.X+d,from+away,r.Width-2*d,C.Snap(r.Y+d+(i+1)*height)-from);
     var t=On("list"+i,line,live);
     bool chosen=i==last.Chosen;
     if(chosen)C.Fill(line,Skin.Gray(0x1A));else if(t.Glow>0)C.Fill(line,Skin.Gray(0x1A),t.Glow);
     float flash=Effect("list flash"+i,t.Clicked,.25f);
     if(flash<1)C.Fill(line,Skin.Accent,.35f*(1-flash));else if(t.Press>0)C.Fill(line,Skin.Accent,.25f*Math.Min(1,t.Press));
     C.Write(last.Names[i],new RectangleF(line.X+7,line.Y,line.Width-10,line.Height-1),12,chosen?Skin.Accent:Skin.Gray(t.Hover?0xE2:0xCD),chosen||t.Hover);
     if(t.Clicked){answered=last.Id;answer=last.Chosen=i;}
    }
    inList=false;
   });
  });
  if(!live)return;
  if(answered!=null||pressed&&!r.Contains(x,y)){open=null;again=true;due=0;}
  else open.Seen=false;
 }
 // A box for a number. Click it and type: Enter or a click elsewhere takes the number, Esc leaves it as it was.
 string typedIn,typed;
 bool whole,taken;                                 // whole: the next digit replaces everything
 int steps;
 long repeat;
 public bool Typing{get{return typedIn!=null;}}
 public bool Type(Keys k){
  if(typedIn==null)return false;
  if(k>=Keys.NumPad0&&k<=Keys.NumPad9)k=k-Keys.NumPad0+Keys.D0;
  if(k>=Keys.D0&&k<=Keys.D9){
   if(whole)typed="";
   whole=false;if(typed.Length<4)typed+=(char)k;
  }else if(k==Keys.Back||k==Keys.Delete){
   typed=whole||typed.Length==0?"":typed.Substring(0,typed.Length-1);whole=false;
  }else if(k==Keys.Up||k==Keys.Down)steps+=k==Keys.Up?1:-1;
  else if(k==Keys.Enter||k==Keys.Tab)taken=true;
  else if(k==Keys.Escape)typedIn=null;
  else return k<Keys.F1&&k!=Keys.Space;            // no letter shall do what it does elsewhere
  due=0;
  return true;
 }
 public int Number(string id,RectangleF r,int value,int low,int high,bool enabled=true){
  var up=new RectangleF(r.Right-18,r.Y,18,r.Height/2);var down=new RectangleF(up.X,up.Bottom,18,r.Height/2);
  Touch more=On(id+" more",up,enabled),less=On(id+" less",down,enabled),t=On(id,r,enabled&&!more.Hover&&!less.Hover);
  Action begin=()=>{typedIn=id;typed=value.ToString(CultureInfo.InvariantCulture);whole=true;steps=0;taken=false;};
  if(t.Clicked){if(typedIn==id)whole=!whole;else begin();}
  int by=0;
  // An arrow that is held down goes on by itself.
  for(int side=1;side>-2;side-=2){
   var s=side>0?more:less;
   if(s.Began||s.Held&&time>=repeat){by=side;repeat=time+(s.Began?400:40);}
   if(s.Held)Wake(repeat-time);
  }
  if(enabled)by+=Rolled(r);
  bool mine=typedIn==id;
  if(mine){
   int now;if(!int.TryParse(typed,NumberStyles.None,CultureInfo.InvariantCulture,out now))now=value;
   if(steps+by!=0){now=Math.Max(low,Math.Min(high,now+steps+by));typed=now.ToString(CultureInfo.InvariantCulture);whole=true;steps=0;}
   if(taken||pressed&&!r.Contains(x,y)){value=Math.Max(low,Math.Min(high,now));typedIn=null;mine=false;taken=false;again=true;}
  }else if(by!=0)value=Math.Max(low,Math.Min(high,value+by));
  r=C.Snap(r);
  float lit=Ease(id+" lit",mine?1:0,22),d=C.Line;
  int color=Field(r,t,enabled?lit:0,enabled);
  string text=mine?typed:value.ToString(CultureInfo.InvariantCulture);
  float width=C.Measure(text,12),left=r.X+8;
  if(mine&&whole&&width>0)C.Fill(new RectangleF(left-2,r.Y+4,width+4,r.Height-8),Skin.Accent,.38f);
  C.Write(text,new RectangleF(left,r.Y,r.Width-26,r.Height-1),12,mine?Skin.Gray(0xE6):color);
  if(mine&&!whole){
   if(time%1060<530)C.Fill(new RectangleF(left+width+d,r.Y+4,d,r.Height-8),Skin.Gray(0xE6));
   Wake(530-time%530);
  }
  for(int side=0;side<2;side++){
   var s=side==0?more:less;float way=side==0?-1:1,middle=(side==0?up:down).Y+r.Height/4;
   C.Arrow(r.Right-13,middle-1.5f+way*(Math.Max(0,Math.Min(1,s.Press))-.5f),way,enabled?Skin.Mix(Skin.Gray(0x78),Skin.Gray(0xE6),s.Glow):Skin.Gray(0x50));
  }
  return value;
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
   case 0x20A:Board.Turn((short)((long)m.WParam>>16)/120f);return;  // WM_MOUSEWHEEL
   case 0x200:case 0x201:case 0x202:                                // the mouse moves, the left button goes down and up
    int at=unchecked((int)(long)m.LParam);
    Board.Move((short)at/Canvas.Scale,((short)(at>>16)+offset)/Canvas.Scale);
    if(m.Msg==0x200){
     var track=new Track{size=Marshal.SizeOf(typeof(Track)),flags=2,window=Handle};
     if(!Quiet)TrackMouseEvent(ref track);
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
partial class Frame:Form {
 [STAThread] static void Main(string[] args){
  // Every start compiles the program anew. With a list of what the last one needed, a second thread goes ahead with that.
  System.Runtime.ProfileOptimization.SetProfileRoot(AppDomain.CurrentDomain.BaseDirectory);
  System.Runtime.ProfileOptimization.StartProfile("Frame.start");
  SetProcessDPIAware();Application.EnableVisualStyles();
  Application.Run(new Frame(args));
 }
 [StructLayout(LayoutKind.Sequential)]
 struct Sides {public int Left,Top,Right,Bottom;}
 [StructLayout(LayoutKind.Sequential)]
 struct Placing {public P window,after;public int x,y,w,h,flags;}
 [StructLayout(LayoutKind.Sequential)]
 struct Taskbar {public int size;public P window;public int message,edge;public Sides place;public P data;}
 const string dll="user32.dll";
 [DllImport(dll)] static extern bool SetProcessDPIAware();
 [DllImport(dll)] static extern bool IsZoomed(P window);
 [DllImport(dll)] static extern bool SetWindowPos(P window,P after,int x,int y,int w,int h,int flags);
 [DllImport(dll)] static extern int GetWindowLong(P window,int what);
 [DllImport(dll)] static extern int SetWindowLong(P window,int what,int value);
 [DllImport(dll)] static extern int GetSystemMetrics(int what);
 [DllImport(dll)] static extern P SendMessage(P window,int message,P w,P l);
 [DllImport(dll,CharSet=CharSet.Unicode)] static extern P LoadImage(P module,P name,int type,int width,int height,int flags);
 [DllImport("shell32.dll")] static extern P SHAppBarMessage(int message,ref Taskbar bar);
 [DllImport("dwmapi.dll")] static extern int DwmFlush();
 [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(P window,int what,ref int value,int size);
 [DllImport(dll)] static extern int SetWindowRgn(P window,P shape,bool draw);
 [DllImport("gdi32.dll")] static extern P CreateRectRgn(int left,int top,int right,int bottom);
 readonly Panel stage=new Panel();
 readonly Photo photo=new Photo();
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
 bool reveal,hidden;                               // the bar is there, the pointer is not
 string look;
 readonly OwnView own=new OwnView();
 readonly VlcView other=new VlcView();
 Viewer view;                                      // the one of them that shows the open film
 long place;                                       // of the mark in the film, in microseconds
 bool sliding;                                     // it is being moved
 string file;
 string[] near=new string[0];                      // the files of its kind in its folder, in the order of Explorer
 int spot=-1;                                      // which of them it is
 bool arrows;
 string sideLook;
 bool picture,busy,wide,editing;
 Rectangle normal;
 int volume=85,restore=85;
 bool voice=true,hasVoice;
 readonly System.Threading.AutoResetEvent moving=new System.Threading.AutoResetEvent(false);
 volatile bool closing;
 string said,detail,saved;                         // the message above the bar, and the file it is about
 bool bad;
 long saidUntil;
 internal Frame(string[] args){
  Skin.Load();
  SetStyle(ControlStyles.UserPaint|ControlStyles.AllPaintingInWmPaint|ControlStyles.Opaque|ControlStyles.ResizeRedraw,true);
  Text="Frame";BackColor=Color.Black;
  Icon=Mark(SystemInformation.IconSize.Width);
  var area=Screen.FromPoint(MousePosition).WorkingArea;
  float first=Skin.Scale(Screen.FromPoint(MousePosition).Bounds.Height);
  Size=new Size(Math.Min(area.Width,(int)(960*first)),Math.Min(area.Height,(int)(620*first)));
  StartPosition=FormStartPosition.CenterScreen;
  Kept.Load();
  volume=restore=Kept.Get("volume",85,0,100);megabits=Kept.Get("megabits",160,1,400);mode=(RateMode)Kept.Get("mode",0,0,3);
  quality=(Quality)Kept.Get("quality",0,0,3);if(!offered.Contains(quality))quality=Quality.Original;
  bar=new Layer(this,DrawBar);
  sides=new[]{new Layer(this,b=>DrawSide(b,0)),new Layer(this,b=>DrawSide(b,1))};
  stage.BackColor=Color.Black;stage.Visible=false;
  stage.Controls.AddRange(new Control[]{own.Panel,other.Panel,photo});Controls.Add(stage);
  foreach(var c in new Control[]{photo,own.Panel}.Concat(other.Panel.Controls.Cast<Control>()))c.DoubleClick+=(s,e)=>Wide();
  AllowDrop=true;
  DragEnter+=(s,e)=>{if(!busy&&e.Data.GetDataPresent(DataFormats.FileDrop)){e.Effect=DragDropEffects.Copy;Drop(true);}};
  DragLeave+=(s,e)=>Drop(false);
  DragDrop+=(s,e)=>{Drop(false);LoadFile(((string[])e.Data.GetData(DataFormats.FileDrop))[0]);};
  Resize+=(s,e)=>Arrange();
  Move+=(s,e)=>Arrange();
  Activated+=(s,e)=>{Skin.Load();Arrange();Survey();};  // the colour may have been changed in the menu, and there may be new clips
  Load+=(s,e)=>{if(args.Length>0&&!args.Contains("--cut"))Wide();else Arrange();};
  Shown+=(s,e)=>Start(args);
  FormClosing+=(s,e)=>{if(busy){e.Cancel=true;Say("A film is being saved","Cancel it or let it finish first.");}};
  FormClosed+=(s,e)=>{
   tick.Stop();closing=true;moving.Set();Forget();
   Kept.Set("volume",volume>0?volume:restore);Kept.Set("megabits",megabits);Kept.Set("mode",(int)mode);Kept.Set("quality",(int)quality);Kept.Save();
   own.Dispose();other.Dispose();
  };
 }
 // The menu adds --cut behind the name of a clip: it then opens in a window, with the editor.
 void Start(string[] args){
  tick.Tick+=(s,e)=>Beat();tick.Start();
  new System.Threading.Thread(Pulse){IsBackground=true,Name="pulse"}.Start();
  if(args.Length>0)LoadFile(args[0],args.Contains("--cut"));
 }
 static Icon Mark(int size){
  P made=LoadImage(Marshal.GetHINSTANCE(typeof(Frame).Module),(P)32512,1,size,size,0);
  return made==P.Zero?null:Icon.FromHandle(made);
 }
 void Drop(bool on){dropping=on;Invalidate();}
 // ---- the window
 // It never paints over the video. In full screen it has neither a title nor a border, not even for Windows, which would not let
 // it get larger than the place beside the taskbar.
 const int framed=0xCF0000;
 protected override CreateParams CreateParams{get{var p=base.CreateParams;p.Style|=0x02000000;if(wide)p.Style&=~framed;return p;}}
 protected override void OnHandleCreated(EventArgs e){
  base.OnHandleCreated(e);
  shape=Rectangle.Empty;Shape(wide?shape:room);
  // Windows 11 would make the corners round and draw a line around the window.
  int square=1,none=-2;
  DwmSetWindowAttribute(Handle,33,ref square,4);DwmSetWindowAttribute(Handle,34,ref none,4);
  var small=Mark(SystemInformation.SmallIconSize.Width);
  if(small!=null)SendMessage(Handle,0x80,P.Zero,small.Handle);
 }
 // The theme of Windows would cut off its upper corners, unless it has a shape of its own. That is a rectangle larger than any
 // window. Only a maximised one is cut, at the edges of the screen, or else another monitor could show what lies outside. In
 // full screen it has none.
 Rectangle shape,room=whole;
 static readonly Rectangle whole=new Rectangle(0,0,32767,32767);
 void Shape(Rectangle now){
  if(now==shape)return;
  shape=now;SetWindowRgn(Handle,now.IsEmpty?P.Zero:CreateRectRgn(now.Left,now.Top,now.Right,now.Bottom),false);
 }
 protected override void OnPaintBackground(PaintEventArgs e){}
 protected override void OnPaint(PaintEventArgs e){
  int w=ClientSize.Width,h=ClientSize.Height;
  if(w<=0||h<=0||scale==0||wide&&stage.Visible)return;  // in full screen the film is all there is
  if(canvas==null||canvas.Width!=w||canvas.Height!=h||canvas.Scale!=scale)canvas=new Canvas(w,h,scale);
  board.Draw(canvas,DrawWindow);
  foreach(var task in board.Tasks())BeginInvoke(task);
  if(Cursor!=board.Pointer)Cursor=board.Pointer;
  canvas.Show(e.Graphics);
  if(board.Moving)moving.Set();
 }
 void Point(MouseEventArgs e){board.Move(e.X/scale,e.Y/scale);moving.Set();Invalidate();}
 protected override void OnMouseMove(MouseEventArgs e){Point(e);base.OnMouseMove(e);}
 protected override void OnMouseDown(MouseEventArgs e){if(e.Button==MouseButtons.Left){Point(e);board.Press(true);Update();}base.OnMouseDown(e);}
 protected override void OnMouseUp(MouseEventArgs e){if(e.Button==MouseButtons.Left){Point(e);board.Press(false);Update();}base.OnMouseUp(e);}
 protected override void OnMouseLeave(EventArgs e){board.Leave();Invalidate();base.OnMouseLeave(e);}
 protected override void OnMouseWheel(MouseEventArgs e){
  // One setting of Windows sends the wheel here wherever the pointer is.
  if(bar.Contains(Cursor.Position))bar.Board.Turn(e.Delta/120f);
  else if(file!=null&&!picture&&!busy)Loud(volume+(e.Delta>0?5:-5));
  moving.Set();
 }
 protected override void WndProc(ref Message m){
  switch(m.Msg){
   case 0x83:                                      // WM_NCCALCSIZE: the window draws its own frame
    room=whole;
    if(!wide&&IsZoomed(Handle)){
     // When it is maximised, Windows puts the frame outside of the screen.
     var r=(Sides)Marshal.PtrToStructure(m.LParam,typeof(Sides));
     int outside=GetSystemMetrics(32)+GetSystemMetrics(92);
     r.Left+=outside;r.Top+=outside;r.Right-=outside;r.Bottom-=outside;
     var asked=new Taskbar{size=Marshal.SizeOf(typeof(Taskbar))};
     if(((int)SHAppBarMessage(4,ref asked)&1)!=0)r.Bottom--;  // a taskbar that hides only comes back if a line is left free
     room=new Rectangle(outside,outside,r.Right-r.Left,r.Bottom-r.Top);
     Marshal.StructureToPtr(r,m.LParam,false);
    }
    m.Result=P.Zero;return;
   case 0x84:                                      // WM_NCHITTEST
    int at=unchecked((int)(long)m.LParam);
    m.Result=(P)Grasp(PointToClient(new Point((short)at,(short)(at>>16))));return;
   case 0x85:case 0xAE:case 0xAF:m.Result=P.Zero;return;  // WM_NCPAINT, and what the themes send to draw a title and a frame
   case 0x86:m.Result=(P)1;return;                 // WM_NCACTIVATE: once the window has been full screen, Windows draws an old frame over it, even if it is told not to
   case 0x46:                                      // WM_WINDOWPOSCHANGING: in full screen it has the whole monitor, even if it was maximised or the keys of Windows put it aside
    var to=(Placing)Marshal.PtrToStructure(m.LParam,typeof(Placing));
    base.WndProc(ref m);
    if(!wide||(to.flags&3)!=0||to.x<-30000)return;  // it stays where it is, or it goes to the taskbar
    var all=Screen.FromRectangle(new Rectangle(to.x,to.y,to.w,to.h)).Bounds;
    to.x=all.X;to.y=all.Y;to.w=all.Width;to.h=all.Height;
    Marshal.StructureToPtr(to,m.LParam,false);return;
   case 0x47:                                      // WM_WINDOWPOSCHANGED
    if(placing){base.WndProc(ref m);return;}       // the change of the shape sends this, too
    placing=true;
    if(!shape.IsEmpty&&shape!=(wide?Rectangle.Empty:room))Shape(whole);  // what was cut off is to be seen again
    base.WndProc(ref m);
    Shape(wide?Rectangle.Empty:room);              // only now, or else Windows 11 would show the new size with the old picture for a moment
    placing=false;return;
  }
  base.WndProc(ref m);
 }
 // When the window comes back from the taskbar or from full size, Windows has given it the right size already.
 // Windows Forms would then add the frame of Windows, which this window does not have, and it would grow every time.
 bool placing;
 protected override void SetBoundsCore(int x,int y,int width,int height,BoundsSpecified what){if(!placing)base.SetBoundsCore(x,y,width,height,what);}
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
 // Everything changes at once and right after a picture of the monitor, so that nobody sees anything half done. Windows Forms
 // would do it in several steps, and in between Windows would draw a title of old times.
 void Wide(){
  if(busy)return;
  idle.Restart();
  wide=!wide;Cursor=Cursors.Default;
  var to=normal;
  if(wide){normal=Bounds;to=Screen.FromControl(this).Bounds;}
  int style=GetWindowLong(Handle,-16);
  DwmFlush();
  SetWindowLong(Handle,-16,wide?style&~framed:style|framed);
  SetWindowPos(Handle,P.Zero,to.X,to.Y,to.Width,to.Height,0x134);  // what it showed until now is not copied
  Arrange();Update();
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
  if(b.Button("open",new RectangleF(g.X+34,g.Y+70,g.Width-68,25),"Open file"))b.Later(Browse);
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
   float d=c.Line,push=Math.Max(0,Math.Min(1,t.Press));
   c.Fill(r,Skin.Dark);c.Fill(Board.Inset(r,d,d),Skin.Mix(Skin.Rim,Skin.Accent,.8f*push));c.Fill(Board.Inset(r,2*d,2*d),Skin.Gray(0x17+10*t.Glow-8*push));
   c.Sign(side==0?'\uE76B':'\uE76C',r.X+r.Width/2+(side==0?-2:2)*push,r.Y+r.Height/2,17,Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow),1,1-.22f*t.Press);
   if(t.Clicked)b.Later(()=>Go(side));
   if(Beside(side)!=null)b.Hint(r,Path.GetFileNameWithoutExtension(Beside(side)));
  });
 }
 // Switches full screen and opens a file, or closes the editor, at the right end. Returns where the next symbol goes.
 float DrawCommon(Board b,float x,float y){
  if(b.Sign("wide",new RectangleF(x-=29,y-13,29,26),wide?'\uE73F':'\uE740',14,wide?"Leave full screen":"Full screen",!busy))b.Later(Wide);
  x-=29;
  if(editing){if(b.Sign("leave",new RectangleF(x,y-13,29,26),'\uE711',13,"Close",!busy))b.Later(()=>Edit(false));}
  else if(b.Sign("open",new RectangleF(x,y-13,29,26),'\uED25',15,"Open file",!busy))b.Later(Browse);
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
  bool playing=view.Playing;long length=Length;
  if(b.Sign("play",new RectangleF(x,y-13,32,26),playing?Canvas.Pause:'\uF5B0',16,playing?"Pause":"Play"))b.Later(Toggle);
  DrawVolume(b,x+=34,y);
  x+=123;
  right=DrawCommon(b,right,y);
  // The scissors open the editor, and in there they cut.
  if(b.Sign("cut",new RectangleF(right-=29,y-13,29,26),'\uE8C6',14,reading?"Reading the film":editing?"Cut here":"Cut and export",!busy&&(editing?Cuttable:length>0),editing||reading))
   b.Later(()=>{if(!editing)Edit(true);else if(open==1)Snip();});  // a double click only opens it
  if(hasVoice)DrawVoice(b,right-=29,y);
  if(editing){
   float undo=b.Fade("undoing",cut.CanUndo,120);
   var area=new RectangleF(right-=29,y-13,29,26);
   if(undo>0)c.Veil(area,undo,()=>{if(b.Sign("undo",area,'\uE7A7',14,"Undo",!busy&&cut.CanUndo))b.Later(cut.Undo);});
  }
  var clock=new RectangleF(x,y-10,right-x-6,19);
  if(view.Failed)c.Write("Cannot play this file",clock,12,Skin.Shade(Skin.Red,24));
  else c.Write(editing?Exact(film.At(at))+" / "+Exact(length):Time(place)+" / "+Time(length),clock,12,Skin.Dim);
  if(open>0&&cut!=null){
   var g=c.Snap(new RectangleF(r.X+13,y+27,r.Width-26,45));
   c.Veil(Board.Inset(g,0,-10),open,()=>DrawExport(b,g));
  }
  if(!busy)Loud(volume+b.Rolled(r,5));
 }
 // A symbol that switches the sound off, and how loud it is.
 void DrawVolume(Board b,float x,float y){
  if(b.Sign("mute",new RectangleF(x,y-13,28,26),volume==0?'\uE74F':volume<34?'\uE993':volume<67?'\uE994':'\uE995',15,volume==0?"Sound on":"Mute")){
   if(volume>0){restore=volume;Loud(0);}else Loud(restore);
  }
  var lane=new RectangleF(x+33,y-3.5f,74,7);
  Loud((int)Math.Round(b.Slider("volume",lane,volume/100f)*100));
  b.Hint(Board.Inset(lane,-4,-8),volume+"%",true);
 }
 void DrawVoice(Board b,float x,float y){
  if(!b.Sign("voice",new RectangleF(x,y-13,29,26),voice?'\uE720':'\uF781',14,voice?"Your voice is on":"Your voice is off",!busy))return;
  voice=!voice;view.Sound(volume,voice);
 }
 // The whole film from left to right.
 void DrawTimeline(Board b,RectangleF lane,float open){
  var c=b.C;lane=c.Snap(lane);
  var area=Board.Inset(lane,-9,-7);long length=Length;
  var t=b.On("time",area,length>0&&!busy);
  if(editing)Pull(b,t,lane,area);
  else{
   long under=(long)(Math.Max(0,Math.Min(1,(b.X-lane.X)/lane.Width))*length);
   if(t.Began)sliding=true;
   if(sliding){
    if(under!=place||t.Began)view.Seek(place=under,true);
    if(!t.Held){sliding=false;view.Seek(place,false);}
   }
   if(length>0)b.Hint(area,Time(under),true);
  }
  b.Meter(lane,0);
  if(length<=0)return;
  float now=b.Glide("place",(editing?film.At(at):place)/(float)length,(sliding||pulling)&&!t.Began||view.Playing);
  float d=c.Line,left=lane.X+d,mark=c.Snap(lane.X+lane.Width*Math.Max(0,Math.Min(1,now))),to=Math.Min(mark,lane.Right-d),light=10*t.Glow+16*t.Press;
  float over=c.Snap(3+t.Press);                    // whole pixels, so that it stands out equally far above and below
  bool cutting=open>0&&cut!=null;
  if(cutting){DrawParts(b,lane,Math.Max(left,to),open,light);DrawHandles(b,lane,open);}
  else if(to>left)b.Bar(new RectangleF(left,lane.Y+d,to-left,lane.Height-2*d),light);
  c.Fill(new RectangleF(mark-2*d,lane.Y-over,4*d,lane.Height+2*over),Skin.Dark);
  c.Fill(new RectangleF(mark-d,lane.Y-over+d,2*d,lane.Height+2*over-2*d),Skin.Gray(0xF0));
  if(!cutting)return;
  DrawSnip(b,lane);
  c.Veil(new RectangleF(lane.X-14,lane.Bottom+6,lane.Width+28,17),open,()=>DrawPieces(b,lane));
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
   if(saved!=null)c.Sign('\uED25',r.Right-22,r.Y+r.Height/2+1,15,Skin.Mix(Skin.Gray(0xA0),Skin.Gray(0xFF),t.Glow),1,1-.22f*t.Press);
   if(t.Clicked){string path=saved;b.Later(()=>Process.Start("explorer.exe","/select,\""+path+"\""));}
   if(!t.Hover&&b.On("message",r).Clicked)saidUntil=0;
   c.Sign(bad?'\uE7BA':'\uE73E',r.X+24,r.Y+r.Height/2+1,17,bad?Skin.Red:Skin.Accent);
   c.Write(said,new RectangleF(r.X+47,lines.Count==0?r.Y+d:r.Y+7,r.Width-54,lines.Count==0?r.Height:18),12.5f,Skin.Gray(0xE2),true,Side.Left,true);
   for(int i=0;i<lines.Count;i++)c.Write(lines[i],new RectangleF(r.X+47,r.Y+25+15*i,r.Width-47-(saved==null?8:38),15),11,Skin.Dim);
  });
 }
 // Everything the bar shows. It is drawn again when this changes or when something in it moves.
 string Look(){
  if(!reveal||view==null)return reveal+" "+file+" "+saidUntil;
  long length=Length;
  return String.Join(" ",file,wide,reading,busy,view.Playing,view.Failed,length<=0?0:place*bar.Canvas.Width/length,place/1000000,length,volume,hasVoice,voice,saidUntil,editing?at+" "+cut.Version:"");
 }
 void Beat(){
  Watch();RefreshTime();
  bool working=busy&&gauge.Beat();
  string now=Look();
  if(now!=look||working||bar.Board.Due){look=now;bar.Draw();}
  now=arrows+Beside(0)+"|"+Beside(1);
  if(now!=sideLook){sideLook=now;foreach(var side in sides)side.Draw();}
  else foreach(var side in sides)if(side.Board.Due)side.Draw();
  if(!wide&&board.Due)Invalidate();
  // What moves is drawn with every picture of the monitor. Otherwise it is enough to look now and then.
  bool runs=view!=null&&view.Busy||Plays&&bar.Visible||busy||sliding||pulling||bar.Board.Moving||!wide&&board.Moving||sides.Any(s=>s.Board.Moving);
  if(runs)moving.Set();
  tick.Interval=runs?100:bar.Visible||!wide&&!board.Resting?16:file==null?80:50;
 }
 // The timer of Windows is too coarse for a movement: this waits for the monitor.
 void Pulse(){
  var beat=(Action)Beat;
  for(;;){
   moving.WaitOne();
   if(closing)return;
   if(DwmFlush()!=0)System.Threading.Thread.Sleep(7);
   try{BeginInvoke(beat);}catch(InvalidOperationException){return;}
  }
 }
 // In full screen the bar and the pointer go away while the mouse rests, in the window only the arrows do.
 void Watch(){
  bool show=file!=null,free=!editing&&!busy;
  var mouse=Cursor.Position;
  if(mouse!=lastMouse){lastMouse=mouse;idle.Restart();}
  bool moved=idle.ElapsedMilliseconds<2200||MouseButtons!=MouseButtons.None||sides.Any(s=>s.Touched);
  if(show&&wide&&free)show=moved||bar.Contains(mouse);
  reveal=show;
  arrows=show&&free&&(wide||moved&&Bounds.Contains(mouse));
  if(hidden==(wide&&file!=null&&!show))return;
  hidden=!hidden;
  if(hidden)Cursor.Hide();else Cursor.Show();
 }
 void Loud(int value){
  value=Math.Max(0,Math.Min(100,value));
  if(value==volume)return;
  volume=value;if(view!=null)view.Sound(volume,voice);
 }
 protected override bool ProcessCmdKey(ref Message m,Keys k){
  moving.Set();
  if(k==(Keys.Control|Keys.O)){Browse();return true;}
  if(editing){
   if(k==Keys.Escape&&bar.Board.Listing){bar.Board.CloseList();return true;}
   if(EditKey(k))return true;
   if(k==Keys.Escape){if(busy)Save();else Edit(false);return true;}
  }
  if(wide&&k==Keys.Escape||k==Keys.F11&&(wide||file!=null)){Wide();return true;}
  if(file!=null&&!editing&&(k==Keys.PageUp||k==Keys.PageDown||picture&&(k==Keys.Left||k==Keys.Right))){Go(k==Keys.PageUp||k==Keys.Left?0:1);return true;}
  if(file!=null&&!picture){
   if(k==Keys.Space){Toggle();return true;}
   if(k==Keys.E&&!editing){Edit(true);return true;}
   if(k==Keys.Left||k==Keys.Right){view.Seek(place=Math.Max(0,Math.Min(Length,place+(k==Keys.Right?5000000:-5000000))),false);return true;}
   if(k==Keys.Up||k==Keys.Down){Loud(volume+(k==Keys.Up?5:-5));return true;}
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
   if(!pic)own.Prepare();
   Bitmap img=pic?await Task.Run(()=>ReadPhoto(path)):null;
   var found=pic?null:await Task.Run(()=>Film.Quick(path));
   if(version!=loadVersion||IsDisposed||busy){if(img!=null)img.Dispose();return;}
   if(view!=null)view.Close();
   if(photo.Image!=null){var old=photo.Image;photo.Image=null;old.Dispose();}
   bool first=file==null;
   if(editing)Edit(false);
   Forget();
   view=pic?null:OwnView.Can(found)?(Viewer)own:other;
   file=path;picture=pic;film=found;
   spot=Find(path);Survey();
   place=0;sliding=false;
   voice=true;hasVoice=film!=null&&film.Voice;
   idle.Restart();Choose();
   if(first&&!wide&&!cut)Wide();else Arrange();
   if(pic){photo.Image=img;return;}
   view.Film=film;view.Sound(volume,voice);view.Open(path,0,!cut);
   if(cut)Edit(true);
  }catch(Exception ex){
   Say("Cannot open "+Path.GetFileName(path),ex.Message);
   if(file==null&&wide)Wide();
  }
 }
 void Choose(){photo.Visible=picture;own.Panel.Visible=view==own;other.Panel.Visible=view==other;}
 public static Bitmap ReadPhoto(string path){
  if(new[]{".webp",".heic",".heif",".avif"}.Contains(Path.GetExtension(path).ToLowerInvariant())){
   var info=new ProcessStartInfo(Path.Combine(Tools.Folder,Tools.Ffmpeg),
    "-nostdin -v error -i \""+path+"\" -frames:v 1 -sws_flags bicubic+accurate_rnd+full_chroma_int -c:v png -compression_level 1 -f image2pipe pipe:1"){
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
 void Spin(bool right){photo.Image.RotateFlip(right?RotateFlipType.Rotate90FlipNone:RotateFlipType.Rotate270FlipNone);photo.Fit();}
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
 void Toggle(){if(editing)PlayParts();else view.Play(!view.Playing);}
 bool Plays{get{return view!=null&&view.Playing;}}
 long Length{get{return !editing&&view.Length>0?view.Length:film==null?0:film.Length;}}
 static string Time(long us){return TimeSpan.FromMilliseconds(us/1000).ToString(us<3600000000?@"m\:ss":@"h\:mm\:ss");}
 // To the hundredth of a second.
 static string Exact(long us){return TimeSpan.FromMilliseconds((us+500)/1000).ToString(us<3599999500?@"m\:ss\.ff":@"h\:mm\:ss\.ff");}
 // Looks where the film is. While the mouse moves the mark, that counts.
 void RefreshTime(){
  if(view==null)return;
  view.Beat();
  if(view.Failed){
   if(view!=own)return;
   // VLC knows almost everything.
   bool play=view.Playing;view.Close();view=other;Choose();
   view.Film=film;view.Sound(volume,voice);view.Open(file,place,play);told=-1;
   if(editing&&copying==null)Copy();
  }
  if(sliding||pulling)return;
  place=Math.Max(0,Math.Min(Length,view.Position));
  if(editing)Skim();
 }
}
// What the player remembers until the next time. The settings of the overlay lie beside it.
static class Kept {
 public static string File=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),@"Frame\player.ini");
 static readonly SortedDictionary<string,int> values=new SortedDictionary<string,int>();
 public static int Get(string name,int otherwise,int least,int most){int v;return values.TryGetValue(name,out v)?Math.Max(least,Math.Min(most,v)):otherwise;}
 public static void Set(string name,int value){values[name]=value;}
 public static void Load(){
  try{
   foreach(string line in System.IO.File.ReadAllLines(File)){
    var parts=line.Split('=');int value;
    if(parts.Length==2&&int.TryParse(parts[1],NumberStyles.AllowLeadingSign,CultureInfo.InvariantCulture,out value))values[parts[0]]=value;
   }
  }catch(IOException){}catch(UnauthorizedAccessException){}
 }
 public static void Save(){
  try{Directory.CreateDirectory(Path.GetDirectoryName(File));System.IO.File.WriteAllLines(File,values.Select(v=>v.Key+"="+v.Value.ToString(CultureInfo.InvariantCulture)));}
  catch(IOException){}catch(UnauthorizedAccessException){}
 }
}
