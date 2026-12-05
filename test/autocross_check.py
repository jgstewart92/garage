#!/usr/bin/env python3
"""Autocross model checks (events, setups, tire sets) in headless Firefox; --mutants also proves each check fails on its mutant."""
import json
from pathlib import Path
import sys
import tempfile

from browser import Firefox

MODEL = (Path(__file__).resolve().parents[1] / "web/model.js").read_text()

CHECKS = r"""
const M=window.GarageModel,out=[],near=(a,b,t=1e-9)=>a!==null&&Math.abs(a-b)<=t;
const ok=(name,v)=>out.push([name,!!v]);
const row=(type,key,body)=>({id:key,type,key,parent:'',body});
{ const ev={vehicle:'v',cone_penalty_s:2,runs:[{n:1,raw_s:50.123,cones:0},{n:2,raw_s:49.8,cones:1},
    {n:3,raw_s:49.9,cones:0},{n:4,raw_s:48.5,cones:0,dnf:true}]};
  const s=M.eventSummary(ev);
  ok('best and official times: 4 runs with a cone and a DNF',s.best===49.9&&s.bestRun.n===3&&s.bestRaw===49.8&&
    s.cones===1&&s.dnf===1&&near(M.runOfficial(ev.runs[1],2),51.8)&&M.runOfficial(ev.runs[3],2)===null&&
    near(M.runOfficial({raw_s:50,cones:2},3),56)&&M.runOfficial({raw_s:50,cones:3,official_s:55.5},2)===55.5); }
{ const p=M.project([row('tire_set','t1',{vehicle:'v',make:'A',extra_heat_cycles:3}),row('tire_set','t2',{vehicle:'v',make:'B'}),
    row('event','e1',{vehicle:'v',tire_set:'t1',runs:[{n:1},{n:2}]}),row('event','e2',{vehicle:'v',tire_set:'t1',runs:[{n:1},{n:2},{n:3}]}),
    row('event','e3',{vehicle:'v',tire_set:'t2',runs:[{n:1}]})]);
  const u=M.tireUse(p,'t1'),w=M.tireUse(p,'t2');
  ok('heat cycles count events naming the set plus the extra',u.heatCycles===5&&u.events===2&&u.runs===5&&w.heatCycles===1&&w.runs===1); }
{ const a={cold_pa:[220000,220000,200000,200000],camber_deg:[-2,-2,-1,-1],caster_deg:[7,7],toe_deg:[0,0,0.1,0.1],
    shock:{bump:[3,3,null,null],rebound:[5,5,4,4]},bar_front:'OEM hole 1',bar_rear:'',ride_height_m:[0.13,0.13,0.13,0.13],fuel_m3:0.02,ballast_kg:null};
  const b=JSON.parse(JSON.stringify(a));b.cold_pa[0]=210000;b.shock.rebound[3]=6;b.bar_front='OEM hole 2';
  const ch=M.setupChanges(a,b);
  ok('change list names exactly the changed fields',JSON.stringify(ch.map(c=>c.label))===JSON.stringify(['Cold pressure LF','Shock rebound RR','Front bar'])&&
    ch[0].kind==='pa'&&ch[0].from===220000&&ch[0].to===210000&&ch[1].kind==='clicks'&&M.setupChanges(a,a).length===0); }
{ const U=M.units;
  ok('unit conversions both ways (psi, in, 32nds, lbm, US gal, F)',near(U.psiToPa(1),6894.757293168361,1e-6)&&near(U.paToPsi(6894.757293168361),1,1e-12)&&
    near(U.paToPsi(U.psiToPa(32.5)),32.5)&&U.inToM(1)===0.0254&&near(U.mToIn(0.127),5)&&near(U.n32ToM(32),0.0254)&&
    near(U.mTo32(0.0254*8/32),8)&&near(U.lbmToKg(1),0.45359237)&&near(U.kgToLbm(0.45359237),1)&&
    near(U.galToM3(1),0.003785411784)&&near(U.m3ToGal(0.003785411784),1)&&U.cToF(100)===212&&U.cToF(-40)===-40); }
{ const U=M.units,s=M.eventSummary({runs:[]}),p=M.project([row('tire_set','t',{vehicle:'v',make:'A'})]);
  ok('missing stays missing',s.best===null&&s.bestRaw===null&&s.cones===null&&M.runOfficial({raw_s:50})===null&&
    U.psiToPa(null)===null&&U.psiToPa('')===null&&U.mTo32(undefined)===null&&U.cToF('')===null&&
    M.setupRows({}).every(r=>r.value===null)&&M.tireUse(p,'t').lastTread===null&&M.tireUse(p,'t').heatCycles===0&&
    M.setupChanges({},{}).length===0&&M.setupChanges({},{camber_deg:[0]}).length===1&&
    M.eventSummary({runs:[{n:1,raw_s:50}]}).cones===null); }
{ const svc=(task)=>row('service','s-'+task,{vehicle:'v',task,status:'done',date:'2028-01-10',odometer:1000,segment:'original'});
  const ev=(k,date,n)=>row('event',k,{vehicle:'v',date,runs:Array.from({length:n},(_,i)=>({n:i+1,raw_s:50,cones:0}))});
  const P=M.project([row('vehicle','v',{name:'x',segment:'original'}),row('reading','r',{vehicle:'v',date:'2028-03-02',miles:2000,segment:'original'}),
    row('task','pads',{vehicle:'v',name:'Pads',runs:10}),row('task','fluid',{vehicle:'v',name:'Fluid',events:2}),
    row('task','fluid3',{vehicle:'v',name:'Fluid 3',events:3}),row('task','mix',{vehicle:'v',name:'Mix',miles:5000,runs:10}),
    row('task','mix2',{vehicle:'v',name:'Mix 2',miles:500,runs:20}),row('task','nobase',{vehicle:'v',name:'No basis',runs:10}),
    svc('pads'),svc('fluid'),svc('fluid3'),svc('mix'),svc('mix2'),
    ev('e0','2028-01-05',6),ev('e1','2028-02-01',6),ev('e2','2028-03-01',5),row('event','other',{vehicle:'w',date:'2028-02-02',runs:[{n:1}]})]);
  const D=Object.fromEntries(M.deadlines(P,'v','2028-03-02').map(d=>[d.task.key,d])),u=(k)=>D[k].use[0]||{};
  ok('due by runs counts runs after the last service only',D.pads.status==='Due'&&u('pads').count===11&&
    JSON.stringify(D.pads.dueBy)==='["runs"]');
  ok('due by events',D.fluid.status==='Due'&&u('fluid').count===2&&D.fluid3.status==='Upcoming'&&u('fluid3').count===2&&!u('fluid3').due);
  ok('first to arrive between miles and runs',JSON.stringify(D.mix.dueBy)==='["runs"]'&&D.mix.miles===6000&&
    JSON.stringify(D.mix2.dueBy)==='["miles"]'&&u('mix2').count===11&&!u('mix2').due);
  ok('use count without a basis stays missing',u('nobase').count===null&&D.nobase.status==='Needs baseline'); }
{ const b={cold_pa:[1,2,3,4],caster_deg:[7,8]},rows=()=>M.setupRows(b).filter(r=>/^(cold_pa|caster_deg)\./.test(r.id)).map(r=>r.label+'='+r.id+'='+r.value).join();
  M.setCornerOrder('side');const side=rows(),shown=M.shownCorners().join();M.setCornerOrder('axle');
  ok('corner order by side shows LF LR RF RR and keeps each stored index',shown==='0,2,1,3'&&side===
    'Cold pressure LF=cold_pa.0=1,Cold pressure LR=cold_pa.2=3,Cold pressure RF=cold_pa.1=2,Cold pressure RR=cold_pa.3=4,Caster LF=caster_deg.0=7,Caster RF=caster_deg.1=8');
  ok('corner order by axle is LF RF LR RR',M.shownCorners().join()==='0,1,2,3'&&rows()===
    'Cold pressure LF=cold_pa.0=1,Cold pressure RF=cold_pa.1=2,Cold pressure LR=cold_pa.2=3,Cold pressure RR=cold_pa.3=4,Caster LF=caster_deg.0=7,Caster RF=caster_deg.1=8'); }
return out;
"""

