"""A fresh headless Firefox, driven through Marionette, and a made-up garage host for it. Standard library only.

Everything is on 127.0.0.1; the browser's proxy settings point nowhere, so a page that asked for another address would fail."""
from contextlib import contextmanager
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import re
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time

WEB=None   # the folder the host serves; garage_check.py sets it

class Handler(SimpleHTTPRequestHandler):
    def log_message(self,*unused): pass
    def do_GET(self):
        if self.path.startswith("/api/"):
            return self.api()
        if self.server.down:
            self.close_connection=True; self.connection.shutdown(socket.SHUT_RDWR); return
        super().do_GET()
    def do_OPTIONS(self):
        self.send_response(204);self.end_headers()
    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin","*")
        self.send_header("Access-Control-Allow-Methods","POST,GET,OPTIONS")
        self.send_header("Access-Control-Allow-Headers","Content-Type,Authorization")
        super().end_headers()
    def do_POST(self): self.api()
    def api(self):
        state=self.server
        with state.lock:
            rc=200
            if not state.host or state.down:rc=503;data={"error":"Fixture offline"}
            elif self.path=="/api/info":data={"garage":"synthetic-garage","local":True}
            elif self.path.startswith("/api/changes?"):
                after=int(self.path.split("=")[-1]);page=state.ops[after:after+4]
                data={"garage":"synthetic-garage","cursor":after+len(page),"ops":page}
            elif self.path=="/api/changes" and self.command=="POST":
                body=json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                if body["garage"]!="synthetic-garage":rc=409;data={"error":"Wrong garage"}
                else:
                    seen={o["id"]:o for o in state.ops}
                    for o in body["ops"]:
                        if o["id"] not in seen:state.ops.append(o);seen[o["id"]]=o
                        elif seen[o["id"]]!=o:rc=409
                    data={"garage":"synthetic-garage","cursor":len(state.ops)}
                    if state.drop_receipt:state.drop_receipt=False;self.close_connection=True;return
            elif self.path=="/api/events":data={"events":[{"date":"2028-02-29","time":"","source":"Synthetic","title":"Calendar fixture"}],"badLines":0}
            elif self.path=="/api/can/status":data=state.receiver
            elif self.path=="/api/can/start" and self.command=="POST":
                body=json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                if not any(o["type"]=="vehicle" and o["key"]==body["vehicle"] for o in state.ops):
                    rc=400;data={"error":"Missing synthetic vehicle"}
                else:
                    capture="synthetic-lan-capture"
                    state.capture={"vehicle":body["vehicle"],"job":body.get("job",""),"interface":body["interface"],
                                   "name":"Synthetic receiver session","status":"recording","started":"2028-01-01T00:00:00Z"}
                    state.ops.append({"id":"synthetic-start","type":"capture","key":capture,"parent":"","body":state.capture.copy()})
                    state.receiver.update(active=True,status="recording",capture=capture,interface=body["interface"])
                    data=state.receiver
            elif self.path=="/api/share":data={"enabled":False,"port":0,"host":"127.0.0.1"}
            else:rc=404;data={"error":"Unknown path"}
            b=json.dumps(data).encode();self.send_response(rc);self.send_header("Content-Type","application/json");self.send_header("Content-Length",str(len(b)));self.end_headers();self.wfile.write(b)

@contextmanager
def server(host):
    s=ThreadingHTTPServer(("127.0.0.1",0),partial(Handler,directory=str(WEB)))
    s.ops=[];s.host=host;s.down=False;s.drop_receipt=False;s.lock=threading.Lock()
    s.receiver={"active":False,"interfaces":[{"id":"synthetic:test","label":"Synthetic CAN receiver"}],"status":"idle","frames":0}
    th=threading.Thread(target=s.serve_forever,daemon=True);th.start()
    try:yield s
    finally:s.shutdown();s.server_close();th.join(3)

