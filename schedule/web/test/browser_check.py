#!/usr/bin/env python3
"""Drive a fresh Firefox profile against synthetic local garages. Standard library only."""
import argparse
import json
from pathlib import Path
import sys
import tempfile
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/"test"))
import browser
WEB=browser.WEB=Path(__file__).resolve().parents[1]
from browser import Firefox, server, autocross

def check(f,s1,s2,base,standalone,shot):
    n=0
    def okay(value,desc):
        nonlocal n
        if not value:raise AssertionError(desc)
        n+=1;print(f"PASS {desc}",flush=True)
    def text():return f.js("return document.getElementById('content').innerText")
    f.go(base);f.wait("!!window.scheduleNextDate")
    okay(f.js("return window.scheduleNextDate(20280131,1)") == 20280229,"WASM month-end/leap-year recurrence")
    result=f.js("""const row=(type,key,body)=>({id:key,type,key,parent:'',body});
        const v=GarageModel.project([row('vehicle','v',{name:'Test',segment:'new'}),
          row('reading','r',{vehicle:'v',date:'2028-01-01',miles:120000,segment:'new'}),
          row('task','t',{vehicle:'v',name:'Interval',miles:500,baselineMiles:1,segment:'new'}),
          row('task','u',{vehicle:'v',name:'Unknown interval'}),
          row('task','old',{vehicle:'v',name:'Before cluster change',firstMiles:65000,segment:'old'}),
          row('service','s',{vehicle:'v',task:'t',status:'done',date:'2028-01-02',odometer:null,segment:'new'}),
          row('service','q',{vehicle:'v',task:'u',status:'done',date:'2028-01-02',odometer:120010,segment:'new'})]);
        const rows=GarageModel.deadlines(v,'v','2028-01-03'),t=rows.find(x=>x.task.key==='t'),old=rows.find(x=>x.task.key==='old');
        return rows.find(x=>x.task.key==='u').status==='Needs baseline' && t.miles===null && !old.comparable && old.status!=='Due';""")
    okay(result,"unknown intervals, missing service odometers and replaced clusters keep their uncertainty")
    f.click("Add vehicle");f.form({"name":"Test road car","year":"2004","make":"Fixture","model":"Road","miles":"1000","date":"2027-01-01"})
    f.click("Parts","document.getElementById('tabs')");f.click("Add part");f.form({"name":"Test filter","number":"TEST-01","count":"3"})
    f.click("Due","document.getElementById('tabs')");f.click("Add task");f.form({"name":"Oil change","months":"1","miles":"500","baselineDate":"2028-01-01","baselineMiles":"1000"})
    f.click("Log work");f.js("document.querySelector('[name=date]').value='2028-01-31';document.querySelector('[name=odometer]').value='1200'")
    f.click("Add part used");f.js("document.querySelector('.partsline select').selectedIndex=1");f.form({})
    okay("2028-02-29" in text() and "1,700 mi" in text(),"UI service advances both dates and mileage")
    f.click("Parts","document.getElementById('tabs')");okay("2 ea" in text(),"UI service deducts one filter")
    f.click("History","document.getElementById('tabs')");f.click("Edit","document.querySelector('#content table')");f.js("document.querySelector('.partsline input').value=2");f.form({})
    f.click("Parts","document.getElementById('tabs')");okay("1 ea" in text(),"UI service correction adjusts stock once")
    f.click("Calendar","document.getElementById('tabs')");f.click("Days","document.getElementById('content')");f.wait("document.getElementById('content').innerText.includes('Calendar fixture')");okay("Oil change" in text(),"TSV and due tasks share calendar")
    f.click("Jobs","document.getElementById('tabs')");f.click("Add job");f.form({"name":"Suspension check","symptoms":"A noise","checks":"Inspect linkage"})
    f.click("Record CAN","document.getElementById('content')");f.wait("document.querySelector('[name=job]')");okay(f.js("return document.querySelector('[name=job]').selectedOptions[0].textContent")== "Suspension check","repair job offers attached receive-only recording");f.click("Cancel","document.getElementById('dialog')")
    f.click("Specifications","document.getElementById('tabs')");f.click("Add specification");f.form({"name":"Wheel torque","value":"80","unit":"ft-lb","source":"SIMULATED fixture"})
    f.js("const s=document.getElementById('specSearch');s.value='missingmatch';s.dispatchEvent(new Event('input'))");okay("No matching" in text(),"search filters specification rows")
    autocross(f,okay,text)
    f.click("Due","document.getElementById('tabs')")
    if shot:
        import base64
        snap=f.call("WebDriver:TakeScreenshot",{"full":False});Path(shot).write_bytes(base64.b64decode(snap))
    f.go(base);f.wait("document.getElementById('vehicleSwitch').selectedOptions[0].textContent==='Test road car'");okay(True,"restart retains the synthetic host-backed vehicle")
    f.js("window.__garage=await GarageStore.open();window.__backup=await __garage.backup()")
    backup=f.js("return window.__backup")
    f.go(standalone)
    f.js("window.__garage=await GarageStore.open(); await __garage.restore("+json.dumps(backup)+")")
    okay(f.js("return GarageModel.balance(__garage.view,__garage.view.all('part')[0].key).total") == 1,"backup restore into independent browser reproduces stock")
    got=f.js("const ref=GarageModel.project(JSON.parse("+json.dumps(backup)+").ops),c=GarageModel.canonical,ks=['event','setup','tire_set'];"
             "return [ks.map(t=>__garage.view.all(t).length),ks.every(t=>ref.all(t).every(o=>c(o.body)===c(__garage.view.get(t,o.key)?.body)))]")
    okay(got==[[2,2,1],True],
         "backup restore keeps events, setups and tire sets with their missing values")
    f.js("await __garage.setMode('replica',"+json.dumps(base)+",'')")
    s1.down=True
    f.js("await __garage.save([{id:'offline-b',type:'spec',key:'offline-b',parent:'',body:{vehicle:'test',name:'offline B',value:'B'}}])")
    okay(f.js("return __garage.pending>0 && !!__garage.view.get('spec','offline-b')"),"offline replica saves and queues")
    s1.down=False
    f.go(base);f.js("window.__garage=await GarageStore.open();await __garage.save([{id:'offline-a',type:'spec',key:'offline-a',parent:'',body:{vehicle:'test',name:'offline A',value:'A'}}])")
    f.go(standalone);f.js("window.__garage=await GarageStore.open();await __garage.sync();await __garage.sync()")
    okay(f.js("return !!__garage.view.get('spec','offline-a') && !!__garage.view.get('spec','offline-b') && GarageModel.balance(__garage.view,__garage.view.all('part')[0].key).total===1"),"two copies reconnect twice without double-count")
    f.js("await __garage.setMode('direct',"+json.dumps(base)+",'')")
    s1.down=True
    result=f.js("return await (async()=>{try{await __garage.save([{id:'attempt1',type:'job',key:'attempt-key',parent:'',body:{name:'Held test'}}]);return false}catch{return !__garage.view.get('job','attempt-key')&&(await __garage.unconfirmed()).length===1}})()")
    okay(result,"disconnected direct edit remains unconfirmed outside history")
    s1.down=False;s1.drop_receipt=True
    f.js("try{await __garage.save([{id:'attempt2',type:'job',key:'different-new-key',parent:'',body:{name:'Held test'}}])}catch{}")
    f.js("await __garage.save([{id:'attempt3',type:'job',key:'third-new-key',parent:'',body:{name:'Held test'}}])")
    okay(sum(o["body"].get("name")=="Held test" for o in s1.ops)==1,"ambiguous host receipt retries original operation only once")
    result=f.js("""return await (async()=>{
      const a={id:'base',type:'spec',key:'conflict',parent:'',body:{name:'base'}};
      const b={...a,id:'branch-b',parent:'base',body:{name:'B'}},c={...b,id:'branch-c',body:{name:'C'}};
      await __garage.save([a,b,c]);return __garage.view.conflicts.find(x=>x.key==='conflict').heads.length===2;
    })()""")
    f.click("Garage settings");f.wait("document.querySelectorAll('.conflict details').length===2")
    f.js("const d=Array.from(document.querySelectorAll('.conflict details')).find(d=>JSON.parse(d.querySelector('pre').textContent).name==='B');d.open=true;d.querySelector('button').click()")
    f.wait("!document.querySelector('.conflict') && document.querySelector('[name=mode]')")
    f.click("Close","document.getElementById('formButtons')")
    okay(result and f.js("await __garage.reload();return !__garage.view.conflicts.some(x=>x.key==='conflict')&&__garage.view.get('spec','conflict').body.name==='B'"),
         "Settings retains concurrent corrections and resolves the selected version")
    result=f.js("""const current=__garage.view.get('spec','conflict');try{
        await __garage.receive(__garage.config.id,[{id:'invalid-resolution',type:'spec',key:'different-target',parent:'',body:{_resolves:[current.id]}}]);return false;
      }catch{await __garage.reload();return !__garage.view.get('spec','different-target');}""")
    okay(result,"cross-entity conflict references cannot be merged into IndexedDB")
    f.js("""const csv=GarageModel.template().replace('vehicle,vehicle,name,,','vehicle,vehicle,name,CSV fixture,').replace('spec,wheel torque,value,,','spec,wheel torque,value,91,');const r=GarageModel.vehicleImport(csv);await __garage.save(r.ops)""")
    okay(f.js("return __garage.view.all('spec').some(o=>o.body.name==='wheel torque' && o.body.unit==='ft-lb' && o.body.value==='91')"),"blank CSV imports a fresh vehicle and shop units")
    frame={"ts":"1800000000.000000123","clock":"kernel","id":0,"ext":False,"fd":False,"rtr":False,"err":False,"flags":0,"dlc":1,"len":1,"data":"00"}
    f.js("const f="+json.dumps(frame)+";const h={interface:'test',name:'SIMULATED',started:'2028-01-01'};const raw=ScheduleCAN.encodeLog(h,[f]);const value=ScheduleCAN.parseLog(raw);const v=__garage.view.all('vehicle')[0].key;await __garage.save([{id:'cap',type:'capture',key:'cap',parent:'',body:{vehicle:v,...h,status:'imported',frames:1,chunks:1}},{id:'chunk-1',type:'chunk',key:'chunk-1',parent:'',body:{capture:'cap',seq:0,frames:value.frames}}]);")
    rawBackup=f.js("return await __garage.backup()")
    okay(any(o["type"]=="chunk" and o["body"]["frames"][0]==frame for o in json.loads(rawBackup)["ops"]),"raw frame nanoseconds and bytes survive garage backup")
    result=f.js("""const before=await __garage.backup(),x=JSON.parse(before);x.ops.push({id:'bad',type:'job',key:'bad',parent:'missing',body:{name:'invalid'}});
        try{await __garage.restore(JSON.stringify(x));return false;}catch{return before===await __garage.backup();}""")
    okay(result,"partial backup is rejected before changing the garage")
    f.js("await __garage.fresh()");f.go(standalone)
    f.click("Add vehicle");f.form({"name":"Independent capture fixture"})
    f.click("Jobs","document.getElementById('tabs')");f.click("Add job");f.form({"name":"Independent repair"})
    f.click("CAN","document.getElementById('tabs')");f.click("Choose receiver");f.form({"address":base})
    f.click("Jobs","document.getElementById('tabs')");f.click("Record CAN","document.getElementById('content')");f.form({"interface":"synthetic:test"})
    f.wait("document.getElementById('content').innerText.includes('Synthetic receiver session')")
    f.click("History","document.getElementById('tabs')");s1.down=True
    f.js("window.__garage=await GarageStore.open();window.dispatchEvent(new Event('online'))")
    with s1.lock:
        c="synthetic-lan-capture"
        s1.ops.extend([{"id":"synthetic-lan-chunk","type":"chunk","key":"synthetic-lan-chunk","parent":"","body":{"capture":c,"seq":0,"frames":[frame]}},
                       {"id":"synthetic-stop","type":"capture","key":c,"parent":"synthetic-start","body":{**s1.capture,"status":"complete","frames":1,"chunks":1,"ended":"2028-01-01T00:01:00Z"}}])
        s1.receiver.update(active=False,status="complete",frames=1)
    s1.down=False;f.js("window.dispatchEvent(new Event('online'))")
    f.wait("__garage.view.get('capture','synthetic-lan-capture')?.body.status==='complete'")
    f.click("CAN","document.getElementById('tabs')");f.click("View log","document.getElementById('content')")
    f.wait("document.getElementById('frameView').textContent.includes('1800000000.000000123')")
    okay(f.js("return __garage.config.mode==='independent'&&__garage.view.all('job').length===1&&__garage.view.all('job')[0].body.status==='open'&&__garage.view.all('vehicle').length===1&&__garage.view.all('spec').length===0"),
         "independent paired receiver survives disconnect and imports only its own job recording")
    f.js("await navigator.serviceWorker.ready")
    f.wait("!!navigator.serviceWorker.controller")
    s2.down=True
    f.go(standalone)
    okay("Schedule" in f.js("return document.title"),"offline app shell and saved IndexedDB garage reopen")
    s2.down=False
    return n

if __name__=="__main__":
    ap=argparse.ArgumentParser();ap.add_argument("--screenshot");a=ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="schedule-browser-") as tmp,server(True) as home,server(False) as front:
        f=Firefox(Path(tmp))
        try:n=check(f,home,front,"http://127.0.0.1:"+str(home.server_port),"http://127.0.0.1:"+str(front.server_port),a.screenshot);print(f"PASS {n} real Firefox checks, synthetic HTTP host and garage")
        finally:f.stop()