MUTANTS = {
    "cone penalty ignored": ("return Number(run.raw_s) + p * Number(run.cones);", "return Number(run.raw_s);",
                             "best and official"),
    "heat cycles not counting extra": ("heatCycles: events.length + extra", "heatCycles: events.length", "heat cycles"),
    "change list missing a field": ('    ["shock.rebound", "Shock rebound", "clicks", 4],\n', "", "change list"),
    "psi conversion off": ("PA_PER_PSI = 6894.757293168361", "PA_PER_PSI = 6895", "unit conversions"),
    "count before the last service": ("events.filter((o) => o.body.date > basis)", "events.filter(() => true)", "due by runs"),
    "ignore runs limit": ('[["runs", "runs"], ["events", "events"]', '[["events", "events"]', "first to arrive"),
    "by side same as by axle": ("side: [0, 2, 1, 3]", "side: [0, 1, 2, 3]", "corner order by side"),
}


def run(f, source):
    f.js("delete window.GarageModel;" + source)
    return f.js(CHECKS)


def main():
    with tempfile.TemporaryDirectory(prefix="garage-autocross-") as tmp:
        f = Firefox(Path(tmp))
        try:
            f.call("WebDriver:Navigate", {"url": "about:blank"})
            results = run(f, MODEL)
            for name, passed in results:
                print(("PASS " if passed else "FAIL ") + name, flush=True)
            if not all(p for _, p in results) or len(results) != 11:
                return 1
            if "--mutants" in sys.argv:
                for mutant, (old, new, want) in MUTANTS.items():
                    if MODEL.count(old) != 1:
                        print(f"mutant {mutant} changed nothing", file=sys.stderr)
                        return 1
                    failed = [n for n, p in run(f, MODEL.replace(old, new)) if not p]
                    if not any(n.startswith(want) for n in failed):
                        print(f"mutant {mutant} survived (failed: {failed})", file=sys.stderr)
                        return 1
                    print(f"caught {mutant}: FAIL {json.dumps(failed)}", flush=True)
            print(f"PASS {len(results)} autocross model checks" + (f", {len(MUTANTS)} mutants caught" if "--mutants" in sys.argv else ""))
            return 0
        finally:
            f.stop()


if __name__ == "__main__":
    sys.exit(main())