class Firefox:
    def __init__(self,profile):
        with socket.socket() as sock:sock.bind(("127.0.0.1",0));port=sock.getsockname()[1]
        self.id=0
        prefs={"marionette.port":port,"remote.active-protocols":1,"network.proxy.type":1,"network.proxy.http":"127.0.0.1","network.proxy.http_port":9,"network.proxy.ssl":"127.0.0.1","network.proxy.ssl_port":9,"network.proxy.no_proxies_on":"127.0.0.1,localhost","browser.shell.checkDefaultBrowser":False,"browser.startup.homepage_override.mstone":"ignore","datareporting.healthreport.uploadEnabled":False}
        (profile/"user.js").write_text("".join(f"user_pref({json.dumps(k)}, {json.dumps(v)});\n" for k,v in prefs.items()))
        self.proc=subprocess.Popen(["firefox","--headless","--no-remote","--profile",str(profile),"--marionette","about:blank"],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,env={**os.environ,"MOZ_CRASHREPORTER_DISABLE":"1","MOZ_DISABLE_TELEMETRY":"1","MOZ_HEADLESS_WIDTH":"1280","MOZ_HEADLESS_HEIGHT":"850"})
        try:
            for _ in range(120):
                try:self.s=socket.create_connection(("127.0.0.1",port),timeout=.4);break
                except OSError:time.sleep(.1)
            else:raise RuntimeError("Firefox did not open Marionette")
            self.s.settimeout(24);self.reader=self.s.makefile("rb");self.read()
            self.call("WebDriver:NewSession",{"capabilities":{"alwaysMatch":{}}})
        except BaseException:self.stop();raise
    def read(self):
        size=b""
        while len(size)<12:
            b=self.reader.read(1)
            if b==b":":break
            if not b:raise RuntimeError("Firefox disconnected")
            size+=b
        return json.loads(self.reader.read(int(size)))
    def call(self,name,params):
        self.id+=1;b=json.dumps([0,self.id,name,params]).encode();self.s.sendall(str(len(b)).encode()+b":"+b)
        msg=self.read()
        if msg[2]:raise RuntimeError(name+" "+str(msg[2].get("message"))[:700])
        return msg[3].get("value") if isinstance(msg[3],dict) else msg[3]
    def js(self,script):return self.call("WebDriver:ExecuteScript",{"script":"return (async()=>{"+script+"})()","args":[],"sandbox":None})
    def wait(self,expr):
        for _ in range(80):
            if self.js("return Boolean("+expr+")"):return
            time.sleep(.1)
        raise AssertionError("Timed out "+expr+" | "+str(self.js("return document.body.innerText.slice(-1200)")))
    def go(self,url):self.call("WebDriver:Navigate",{"url":url});self.ready()
    def ready(self):self.wait("document.getElementById('garageStatus').textContent.includes('Independent') || !document.getElementById('garageStatus').textContent.includes('Opening')");self.wait("document.getElementById('tabs').children.length>0")
    def click(self,label,scope="document"):
        expr="Array.from("+scope+".querySelectorAll('button')).find(b=>b.textContent==="+json.dumps(label)+"&&!b.disabled)"
        self.wait(expr);self.js(expr+".click()")
    def form(self,values):
        self.wait("document.getElementById('dialog').open")
        for k,v in values.items():self.js("document.querySelector('[name="+k+"]').value="+json.dumps(str(v)))
        self.js("document.getElementById('form').requestSubmit()");self.wait("!document.getElementById('dialog').open")
    def stop(self):
        if hasattr(self,"s"):self.s.close()
        if hasattr(self,"proc"):
            self.proc.terminate()
            try:self.proc.wait(4)
            except subprocess.TimeoutExpired:self.proc.kill();self.proc.wait()

