using System;
using System.Linq;
using System.Collections.Generic;

// A part of a film, in numbers of its pictures. To is the first one that does not belong to it any more.
struct Part {
 public int From,To;
 public Part(int from,int to){From=from;To=to;}
 public int Count{get{return To-From;}}
 public bool Has(int picture){return picture>=From&&picture<To;}
}
// What stays of a film: parts in their order that never overlap. Two of them can touch each other, then nothing is missing
// between them yet.
sealed class Cut {
 public readonly int All;
 public int Version;                               // counts the changes
 List<Part> parts;                                 // never changed itself: a change makes a new list
 readonly List<List<Part>> before=new List<List<Part>>(),after=new List<List<Part>>();
 List<Part> held;
 public Cut(int all){All=all;parts=new List<Part>{new Part(0,all)};}
 public IList<Part> Parts{get{return parts.AsReadOnly();}}
 public int Count{get{return parts.Sum(p=>p.Count);}}
 public bool CanUndo{get{return before.Count>0;}}
 public bool CanRedo{get{return after.Count>0;}}
 public int Where(int picture){return parts.FindIndex(p=>p.Has(picture));}
 // The part that has this picture, or else the next one. -1 behind the last.
 public int Next(int picture){return parts.FindIndex(p=>p.To>picture);}
 // What is saved: parts that touch each other are one.
 public Part[] Joined(){
  var made=new List<Part>();
  foreach(var p in parts)
   if(made.Count>0&&made[made.Count-1].To==p.From)made[made.Count-1]=new Part(made[made.Count-1].From,p.To);
   else made.Add(p);
  return made.ToArray();
 }
 void Remember(List<Part> old){
  before.Add(old);after.Clear();
  if(before.Count>200)before.RemoveAt(0);
  Version++;
 }
 bool Change(Action<List<Part>> how){
  var made=new List<Part>(parts);
  how(made);
  Remember(parts);parts=made;
  return true;
 }
 public bool Split(int picture){
  int i=Where(picture);
  if(i<0||parts[i].From==picture)return false;
  return Change(p=>{p.Insert(i+1,new Part(picture,p[i].To));p[i]=new Part(p[i].From,picture);});
 }
 // The last part stays: a film without pictures cannot be saved.
 public bool Remove(int index){
  if(index<0||index>=parts.Count||parts.Count<2)return false;
  return Change(p=>p.RemoveAt(index));
 }
 // Brings back what is missing around this picture, as a part of its own.
 public bool Restore(int picture){
  if(picture<0||picture>=All||Where(picture)>=0)return false;
  int next=Next(picture);if(next<0)next=parts.Count;
  return Change(p=>p.Insert(next,new Part(next==0?0:p[next-1].To,next==p.Count?All:p[next].From)));
 }
 // Moves one end of a part. It keeps one picture at least. A neighbour that touches it makes room and keeps one picture,
 // too, so a cut can be moved. Any other stops it.
 public bool Trim(int index,bool end,int picture){
  var all=held??parts;int other=end?index+1:index-1;
  if(index<0||index>=all.Count)return false;
  Part p=all[index],beside=other<0?new Part(0,0):other<all.Count?all[other]:new Part(All,All);
  bool cut=beside.Count>0&&(end?beside.From==p.To:beside.To==p.From);
  picture=end?Math.Max(p.From+1,Math.Min(cut?beside.To-1:beside.From,picture)):Math.Min(p.To-1,Math.Max(cut?beside.From+1:beside.To,picture));
  var made=new List<Part>(all);
  made[index]=end?new Part(p.From,picture):new Part(picture,p.To);
  if(cut)made[other]=end?new Part(Math.Max(beside.From,picture),beside.To):new Part(beside.From,Math.Min(beside.To,picture));
  if(made.SequenceEqual(parts))return false;
  if(held==null)Remember(parts);else Version++;
  parts=made;
  return true;
 }
 // While the mouse moves an end, everything counts as one change, and each move starts from what was there before.
 public void Hold(){held=parts;}
 public void Release(){
  if(held!=null&&!held.SequenceEqual(parts))Remember(held);
  held=null;
 }
 public void Undo(){Step(before,after);}
 public void Redo(){Step(after,before);}
 void Step(List<List<Part>> from,List<List<Part>> to){
  if(from.Count==0||held!=null)return;
  to.Add(parts);
  parts=from[from.Count-1];from.RemoveAt(from.Count-1);
  Version++;
 }
}
