using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Windows.Forms;
using System.Runtime.InteropServices;
using System.Diagnostics;
using System.Globalization;
using System.Threading.Tasks;
using System.Linq;
using P=System.IntPtr;

using System.Drawing.Drawing2D;
class VLC {
 const string dll="libvlc.dll";
 [DllImport(dll)] public static extern P libvlc_new(int n,P args);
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
 [DllImport(dll)] public static extern void libvlc_media_player_release(P p);
 [DllImport(dll)] public static extern void libvlc_release(P v);
}
// Separate non-activating backdrop: DWM samples the moving video, never the controls.
sealed class Frost:Form {
 [StructLayout(LayoutKind.Sequential)]
 struct Policy { public int state,flags,tint,animation; }
 [StructLayout(LayoutKind.Sequential)]
 struct Attribute { public int id; public P data; public UIntPtr size; }
 [DllImport("user32.dll")] static extern bool SetWindowCompositionAttribute(P window,ref Attribute attribute);
 public Frost(){
  FormBorderStyle=FormBorderStyle.None;ShowInTaskbar=false;
  StartPosition=FormStartPosition.Manual;BackColor=Color.Black;
 }
 protected override bool ShowWithoutActivation{get{return true;}}
 protected override CreateParams CreateParams{
  get{var p=base.CreateParams;p.ExStyle|=0x08000000|0x80|0x20;return p;}
 }
 protected override void OnPaintBackground(PaintEventArgs e){}
 public bool EnableBlur(){
  int n=Marshal.SizeOf(typeof(Policy));
  P buffer=Marshal.AllocHGlobal(n);
  try{
   Marshal.StructureToPtr(new Policy{state=3},buffer,false);
   var a=new Attribute{id=19,data=buffer,size=(UIntPtr)(uint)n};
   return SetWindowCompositionAttribute(Handle,ref a);
  }catch(EntryPointNotFoundException){return false;}
  finally{Marshal.FreeHGlobal(buffer);}
 }
}
class Glass:Form {
 public static readonly Color Accent=Color.FromArgb(243,246,244);
 public Action<Keys> shortcut;
 public Glass(){
  FormBorderStyle=FormBorderStyle.None;ShowInTaskbar=false;StartPosition=FormStartPosition.Manual;
  DoubleBuffered=true;Font=new Font("Segoe UI",9);ForeColor=Color.White;
  BackColor=Color.FromArgb(21,27,42);ResizeRedraw=true;
 }
 protected override bool ShowWithoutActivation{get{return true;}}
 protected override bool ProcessCmdKey(ref Message m,Keys k){
  if(k==Keys.Escape||k==Keys.F11||k==Keys.Space||k==Keys.Left||k==Keys.Right||k==(Keys.Control|Keys.O)){
   shortcut(k);return true;
  }
  return base.ProcessCmdKey(ref m,k);
 }
 public static GraphicsPath Round(int w,int h,int r){
  var p=new GraphicsPath();int d=2*r;
  p.AddArc(0,0,d,d,180,90);p.AddArc(w-d-1,0,d,d,270,90);
  p.AddArc(w-d-1,h-d-1,d,d,0,90);p.AddArc(0,h-d-1,d,d,90,90);p.CloseFigure();return p;
 }
 readonly Frost frost=new Frost();
 bool blur;
 Bitmap surface;
 public void Attach(Form main){
  frost.Owner=main;
  blur=!SystemInformation.HighContrast&&frost.EnableBlur();
  Owner=blur?(Form)frost:main;
  dirty=true;
 }
 protected override void SetVisibleCore(bool visible){
  if(blur&&visible&&!frost.Visible){
   frost.Bounds=Bounds;
   frost.Show();
   ClipBackdrop();
  }
  base.SetVisibleCore(visible);
  if(visible){dirty=true;Present();}
  if(blur&&!visible&&frost.Visible)frost.Hide();
 }
 protected override void OnLocationChanged(EventArgs e){
  base.OnLocationChanged(e);
  if(blur)frost.Location=Location;
 }
 const int Radius=27;
 void ClipBackdrop(){
  // Keep the native integer clip inside the anti-aliased foreground rim.
  using(var path=Round(Width-4,Height-4,Radius-2))
  using(var transform=new Matrix()){
   transform.Translate(2,2);
   path.Transform(transform);
   frost.Region=new Region(path);
  }
 }
 protected override void OnResize(EventArgs e){
  base.OnResize(e);
  if(Width<=56||Height<=56)return;
  if(blur){frost.Size=Size;ClipBackdrop();}
  dirty=true;
  if(surface!=null){surface.Dispose();surface=null;}
  Invalidate(true);
 }
 protected override void Dispose(bool disposing){
  if(disposing)ReleaseFrame();
  if(disposing&&surface!=null){surface.Dispose();surface=null;}
  base.Dispose(disposing);
 }
 static void Shine(Graphics g,Rectangle bounds,Color center){
  using(var path=new GraphicsPath()){
   path.AddEllipse(bounds);
   using(var b=new PathGradientBrush(path)){
    b.CenterColor=center;b.SurroundColors=new[]{Color.FromArgb(0,center)};
    g.FillPath(b,path);
   }
  }
 }
 // A single premultiplied surface keeps text opaque over translucent material.
 [StructLayout(LayoutKind.Sequential,Pack=1)]
 struct Blend {public byte op,flags,alpha,format;}
 [DllImport("user32.dll")] static extern bool UpdateLayeredWindow(P hwnd,P target,ref Point at,ref Size size,P source,ref Point origin,int key,ref Blend blend,int flags);
 [DllImport("gdi32.dll")] static extern P CreateCompatibleDC(P dc);
 [DllImport("gdi32.dll")] static extern P SelectObject(P dc,P bitmap);
 [DllImport("gdi32.dll")] static extern bool DeleteObject(P bitmap);
 [DllImport("gdi32.dll")] static extern bool DeleteDC(P dc);
 protected override CreateParams CreateParams{
  get{var p=base.CreateParams;p.ExStyle|=0x80000;return p;}
 }
 bool dirty=true;
 [StructLayout(LayoutKind.Sequential)]
 struct Header {
  public int size,width,height;
  public ushort planes,bits;
  public int compression,bytes,x,y,used,important;
 }
 [DllImport("gdi32.dll")] static extern P CreateDIBSection(P dc,ref Header header,uint usage,out P data,P section,uint offset);
 P dc,bitmap,old;
 Bitmap frame;
 void ReleaseFrame(){
  if(frame!=null){frame.Dispose();frame=null;}
  if(old!=P.Zero){SelectObject(dc,old);old=P.Zero;}
  if(bitmap!=P.Zero){DeleteObject(bitmap);bitmap=P.Zero;}
  if(dc!=P.Zero){DeleteDC(dc);dc=P.Zero;}
 }
 void AllocateFrame(){
  ReleaseFrame();
  var h=new Header{size=Marshal.SizeOf(typeof(Header)),width=Width,height=-Height,planes=1,bits=32};
  dc=CreateCompatibleDC(P.Zero);
  P data;
  bitmap=CreateDIBSection(dc,ref h,0,out data,P.Zero,0);
  if(data==P.Zero){ReleaseFrame();throw new InvalidOperationException("Cannot allocate the control surface.");}
  old=SelectObject(dc,bitmap);
  frame=new Bitmap(Width,Height,Width*4,PixelFormat.Format32bppPArgb,data);
 }
 readonly System.Collections.Generic.List<Control> animated=new System.Collections.Generic.List<Control>();
 readonly Fade visibility=new Fade(180);
 byte opacity;
 public void Reveal(bool show){
  visibility.Set(show);
  if(show&&!Visible)Show();
  if(!show&&Visible&&visibility.Value==0)Hide();
 }
 Rail timelineRail;
 bool railDirty;
 public void Watch(Control root){
  if(root is Rail)timelineRail=(Rail)root;
  if(root is IMotion)animated.Add(root);
  root.EnabledChanged+=(s,e)=>dirty=true;
  if(root is Rail)root.Invalidated+=(s,e)=>railDirty=true;
  else root.Invalidated+=(s,e)=>dirty=true;
  root.VisibleChanged+=(s,e)=>dirty=true;
  root.TextChanged+=(s,e)=>dirty=true;
  root.LocationChanged+=(s,e)=>dirty=true;
  foreach(Control child in root.Controls)Watch(child);
 }
 public static void Write(Graphics g,string value,Font font,Color color,Rectangle box,StringAlignment align){
  using(var format=new StringFormat{Alignment=align,LineAlignment=StringAlignment.Center,FormatFlags=StringFormatFlags.NoWrap,Trimming=StringTrimming.EllipsisCharacter})
  using(var b=new SolidBrush(color)){
   g.TextRenderingHint=System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
   g.DrawString(value,font,b,box,format);
  }
 }
 static void PaintChildren(Graphics g,Control root){
  foreach(Control c in root.Controls){
   if(!c.Visible)continue;
   var state=g.Save();
   g.TranslateTransform(c.Left,c.Top);
   var drawable=c as ILayer;
   var label=c as Label;
   if(drawable!=null)drawable.Draw(g);
   else if(label!=null)Write(g,c.Text,c.Font,c.ForeColor,c.ClientRectangle,label.TextAlign==ContentAlignment.TopRight?StringAlignment.Far:StringAlignment.Near);
   else PaintChildren(g,c);
   g.Restore(state);
  }
 }
 public static void RestoreSurface(Graphics g,Bitmap background,Rectangle area){
  g.CompositingMode=CompositingMode.SourceCopy;
  g.DrawImage(background,area,area,GraphicsUnit.Pixel);
  g.CompositingMode=CompositingMode.SourceOver;
  g.SmoothingMode=SmoothingMode.AntiAlias;
 }
 public void Present(){
  if(!Visible||Width<57||Height<57)return;
  byte next=(byte)Math.Round(visibility.Value*255);
  bool fade=next!=opacity;opacity=next;
  if(!dirty)foreach(var c in animated){
   if(c.Visible&&((IMotion)c).Moving){dirty=true;break;}
  }
  if(!dirty&&!railDirty&&!fade)return;
  if(frame==null||frame.Size!=Size){AllocateFrame();dirty=true;}
  if(dirty||railDirty)using(var g=Graphics.FromImage(frame)){
   bool partial=!dirty&&timelineRail.Visible;
   RestoreSurface(g,Surface(),partial?timelineRail.Bounds:ClientRectangle);
   if(partial){
    g.TranslateTransform(timelineRail.Left,timelineRail.Top);
    timelineRail.Draw(g);
   }else PaintChildren(g,this);
  }
  railDirty=dirty=false;
  var at=Location;var size=Size;var origin=Point.Empty;var blend=new Blend{alpha=opacity,format=1};
  if(!UpdateLayeredWindow(Handle,P.Zero,ref at,ref size,dc,ref origin,0,ref blend,2))dirty=true;
 }
 Bitmap Surface(){
  if(surface!=null)return surface;
  const int scale=4;
  surface=new Bitmap(Width,Height,PixelFormat.Format32bppPArgb);
  using(var large=new Bitmap(Width*scale,Height*scale,PixelFormat.Format32bppPArgb)){
  using(var g=Graphics.FromImage(large))
  using(var p=Round(Width,Height,Radius)){
   g.ScaleTransform(scale,scale);
   g.TranslateTransform(.5f,.5f);
   g.SmoothingMode=SmoothingMode.AntiAlias;
   g.SetClip(p);
   using(var b=new SolidBrush(Color.FromArgb(blur?132:213,10,14,13)))g.FillPath(b,p);
   Shine(g,new Rectangle(-Width/2,-Height,Width,Height*2),Color.FromArgb(61,255,255,255));
   Shine(g,new Rectangle(Width/2,0,Width,Height*2),Color.FromArgb(29,248,255,249));
   Shine(g,new Rectangle(Width/2-102,Height/2-52,204,104),Color.FromArgb(22,255,255,255));
   if(Height>120){
    using(var pen=new Pen(Color.FromArgb(31,255,255,255)))g.DrawLine(pen,24,92,Width-24,92);
   }
   g.ResetClip();
   using(var edge=new LinearGradientBrush(ClientRectangle,Color.FromArgb(156,255,255,255),Color.FromArgb(58,255,255,255),65f))
   using(var pen=new Pen(edge,1f))g.DrawPath(pen,p);
  }
  using(var output=Graphics.FromImage(surface)){
   output.CompositingMode=CompositingMode.SourceCopy;
   output.InterpolationMode=InterpolationMode.HighQualityBicubic;
   output.PixelOffsetMode=PixelOffsetMode.Half;
   output.DrawImage(large,ClientRectangle,0,0,large.Width,large.Height,GraphicsUnit.Pixel);
  }
  }
  return surface;
 }
 protected override void OnPaintBackground(PaintEventArgs e){}
}
interface ILayer {void Draw(Graphics g);}
static class Symbols {
 public static void Draw(Graphics g,string icon,float cx,float cy,Color color){
  var state=g.Save();
  g.TranslateTransform(cx,cy);
  g.SmoothingMode=SmoothingMode.AntiAlias;
  using(var pen=new Pen(color,1.45f))
  using(var fill=new SolidBrush(color)){
   pen.StartCap=pen.EndCap=LineCap.Round;pen.LineJoin=LineJoin.Round;
   switch(icon){
    case "Rotate left":case "Rotate right":
     if(icon=="Rotate right")g.ScaleTransform(-1,1);
     g.DrawArc(pen,-6,-5,12,12,210,295);
     g.DrawLines(pen,new[]{new Point(-6,-6),new Point(-6,-1),new Point(-1,-1)});break;
    case "Save copy":case "Export MP4":
     g.DrawLine(pen,0,-7,0,3);g.DrawLines(pen,new[]{new Point(-4,-1),new Point(0,3),new Point(4,-1)});
     g.DrawLines(pen,new[]{new Point(-7,3),new Point(-7,7),new Point(7,7),new Point(7,3)});break;
    case "Cancel export":g.FillRectangle(fill,-5,-5,10,10);break;
    case "H.264":case "HEVC":case "AV1":
     g.DrawRectangle(pen,-7,-5,14,10);
     for(int x=-4;x<=4;x+=4)g.DrawLine(pen,x,-2,x,2);break;
    case "Fast trim":
     g.DrawEllipse(pen,-7,-6,5,5);g.DrawEllipse(pen,-7,1,5,5);
     g.DrawLine(pen,-2,-2,7,5);g.DrawLine(pen,-2,2,7,-5);break;
    case "Quality":
     g.DrawPolygon(pen,new[]{new Point(-8,-2),new Point(-4,-6),new Point(4,-6),new Point(8,-2),new Point(0,7)});
     g.DrawLine(pen,-8,-2,8,-2);break;
    case "Balanced":
     g.DrawLine(pen,-7,-3,7,-3);g.DrawLine(pen,-7,3,7,3);
     g.FillEllipse(fill,-5,-5,4,4);g.FillEllipse(fill,1,1,4,4);break;
    case "Discord":
     g.DrawLine(pen,-7,-6,-1,0);g.DrawLine(pen,7,6,1,0);
     g.DrawLines(pen,new[]{new Point(-6,0),new Point(-1,0),new Point(-1,-5)});
     g.DrawLines(pen,new[]{new Point(6,0),new Point(1,0),new Point(1,5)});break;
    case "\uE768":
     g.FillPolygon(fill,new[]{new PointF(-4,-7),new PointF(7,0),new PointF(-4,7)});break;
    case "\uE769":
     g.FillRectangle(fill,-5,-6,3,12);g.FillRectangle(fill,2,-6,3,12);break;
    case "\uE70F":
     g.DrawPolygon(pen,new[]{new Point(-7,7),new Point(-6,3),new Point(4,-7),new Point(7,-4),new Point(-3,6)});
     g.DrawLine(pen,2,-5,5,-2);break;
    case "\uE8E5":
     g.DrawLines(pen,new[]{new Point(-7,5),new Point(-7,-5),new Point(-2,-5),new Point(0,-3),new Point(6,-3),new Point(6,0)});
     g.DrawPolygon(pen,new[]{new Point(-7,5),new Point(-5,0),new Point(8,0),new Point(6,5)});break;
    case "\uE73F":
    case "\uE740":
     for(int i=0;i<4;i++){
      int edge=icon=="\uE740"?7:3,tip=10-edge;
      g.DrawLine(pen,edge,edge,tip,edge);g.DrawLine(pen,edge,edge,edge,tip);
      g.RotateTransform(90);
     }
     break;
    default:
     g.DrawPolygon(pen,new[]{new Point(-8,-2),new Point(-5,-2),new Point(-1,-6),new Point(-1,6),new Point(-5,2),new Point(-8,2)});
     if(icon=="mute"){g.DrawLine(pen,3,-2,7,2);g.DrawLine(pen,3,2,7,-2);}
     else{
      g.DrawArc(pen,-4,-4,8,8,-45,90);
      if(icon=="loud")g.DrawArc(pen,-7,-7,14,14,-45,90);
     }
     break;
   }
  }
  g.Restore(state);
 }
}
sealed class Fade {
 static readonly Stopwatch clock=Stopwatch.StartNew();
 float from,target;
 long since;
 readonly int duration;
 public Fade(int ms){duration=ms;}
 public float Value{
  get{
   float t=Math.Min(1f,(clock.ElapsedMilliseconds-since)/(float)duration);
   return t>=1?target:from+(target-from)*t*t*(3-2*t);
  }
 }
 public void Set(bool on){
  float next=on?1:0;
  if(next==target)return;
  from=Value;target=next;since=clock.ElapsedMilliseconds;
 }
}
sealed class Disc:IDisposable {
 const int Scale=4;
 static readonly Bitmap scratch=new Bitmap(36*Scale,36*Scale,PixelFormat.Format32bppPArgb);
 readonly Bitmap image=new Bitmap(36,36,PixelFormat.Format32bppPArgb);
 public readonly Fade hover=new Fade(150),active=new Fade(180),press=new Fade(95);
 float h=-1,a=-1,p=-1;
 string icon;
 bool enabled;
 public bool Moving{get{return h!=hover.Value||a!=active.Value||p!=press.Value;}}
 public void Dispose(){image.Dispose();}
 public void Draw(Graphics target,int x,string symbol,bool available){
  if(Moving||symbol!=icon||available!=enabled){
   icon=symbol;enabled=available;
   h=hover.Value;a=active.Value;p=press.Value;
   using(var g=Graphics.FromImage(scratch)){
    g.Clear(Color.Transparent);g.SmoothingMode=SmoothingMode.AntiAlias;
    g.PixelOffsetMode=PixelOffsetMode.Half;
    g.ScaleTransform(Scale,Scale);
    g.TranslateTransform(18,18);g.ScaleTransform(1-.09f*p,1-.09f*p);g.TranslateTransform(-18,-18);
    var box=new RectangleF(1,1,34,34);
    using(var fill=new SolidBrush(Color.FromArgb((int)(22+46*a+26*h+12*p),255,255,255)))
    using(var edge=new LinearGradientBrush(box,Color.FromArgb((int)(100+93*a+38*h),255,255,255),Color.FromArgb((int)(32+54*a+24*h),255,255,255),90f))
    using(var pen=new Pen(edge,1f+.35f*a)){
     g.FillEllipse(fill,box);g.DrawEllipse(pen,box);
    }
    Symbols.Draw(g,symbol,18,18,Color.FromArgb(enabled?245:105,255,255,255));
   }
   using(var g=Graphics.FromImage(image)){
    g.CompositingMode=CompositingMode.SourceCopy;
    g.InterpolationMode=InterpolationMode.HighQualityBicubic;
    g.PixelOffsetMode=PixelOffsetMode.Half;
    g.DrawImage(scratch,new Rectangle(0,0,36,36),0,0,scratch.Width,scratch.Height,GraphicsUnit.Pixel);
   }
  }
  target.DrawImageUnscaled(image,x,0);
 }
}
interface IMotion {bool Moving{get;}}
class Pill:Button,ILayer,IMotion {
 public bool plain;
 readonly Disc disc=new Disc();
 public bool Moving{get{return disc.Moving;}}
 public bool accent{set{disc.active.Set(value);}}
 public Pill(){
  SetStyle(ControlStyles.Opaque|ControlStyles.UserPaint|ControlStyles.ResizeRedraw,true);
  DoubleBuffered=true;
  MouseEnter+=(s,e)=>disc.hover.Set(true);
  MouseLeave+=(s,e)=>disc.hover.Set(false);
  MouseDown+=(s,e)=>disc.press.Set(e.Button==MouseButtons.Left);
  MouseUp+=(s,e)=>disc.press.Set(false);
  MouseCaptureChanged+=(s,e)=>{if(!Capture)disc.press.Set(false);};
 }
 protected override void Dispose(bool disposing){if(disposing)disc.Dispose();base.Dispose(disposing);}
 public void SelectStyle(bool active){accent=active;}
 protected override void OnPaint(PaintEventArgs e){}
 public void Draw(Graphics g){
  disc.Draw(g,(Width-36)/2,Text,Enabled);
  if(!plain)Glass.Write(g,Text,Font,Color.FromArgb(Enabled?245:105,255,255,255),new Rectangle(0,39,Width,20),StringAlignment.Center);
 }
}
class Volume:Control,ILayer,IMotion {
 readonly Disc disc=new Disc();
 public bool Moving{get{return disc.Moving;}}
 protected override void Dispose(bool disposing){if(disposing)disc.Dispose();base.Dispose(disposing);}
 public int Value=85;
 int restore=85;
 public Action<int> changed;
 public Volume(){
  SetStyle(ControlStyles.Opaque|ControlStyles.ResizeRedraw,true);
  DoubleBuffered=true;Cursor=Cursors.Hand;
  MouseDown+=(s,e)=>{
   if(e.Button!=MouseButtons.Left)return;
   disc.press.Set(e.X<36);
   if(e.X<36){if(Value>0){restore=Value;Set(0);}else Set(restore);Capture=false;}
   else{Capture=true;Slide(e.X);}
  };
  MouseLeave+=(s,e)=>{disc.hover.Set(false);disc.press.Set(false);};
  MouseUp+=(s,e)=>disc.press.Set(false);
  MouseMove+=(s,e)=>{disc.hover.Set(e.X<36);if(Capture&&e.Button==MouseButtons.Left)Slide(e.X);};
 }
 void Slide(int x){Set((x-48)*100/Math.Max(1,Width-56));}
 void Set(int n){n=Math.Min(100,Math.Max(0,n));if(n==Value)return;Value=n;Invalidate();changed(Value);}
 protected override void OnPaint(PaintEventArgs e){}
 public void Draw(Graphics g){
  g.SmoothingMode=SmoothingMode.AntiAlias;
  disc.Draw(g,0,Value==0?"mute":Value<50?"quiet":"loud",Enabled);
  int y=Height/2,x=48+(Width-56)*Value/100;
  using(var pen=new Pen(Color.FromArgb(84,255,255,255),3)){
   pen.StartCap=pen.EndCap=LineCap.Round;g.DrawLine(pen,48,y,Width-8,y);
   pen.Color=Color.White;g.DrawLine(pen,48,y,x,y);
  }
  g.FillEllipse(Brushes.White,x-4,y-4,8,8);
 }
}
class Rail:Control,ILayer {
 public long duration,pos,start,end;
 public bool editing;
 public Action<long> seek;
 public Action changed,beginDrag,finishDrag;
 public bool Dragging{get{return drag!=0;}}
 public void Display(long t){
  int before=X(pos);pos=t;
  if(before!=X(pos))Invalidate();
 }
 int drag,offset;
 public Rail(){
  SetStyle(ControlStyles.Opaque|ControlStyles.ResizeRedraw,true);
  DoubleBuffered=true;Cursor=Cursors.Hand;
  MouseDown+=(s,e)=>{
   if(e.Button!=MouseButtons.Left||duration<=0)return;
   int left=Math.Abs(e.X-X(start)+4),right=Math.Abs(e.X-X(end)-4);
   drag=editing&&Math.Min(left,right)<=12?(left==right?(e.X<=X(start)?1:2):left<right?1:2):3;
   offset=drag==1?e.X-X(start):drag==2?e.X-X(end):0;
   Capture=true;beginDrag();if(drag==3)Jump(e.X);
  };
  MouseMove+=(s,e)=>{
   Cursor=editing&&(Math.Abs(e.X-X(start)+4)<=12||Math.Abs(e.X-X(end)-4)<=12)?Cursors.SizeWE:Cursors.Hand;
   if(drag!=0&&Capture)Jump(e.X);
  };
  MouseCaptureChanged+=(s,e)=>{if(!Capture)Finish();};
  MouseUp+=(s,e)=>{Finish();Capture=false;};
 }
 void Finish(){if(drag==0)return;drag=0;finishDrag();}
 void Jump(int x){
  long t=Math.Max(0,Math.Min(duration,(x-offset-10)*duration/Math.Max(1,Width-20)));
  long gap=Math.Min(100,duration);
  long old=drag==1?start:drag==2?end:pos;
  if(drag==1)t=start=Math.Min(t,end-gap);
  if(drag==2)t=end=Math.Max(t,start+gap);
  if(t==old)return;
  pos=t;
  if(drag!=3)changed();
  seek(t);Invalidate();
 }
 int X(long n){return 10+(int)(n*(Width-20)/Math.Max(1,duration));}
 protected override void OnPaint(PaintEventArgs e){}
 public void Draw(Graphics g){
  int y=Height/2;
  g.SmoothingMode=SmoothingMode.AntiAlias;
  using(var pen=new Pen(Color.FromArgb(70,255,255,255),editing?6:4)){
   pen.StartCap=pen.EndCap=LineCap.Round;
   g.DrawLine(pen,10,y,Width-10,y);
   if(duration<=0)return;
   pen.Color=Glass.Accent;
   g.DrawLine(pen,X(editing?start:0),y,X(editing?end:pos),y);
   if(editing){
    foreach(int x in new[]{X(start)-4,X(end)+4}){
     pen.Width=10;g.DrawLine(pen,x,y-6,x,y+6);
     g.DrawLine(Pens.DimGray,x,y-4,x,y+4);
    }
    pen.Color=Color.White;pen.Width=2;
    g.DrawLine(pen,X(pos),y-11,X(pos),y+11);
   }else{
    using(var glow=new SolidBrush(Color.FromArgb(44,255,255,255)))g.FillEllipse(glow,X(pos)-9,y-9,18,18);
    g.FillEllipse(Brushes.White,X(pos)-6,y-6,12,12);
   }
  }
 }
}
class Frame:Form {
 [STAThread] static void Main(string[] args){
  SetProcessDPIAware(); Application.EnableVisualStyles();
  Application.Run(new Frame(args));
 }
 [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
 static Color bg=Color.FromArgb(21,23,29);
 Glass foot=new Glass();
 Panel edit=new Panel{BackColor=Color.Transparent},stage=new Panel(),video=new Panel();
 PictureBox photo=new PictureBox();
 Label clock=new Label(),home=new Label(),status=new Label();
 Button play,save,trim,full,rotate,copy;
 Volume volume=new Volume();
 ToolTip hints=new ToolTip();
 Point lastMouse;
 Stopwatch idle=Stopwatch.StartNew();
 Button folder;
 Button IconButton(string glyph,string hint,Action action){
  var b=Btn(foot,glyph,36,action);
  ((Pill)b).plain=true;
  b.AccessibleName=hint;hints.SetToolTip(b,hint);
  return b;
 }
 Rail rail=new Rail();
 Button[] presets=new Button[3];
 int preset;
 Label range=new Label();
 Timer tick=new Timer{Interval=16};
 readonly Stopwatch timeline=Stopwatch.StartNew();
 long lastSample=-1,sampledAt,lastPoll=-100,nextPreview,pending=-1,holdUntil;
 long shownSecond=-1;
 int lastState=-1;
 bool rangeDirty;
 P vlc,player;
 string file;
 bool picture,busy,wide;
 Rectangle normal;
 FormWindowState previous;
 Process job;
 bool cancel;
 Button Btn(Control parent,string text,int w,Action action,bool accent=false){
  var b=new Pill{Text=text,Width=w,Height=w==36?36:60,FlatStyle=FlatStyle.Flat,accent=accent,Cursor=Cursors.Hand,TabStop=false};
  b.FlatAppearance.BorderSize=0;
  b.Click+=(s,e)=>action();parent.Controls.Add(b);return b;
 }
 int codec;
 bool fastTrim;
 Button codecButton,fastButton;
 static readonly string[] codecs={"H.264","HEVC","AV1"};
 void SelectPreset(int index){
  if(index!=0)fastTrim=false;
  codecButton.Enabled=!fastTrim;
  ((Pill)fastButton).SelectStyle(fastTrim);
  preset=index;
  for(int i=0;i<3;i++){
   ((Pill)presets[i]).SelectStyle(i==index);
  }
  status.Text=fastTrim?"Copy if aligned, else encode":new[]{"Original resolution and FPS","1080p  ·  60 FPS","Under 10 MB"}[index];
 }
 void Pause(){VLC.libvlc_media_player_set_pause(player,1);}
 void RangeChanged(){
  rangeDirty=false;
  range.Text=Stamp(rail.start)+"   —   "+Stamp(rail.end)+"      ·      "+((rail.end-rail.start)/1000d).ToString("0.00",CultureInfo.InvariantCulture)+" s";
 }
 static string Stamp(long ms){return TimeSpan.FromMilliseconds(ms).ToString(ms<3600000?@"mm\:ss\.fff":@"hh\:mm\:ss\.fff");}
 void Editor(){
  if(busy)return;
  edit.Visible=!edit.Visible;
  if(edit.Visible){Pause();RangeChanged();SelectPreset(preset);}
  idle.Restart();LayoutUI();
 }
 Frame(string[] args){
  Text="Frame";BackColor=bg;ForeColor=Color.White;Font=new Font("Segoe UI",10);
  MinimumSize=new Size(810,620);Size=new Size(1120,740);StartPosition=FormStartPosition.CenterScreen;
  Controls.Add(stage);foot.Controls.Add(edit);
  foot.Attach(this);foot.shortcut=k=>{Message m=new Message();ProcessCmdKey(ref m,k);};
  foot.FormClosing+=(s,e)=>{if(e.CloseReason==CloseReason.UserClosing){e.Cancel=true;BeginInvoke(new Action(Close));}};
  Icon=Icon.ExtractAssociatedIcon(Application.ExecutablePath);
  stage.BackColor=Color.FromArgb(10,11,14);stage.Controls.AddRange(new Control[]{video,photo,home});
  video.Visible=photo.Visible=edit.Visible=foot.Visible=false;
  home.Dock=video.Dock=photo.Dock=DockStyle.Fill;photo.SizeMode=PictureBoxSizeMode.Zoom;
  home.Text="Drop a video or photo here\r\n\r\nOpen file   ·   Ctrl + O";
  home.TextAlign=ContentAlignment.MiddleCenter;home.Font=new Font(Font.FontFamily,16);home.Cursor=Cursors.Hand;
  home.Click+=(s,e)=>Browse();photo.DoubleClick+=(s,e)=>Wide();
  trim=IconButton("\uE70F","Edit & export",Editor);
  folder=IconButton("\uE8E5","Open file (Ctrl+O)",Browse);
  full=IconButton("\uE740","Toggle fullscreen (F11)",Wide);
  foot.Controls.AddRange(new Control[]{rail,clock,volume});
  play=IconButton("\uE768","Play / Pause (Space)",Toggle);
  rotate=Btn(foot,"Rotate left",110,()=>Spin(false));
  Btn(foot,"Rotate right",110,()=>Spin(true)).Name="right";
  copy=Btn(foot,"Save copy",118,SavePhoto,true);
  range.Padding=status.Padding=new Padding(0,5,0,0);
  range.ForeColor=status.ForeColor=Color.FromArgb(225,228,226);
  clock.Font=new Font("Segoe UI Semibold",9);
  clock.TextAlign=ContentAlignment.MiddleLeft;
  volume.changed=value=>VLC.libvlc_audio_set_volume(player,value);
  hints.SetToolTip(volume,"Click speaker to mute");
  rail.beginDrag=()=>{if(edit.Visible)Pause();nextPreview=0;};
  rail.seek=t=>pending=t;
  rail.finishDrag=()=>{
   if(rangeDirty)RangeChanged();
   if(pending>=0)Seek(pending);
  };
  clock.BackColor=status.BackColor=range.BackColor=Color.Transparent;
  rail.changed=()=>rangeDirty=true;
  edit.Controls.AddRange(new Control[]{range,status});
  range.SetBounds(0,4,378,27);status.TextAlign=ContentAlignment.TopRight;
  for(int i=0;i<3;i++){
   int index=i;
   presets[i]=Btn(edit,new[]{"Quality","Balanced","Discord"}[i],112,()=>SelectPreset(index));
   presets[i].SetBounds(i*90,37,88,60);
  }
  codecButton=Btn(edit,codecs[0],86,()=>{
   codec=(codec+1)%3;codecButton.Text=codecs[codec];SelectPreset(preset);
  });
  codecButton.Location=new Point(314,37);
  fastButton=Btn(edit,"Fast trim",90,()=>{fastTrim=!fastTrim;SelectPreset(0);});
  fastButton.Location=new Point(406,37);
  save=Btn(edit,"Export MP4",146,Export,true);
  foot.Watch(foot);
  SelectPreset(0);
  AllowDrop=true;DragEnter+=(s,e)=>{if(!busy&&e.Data.GetDataPresent(DataFormats.FileDrop))e.Effect=DragDropEffects.Copy;};
  DragDrop+=(s,e)=>LoadFile(((string[])e.Data.GetData(DataFormats.FileDrop))[0]);
  Resize+=(s,e)=>LayoutUI();
  Move+=(s,e)=>{if(foot.Visible)LayoutUI();};
  Load+=(s,e)=>Wide();
  Shown+=(s,e)=>{
   vlc=VLC.libvlc_new(0,P.Zero);if(vlc==P.Zero){Error("Player unavailable");Close();return;}
   player=VLC.libvlc_media_player_new(vlc);VLC.libvlc_media_player_set_hwnd(player,video.Handle);
   VLC.libvlc_media_player_set_video_title_display(player,-1,0);
   LayoutUI();tick.Tick+=(o,a)=>{UpdateBar();RefreshTime();foot.Present();};tick.Start();
   if(args.Length>0)LoadFile(args[0]);
  };
  FormClosing+=(s,e)=>{if(busy){e.Cancel=true;Error("Cancel or finish the export first.");}};
  FormClosed+=(s,e)=>{tick.Stop();if(player!=P.Zero){VLC.libvlc_media_player_stop(player);VLC.libvlc_media_player_release(player);}if(vlc!=P.Zero)VLC.libvlc_release(vlc);};
 }
 void UpdateBar(){
  if(!wide||file==null||edit.Visible)return;
  var mouse=Cursor.Position;
  if(mouse!=lastMouse){lastMouse=mouse;idle.Restart();}
  bool show=idle.ElapsedMilliseconds<2200||foot.Bounds.Contains(mouse)||
   Control.MouseButtons!=MouseButtons.None;
  if(show&&!foot.Visible)lastPoll=-100;
  foot.Reveal(show);
  tick.Interval=foot.Visible?16:50;
 }
 void LayoutUI(){
  int w=ClientSize.Width,h=ClientSize.Height;
  bool loaded=file!=null;
  if(WindowState==FormWindowState.Minimized)return;
  tick.Interval=loaded?16:80;
  rail.editing=edit.Visible;
  int bottom=picture?92:edit.Visible?204:96;
  int bar=Math.Min(picture?520:736,w-32);
  stage.SetBounds(0,0,w,h);
  var point=PointToScreen(new Point((w-bar)/2,h-bottom-22));
  foot.SetBounds(point.X,point.Y,bar,bottom);
  edit.SetBounds(24,92,bar-48,100);
  status.SetBounds(bar-290,4,242,27);
  save.Location=new Point(bar-194,37);
  trim.Visible=loaded&&!picture;trim.Enabled=rail.duration>0&&!busy;
  int row=picture?16:42;
  full.Text=wide?"\uE73F":"\uE740";
  full.Location=new Point(bar-60,row);
  folder.Location=new Point(bar-104,row);
  trim.Location=new Point(bar-148,row);
  ((Pill)trim).SelectStyle(edit.Visible);
  rail.Visible=clock.Visible=play.Visible=volume.Visible=!picture;
  rotate.Visible=copy.Visible=foot.Controls["right"].Visible=picture;
  rotate.Location=new Point(6,row);foot.Controls["right"].Location=new Point(116,row);copy.Location=new Point(226,row);
  rail.SetBounds(16,7,bar-32,32);play.Location=new Point(20,row);clock.SetBounds(70,row,192,36);
  volume.SetBounds(bar-312,row,140,36);
  if(loaded)foot.Reveal(true);else foot.Hide();
 }
 void Wide(){
  if(busy)return;
  idle.Restart();
  wide=!wide;
  if(wide){edit.Visible=false;previous=WindowState;normal=previous==FormWindowState.Normal?Bounds:RestoreBounds;
   var screen=Screen.FromControl(this);WindowState=FormWindowState.Normal;FormBorderStyle=FormBorderStyle.None;Bounds=screen.Bounds;}
  else{FormBorderStyle=FormBorderStyle.Sizable;Bounds=normal;WindowState=previous;}
  LayoutUI();
 }
 protected override bool ProcessCmdKey(ref Message m,Keys k){
  if(k==(Keys.Control|Keys.O)){Browse();return true;}
  if(k==Keys.Escape&&edit.Visible&&!busy){edit.Visible=false;idle.Restart();LayoutUI();return true;}
  if(k==Keys.F11||(wide&&k==Keys.Escape)){Wide();return true;}
  if(file!=null&&!picture){
   if(k==Keys.Space){Toggle();return true;}
   if(k==Keys.Left||k==Keys.Right){Seek(rail.pos+(k==Keys.Right?5000:-5000));return true;}
  }
  return base.ProcessCmdKey(ref m,k);
 }
 void Error(string msg){MessageBox.Show(this,msg,"Frame",MessageBoxButtons.OK,MessageBoxIcon.Information);}
 void Browse(){
  if(busy)return;
  using(var d=new OpenFileDialog{Filter="Videos and photos|*.mp4;*.mov;*.webm;*.mkv;*.avi;*.m4v;*.wmv;*.ts;*.jpg;*.jpeg;*.png;*.bmp;*.tif;*.tiff;*.gif;*.heic;*.heif;*.webp;*.avif|All files|*.*"})
   if(d.ShowDialog()==DialogResult.OK)LoadFile(d.FileName);
 }
 int loadVersion;
 async void LoadFile(string path){
  if(busy)return;
  try{
   path=Path.GetFullPath(path);if(!File.Exists(path))throw new IOException("File unavailable.");
   int version=++loadVersion;
   bool pic=".jpg .jpeg .bmp .png .tif .tiff .gif .heic .heif .avif .webp".Split(' ').Contains(Path.GetExtension(path).ToLowerInvariant());
   Bitmap img=pic?await Task.Run(()=>ReadPhoto(path)):null;
   if(version!=loadVersion||IsDisposed||busy){if(img!=null)img.Dispose();return;}
   VLC.libvlc_media_player_stop(player);
   if(photo.Image!=null){var old=photo.Image;photo.Image=null;old.Dispose();}
   file=path;picture=pic;home.Visible=edit.Visible=false;
   lastSample=shownSecond=pending=-1;lastState=-1;lastPoll=-100;holdUntil=0;rangeDirty=false;
   status.Text="";rail.duration=rail.start=rail.end=rail.pos=0;
   idle.Restart();photo.Visible=picture;video.Visible=!picture;LayoutUI();
   if(pic){photo.Image=img;return;}
   P media=VLC.libvlc_media_new_path(vlc,System.Text.Encoding.UTF8.GetBytes(path+"\0"));
   if(media==P.Zero)throw new IOException("Cannot read video.");
   VLC.libvlc_media_add_option(media,System.Text.Encoding.UTF8.GetBytes(":avcodec-hw=any\0"));
   VLC.libvlc_media_player_set_media(player,media);VLC.libvlc_media_release(media);
   if(VLC.libvlc_media_player_play(player)<0)throw new IOException("Playback failed.");
   VLC.libvlc_audio_set_volume(player,volume.Value);
  }catch(Exception ex){Error(ex.Message);}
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
   if(d.ShowDialog()!=DialogResult.OK)return;
   if(Same(d.FileName))return;
   try{photo.Image.Save(d.FileName,d.FilterIndex==1?ImageFormat.Png:ImageFormat.Jpeg);}catch(Exception ex){Error(ex.Message);}
  }
 }
 bool Same(string target){
  if(!String.Equals(target,file,StringComparison.OrdinalIgnoreCase))return false;
  Error("Choose a different file to keep the original.");return true;
 }
 void Toggle(){
  int state=VLC.libvlc_media_player_get_state(player);
  if(state==6||state==7){VLC.libvlc_media_player_stop(player);VLC.libvlc_media_player_play(player);}
  else VLC.libvlc_media_player_pause(player);
 }
 void Seek(long t){
  if(rail.duration<=0)return;
  if(VLC.libvlc_media_player_get_state(player)==6){Toggle();if(edit.Visible)Pause();}
  t=Math.Max(0,Math.Min(rail.duration,t));
  pending=-1;lastSample=-1;holdUntil=timeline.ElapsedMilliseconds+160;
  rail.Display(t);
  VLC.libvlc_media_player_set_time(player,Math.Max(0,Math.Min(rail.duration-1,t)));
 }
 static string Time(long ms){return TimeSpan.FromMilliseconds(ms).ToString(ms<3600000?@"mm\:ss":@"hh\:mm\:ss");}
 void RefreshTime(){
  if(file==null||picture||WindowState==FormWindowState.Minimized)return;
  long now=timeline.ElapsedMilliseconds;
  if(rangeDirty)RangeChanged();
  if(rail.Dragging){
   // The thumb tracks every move. Only decode the most recent preview.
   if(pending>=0&&now>=nextPreview){Seek(pending);nextPreview=now+120;}
  }else{
   if(!foot.Visible&&now-lastPoll<400)return;
   if(now-lastPoll>=80){
    lastPoll=now;
    int state=VLC.libvlc_media_player_get_state(player);
    if(rail.duration==0){
     long len=VLC.libvlc_media_player_get_length(player);
     if(len>0){rail.duration=rail.end=len;trim.Enabled=true;rail.Invalidate();shownSecond=-1;}
    }
    if(state!=lastState){
     lastState=state;lastSample=-1;shownSecond=-1;
     play.Text=state==3?"\uE769":"\uE768";
    }
    if(now>=holdUntil){
     long sample=state==6?rail.duration:Math.Max(0,VLC.libvlc_media_player_get_time(player));
     if(sample!=lastSample){lastSample=sample;sampledAt=now;}
    }
   }
   if(lastSample>=0){
    long elapsed=lastState==3?Math.Min(350,now-sampledAt):0;
    rail.Display(Math.Min(rail.duration,lastSample+elapsed));
   }
  }
  if(!foot.Visible||shownSecond==rail.pos/1000)return;
  shownSecond=rail.pos/1000;
  clock.Text=lastState==7?"Cannot play this file":Time(rail.pos)+"   /   "+Time(rail.duration);
 }
 public static string Args(string src,string dest,long from,long to,int mode,int attempt,bool gpu=false,int codec=0){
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
   "-nostdin -hide_banner -loglevel error -progress pipe:1 -ss {0} -i \"{1}\" -t {2} -map 0:v:0 -map 0:a:0? -c:v {7} -pix_fmt yuv420p {3} -vf \"{4}\" -c:a aac -ac 2 -b:a {5}k -movflags +faststart -n \"{6}\"",
   from/1000M,src,seconds,options,filter,audio,dest,encoder);
 }
 static string Probe(string path,string flags){
  var info=new ProcessStartInfo(Path.Combine(Application.StartupPath,"ffprobe.exe"),
   "-v error -select_streams v:0 "+flags+" \""+path+"\""){
   UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};
  using(var p=Process.Start(info)){
   var output=p.StandardOutput.ReadToEndAsync();
   var errors=p.StandardError.ReadToEndAsync();
   if(!p.WaitForExit(8000)){p.Kill();return "";}
   return p.ExitCode==0?output.Result.Trim():"";
  }
 }
 public static bool Aligned(string path,long ms){
  if(ms==0)return true;
  string time=(ms/1000M).ToString(CultureInfo.InvariantCulture);
  var fields=Probe(path,"-read_intervals "+time+"%+#1 -show_entries packet=pts_time,flags -of csv=p=0").Split(',');
  double pts;
  return fields.Length>=2&&fields[1].Contains("K")&&double.TryParse(fields[0],NumberStyles.Float,CultureInfo.InvariantCulture,out pts)&&Math.Abs(pts*1000-ms)<1;
 }
 public static bool ClipMatches(string path,long length){
  string value=Probe(path,"-show_entries stream=start_time,duration -of csv=p=0");
  var fields=value.Split(',');
  double start,duration;
  return fields.Length==2&&double.TryParse(fields[0],NumberStyles.Float,CultureInfo.InvariantCulture,out start)&&
   double.TryParse(fields[1],NumberStyles.Float,CultureInfo.InvariantCulture,out duration)&&
   Math.Abs(start)<.002&&Math.Abs(duration*1000-length)<2;
 }
 public static string CopyArgs(string src,string dest,long from,long to){
  return String.Format(CultureInfo.InvariantCulture,
   "-nostdin -v error -progress pipe:1 -ss {0} -i \"{1}\" -t {2} -map 0:v:0 -map 0:a:0? -c:v copy -c:a aac -b:a 192k -movflags +faststart -n \"{3}\"",
   from/1000M,src,(to-from)/1000M,dest);
 }
 readonly bool[] gpuFailed=new bool[3];
 async void Export(){
  if(busy){cancel=true;try{if(job!=null)job.Kill();}catch(InvalidOperationException){}return;}
  if(rail.end<=rail.start){Error("Out must be later than in.");return;}
  string ext=".mp4";
  using(var d=new SaveFileDialog{Filter="MP4"+"|*"+ext,FileName=Path.GetFileNameWithoutExtension(file)+"-edit"+ext}){
   if(d.ShowDialog()!=DialogResult.OK||Same(d.FileName))return;
   if(!d.FileName.EndsWith(ext,StringComparison.OrdinalIgnoreCase)){Error("Use "+ext+" for this container.");return;}
   string tmp=Path.Combine(Path.GetDirectoryName(d.FileName),Guid.NewGuid().ToString("N")+ext);
   decimal duration=(rail.end-rail.start)/1000M;
   busy=true;cancel=false;rail.Enabled=folder.Enabled=trim.Enabled=false;
   foreach(Control ctrl in edit.Controls)if(ctrl!=save&&ctrl!=status)ctrl.Enabled=false;
   save.Text="Cancel export";status.Text="Encoding…";
   try{
    bool tryGpu=!gpuFailed[codec];
    bool copyClip=fastTrim&&await Task.Run(()=>Aligned(file,rail.start)&&(rail.end==rail.duration||Aligned(file,rail.end)));
    if(cancel){status.Text="Cancelled";return;}
    status.Text=copyClip?"Copying…":fastTrim?"Encoding exact cut…":"Encoding…";
    for(int attempt=0;;)using(job=new Process()){
     job.StartInfo=new ProcessStartInfo(Path.Combine(Application.StartupPath,"ffmpeg.exe"),
      copyClip?CopyArgs(file,tmp,rail.start,rail.end):Args(file,tmp,rail.start,rail.end,preset,attempt,tryGpu,codec)){
      UseShellExecute=false,CreateNoWindow=true,RedirectStandardError=true,RedirectStandardOutput=true};
     job.Start();
     var errors=job.StandardError.ReadToEndAsync();
     string line;
     while((line=await job.StandardOutput.ReadLineAsync())!=null){
      long us;
      if(line.StartsWith("out_time_us=")&&long.TryParse(line.Substring(12),out us))
       status.Text=(copyClip?"Copying video   ":"Encoding   ")+Math.Min(99,Math.Max(0,us/(duration*10000))).ToString("0")+"%";
     }
     await Task.Run(()=>job.WaitForExit());
     string message=await errors;
     if(cancel){status.Text="Cancelled";return;}
     if(copyClip){
      bool valid=job.ExitCode==0&&await Task.Run(()=>ClipMatches(tmp,rail.end-rail.start));
      if(cancel){status.Text="Cancelled";return;}
      if(!valid){copyClip=false;File.Delete(tmp);status.Text="Encoding exact cut…";continue;}
     }
     if(job.ExitCode!=0&&tryGpu){
      tryGpu=false;
      File.Delete(tmp);
      status.Text="Retrying on CPU…";
      continue;
     }
     if(job.ExitCode!=0)throw new IOException(message.Length==0?"Export failed":message.Substring(0,Math.Min(500,message.Length)));
     if(preset==2&&new FileInfo(tmp).Length>=10000000){
      if(attempt++>=3)throw new IOException("Select a shorter clip to fit 10 MB.");
      File.Delete(tmp);continue;
     }
     if(!copyClip&&!tryGpu)gpuFailed[codec]=true;
     if(File.Exists(d.FileName))File.Replace(tmp,d.FileName,null);else File.Move(tmp,d.FileName);
     status.Text=(copyClip?"Copied":"Saved "+codecs[codec])+"   ·   "+(new FileInfo(d.FileName).Length/1000000.0).ToString("0.0")+" MB";break;
    }
   }catch(Exception ex){status.Text="Export failed";Error(ex.Message);}
   finally{
    job=null;busy=false;rail.Enabled=folder.Enabled=trim.Enabled=true;save.Text="Export MP4";
    foreach(Control ctrl in edit.Controls)ctrl.Enabled=true;
    codecButton.Enabled=!fastTrim;
    try{File.Delete(tmp);}catch(IOException){}
   }
  }
 }
}