def autocross(f,okay,text):
    tabs="document.getElementById('tabs')";dlg="document.getElementById('dialog')"
    def key(k):f.js("document.body.dispatchEvent(new KeyboardEvent('keydown',{key:"+json.dumps(k)+",altKey:true,bubbles:true}))")
    key("7");f.wait("document.querySelector('#tabs [aria-current]').textContent==='Calendar'")
    key("9");f.wait("document.querySelector('#tabs [aria-current]').textContent==='Tires'")
    key("8");okay(f.js("return document.querySelector('#tabs [aria-current]').textContent")=="Events","Alt+7 still Calendar; Alt+8 Events and Alt+9 Tires")
    f.click("Tires",tabs);f.click("Add tire set")
    f.form({"make":"Fixture","model":"RT","size":"225/45R17","date_code":"2426","bought":"2028-01-05","extra_heat_cycles":"2"})
    f.click("Tread depth");f.form({"date":"2028-01-06","depth_LF":"8","depth_RF":"8","depth_LR":"7.5"})
    f.click("Events",tabs);f.click("Add event");f.wait(dlg+".open");f.js("document.querySelector('[name=tire_set]').selectedIndex=1")
    f.form({"date":"2028-02-01","club":"Fixture club","site":"Lot A","class":"CS","air_c":"20","track_c":"30"})
    for run in ({"raw_s":"50.123"},{"raw_s":"49.8","cones":"1"},{"raw_s":"49.9"},{"raw_s":"48.5","dnf":"yes"}):
        f.click("Log run");f.form(run)
    t=text()
    okay("Best 49.900 s (run 3)" in t and "51.800 s" in t and "DNF" in t and "best raw 49.800 s" in t and "20 C (68 F)" in t,
         "UI event: 4 runs with a cone and a DNF give best official 49.900 s, best raw 49.800 s")
    f.click("New setup");f.form({"label":"Base","cold_pa_LF":"32","cold_pa_RF":"32","cold_pa_LR":"30","cold_pa_RR":"30","camber_deg_LF":"-1.5","bar_front":"OEM hole 1","ride_height_m_LF":"5.25","shock_rebound_LF":"3"})
    t=text()
    okay("32.0 psi" in t and "30.0 psi" in t and "5.25 in" in t and "-1.50 deg" in t and "3 clicks" in t and "—" in t and "0.00 deg" not in t,
         "UI setup shows psi, in, deg, clicks and dashes for missing values")
    okay(f.js("""const s=(await GarageStore.open()).view.all('setup')[0].body;
        return Math.abs(s.cold_pa[0]-32*6894.757293168361)<1e-6&&Math.abs(s.ride_height_m[0]-5.25*0.0254)<1e-12&&s.camber_deg[1]===null&&s.shock.bump[0]===null"""),
         "setup stored in SI with missing values null")
    import base64,logger_check
    def pick(path):
        f.wait("document.querySelector('input[type=file]')")
        f.js("const input=document.querySelector('input[type=file]');const dt=new DataTransfer();dt.items.add(new File([Uint8Array.from(atob("
             +json.dumps(base64.b64encode(path.read_bytes()).decode())+"),c=>c.charCodeAt(0))],"+json.dumps(path.name)+"));input.files=dt.files;input.dispatchEvent(new Event('change'))")
    sample=logger_check.V2D/"fixtures"/"vbo_basic.vbo"
    with tempfile.TemporaryDirectory() as tmp:want=logger_check.summary(logger_check.cli(sample,tmp)[0])
    f.click("Import logger file");pick(sample)
    f.wait("document.getElementById('content').innerText.includes('vbo_basic.vbo')")
    t=text()
    okay(f"{want['mph']:.1f} mph" in t and f"{want['duration']:.2f} s" in t and f"{want['ft']:.0f} ft" in t,
         "UI imports a VBO file onto run 1: summary in mph, ft and s equals the vbo2dlog CLI's")
    okay(f.js("const v=(await GarageStore.open()).view,l=v.all('logger')[0];return v.all('logchunk').filter(o=>o.body.logger===l.key).length===l.body.chunks&&l.body.run===1"),
         "logger file stored through the store as a logger record and its pieces")
    bad=logger_check.V2D/"fixtures"/"unknown.txt"
    with tempfile.TemporaryDirectory() as tmp:reason=logger_check.cli(bad,tmp)[1]
    f.click("Import logger file");pick(bad)
    f.wait("document.getElementById('notice').textContent.includes('Refused')")
    okay(f.js("return document.getElementById('notice').textContent")=="Refused: "+reason,"UI shows a refused logger file's reason")
    f.click("All events");f.click("Add event")
    f.form({"date":"2028-03-01","club":"Fixture club","site":"Lot B"})
    f.click("Log run");f.form({"raw_s":"51"})
    f.click("Copy last setup");f.wait(dlg+".open")
    okay(f.js("return document.querySelector('[name=cold_pa_LF]').value")=="32" and f.js("return document.querySelector('[name=bar_front]').value")=="OEM hole 1",
         "Copy last setup pre-fills from the newest setup")
    f.form({"label":"Softer front","cold_pa_LF":"31","bar_front":"OEM hole 2"})
    f.click("Compare with another setup");f.wait(dlg+".open")
    d=f.js("return document.getElementById('dialog').innerText")
    okay("2 changes" in d and "Cold pressure LF" in d and "32.0 psi" in d and "31.0 psi" in d and "Front bar" in d and "Cold pressure RF" not in d,
         "Compare lists exactly the changed fields with units")
    f.click("Close","document.getElementById('formButtons')")
    okay("Track —" in text(),"event without a track temperature shows a dash")
    corner_order(f,okay,text)
    f.click("Tires",tabs);t=text()
    okay("4\n2 events + 2 before the app" in t,"UI heat cycles: 2 events naming the set + 2 before the app = 4")
    okay("\t5\t" in t and "LF 8.0 · RF 8.0 · LR 7.5 · RR — (32nds in)" in t,"UI tire runs and last tread in 32nds with a dash for the unmeasured corner")
    f.click("Retire");f.form({"retired":"2028-03-02"});okay("Retired 2028-03-02" in text(),"tire set retires")
    f.click("Due",tabs);f.click("Add task");f.form({"name":"Brake pads","runs":"4","baselineDate":"2028-01-01"})
    f.click("Add task");f.form({"name":"Brake fluid","events":"3","baselineDate":"2028-01-01"})
    t=text()
    okay("5 of 4 runs (reached)" in t and "by runs" in t and "2 of 3 events · 1 left" in t,"UI Due: pads due by runs (5 of 4), fluid upcoming at 2 of 3 events")

def corner_order(f,okay,text):
    """The corner order setting. Needs the chosen vehicle's event shown, with a setup, and its one tire set read LF 8, RF 8, LR 7.5."""
    tabs="document.getElementById('tabs')";dlg="document.getElementById('dialog')"
    def order(name):
        f.click("Garage settings");f.wait(dlg+".open");f.wait("document.querySelector('#dialog [name=cornerOrder]')")   # the dialog opens before its form is drawn
        f.js("const s=document.querySelector('#dialog [name=cornerOrder]');s.value="+json.dumps(name)+";s.dispatchEvent(new Event('change'))")
        f.click("Close","document.getElementById('formButtons')")
    names=lambda: f.js("return Array.from(document.querySelectorAll('#dialog input')).map(i=>i.name).filter(n=>n)")
    heads=lambda: f.js("return Array.from(document.querySelectorAll('#content table')).map(t=>Array.from(t.querySelectorAll('th')).map(x=>x.textContent).join(' '))")
    order("side")
    okay(" LF LR RF RR" in heads(),"corner order by side: the setup table's columns are LF LR RF RR")
    f.click("Edit setup");f.wait(dlg+".open")
    got=[n for n in names() if n.startswith(("cold_pa_","caster_deg_"))]
    okay(got==["cold_pa_LF","cold_pa_LR","cold_pa_RF","cold_pa_RR","caster_deg_LF","caster_deg_RF"],"corner order by side: the setup form asks LF LR RF RR")
    stored="const v=(await GarageStore.open()).view;return [v.all('setup').map(o=>o.id).sort().join(),GarageModel.canonical(Object.fromEntries(v.all('setup').map(o=>[o.key,o.body])))]"
    before=f.js(stored)
    f.form({})
    for _ in range(40):   # wait for the new version's id: the save has reached the stored garage
        after=f.js(stored)
        if after[0]!=before[0]:break
        time.sleep(.1)
    okay(after[0]!=before[0] and after[1]==before[1],"corner order by side: a setup saved from that form is stored as before, the same keys and each value at its corner"
         +("" if after[1]==before[1] else ": "+before[1]+" became "+after[1]))
    f.click("Tires",tabs)
    okay("LF 8.0 · LR 7.5 · RF 8.0 · RR — (32nds in)" in text(),"corner order by side: tread readings show LF LR RF RR")
    f.click("Tread depth");f.wait(dlg+".open")
    okay(names()==["date","depth_LF","depth_LR","depth_RF","depth_RR"],"corner order by side: the tread form asks LF LR RF RR")
    f.form({"date":"2027-01-01","depth_LF":"1","depth_RF":"2","depth_LR":"3","depth_RR":"4"})
    okay(f.js("const t=(await GarageStore.open()).view.all('tire_set')[0].body.tread.find(x=>x.date==='2027-01-01');"
              "return Object.keys(t).join()==='date,depth_m'&&t.depth_m.every((d,i)=>Math.abs(d-(i+1)*0.0254/32)<1e-12)"),
         "corner order by side: a tread reading is stored LF RF LR RR, as before")
    f.go(f.js("return location.href"));f.click("Tires",tabs)
    f.click("Garage settings");f.wait(dlg+".open");f.wait("document.querySelector('#dialog [name=cornerOrder]')")   # as in order()
    kept=f.js("return document.querySelector('[name=cornerOrder]').value");f.click("Close","document.getElementById('formButtons')")
    t=text()
    okay(kept=="side" and "LF 8.0 · LR 7.5 · RF 8.0 · RR — (32nds in)" in t,"corner order by side is kept over a restart"
         +("" if kept=="side" else ": the setting reads "+repr(kept))+("" if "LF 8.0 · LR 7.5" in t else ": "+t[:300].replace("\n"," | ")))
    order("axle")
    f.click("Tread depth");f.wait(dlg+".open");got=names();f.click("Cancel",dlg)
    okay("LF 8.0 · RF 8.0 · LR 7.5 · RR — (32nds in)" in text() and got==["date","depth_LF","depth_RF","depth_LR","depth_RR"],
         "corner order back to by axle: LF RF LR RR again")

# every colour drawn must be a palette role: the roles' values from the GUI palette (viewer/palette.h), not from the page's own copy
PALETTE={m[1].lower():"#"+m[2] for m in re.finditer(r"#define GUI_([A-Z_]+) 0x([0-9A-F]{6})u",(Path(__file__).resolve().parents[1]/"viewer/palette.h").read_text())}
def rgb(h):return "rgb(%d, %d, %d)"%(int(h[1:3],16),int(h[3:5],16),int(h[5:7],16))
COLOURS=r"""const ok=new Set(__OK),bad=[];let n=0;
for(const e of document.querySelectorAll('body *')){
  if(!e.getClientRects().length)continue;n++;
  const s=getComputedStyle(e),props=['color','background-color'],name=e.tagName.toLowerCase()+(e.className&&typeof e.className==='string'?'.'+e.className.trim().split(/\s+/).join('.'):'');
  for(const d of ['top','right','bottom','left'])if(parseFloat(s.getPropertyValue('border-'+d+'-width'))>0&&s.getPropertyValue('border-'+d+'-style')!=='none')props.push('border-'+d+'-color');
  if(s.outlineStyle!=='none'&&parseFloat(s.outlineWidth)>0)props.push('outline-color');
  for(const p of props){const v=s.getPropertyValue(p);if(!/^rgba\(.*, 0\)$/.test(v)&&!ok.has(v))bad.push(name+' '+p+' '+v)}
  for(const q of ['::before','::after']){const t=getComputedStyle(e,q);if(t.content&&t.content!=='none'&&t.content!=='normal'&&!ok.has(t.color))bad.push(name+q+' color '+t.color)}}
return [n,bad]"""
