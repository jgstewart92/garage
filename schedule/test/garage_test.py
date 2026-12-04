#!/usr/bin/env python3
"""Exercise the installed protocol and ordinary SQLite backup with an isolated garage."""
import json, pathlib, socket, sqlite3, subprocess, tempfile, urllib.error, urllib.parse, urllib.request, sys
host, assets = str(pathlib.Path(sys.argv[1]).resolve()), str(pathlib.Path(sys.argv[2]).resolve())
def op(kind,key,body,parent="",oid=None):
    return dict(id=oid or key,type=kind,key=key,parent=parent,body=body)
with tempfile.TemporaryDirectory(prefix="schedule-accept-") as temp:
    dbpath=pathlib.Path(temp)/"test.sqlite3"
    child=subprocess.Popen([host,"--database",str(dbpath),"--assets",assets,"--port","0"],stdout=subprocess.PIPE,text=True)
    try:
        base=child.stdout.readline().strip().split()[-1].rstrip("/")
        def call(path,obj=None,baseurl=base,token=None,expected=200):
            h={"Content-Type":"application/json"}
            if token:h["Authorization"]="Bearer "+token
            request=urllib.request.Request(baseurl+path,data=None if obj is None else json.dumps(obj).encode(),headers=h)
            try:
                with urllib.request.urlopen(request,timeout=5) as f: code=f.status; data=f.read()
            except urllib.error.HTTPError as e:code=e.code; data=e.read()
            assert code==expected,(path,expected,code,data[:200])
            return data if path=="/api/backup" else json.loads(data)
        garage=call("/api/info")["garage"]
        def send(ops,code=200):return call("/api/changes",{"garage":garage,"ops":ops},expected=code)
        vehicle=op("vehicle","v4",{"name":"Fixture Four","segment":"new"})
        part=op("part","filter",{"name":"Filter","vehicles":["v4"]})
        stock=op("stock","stock-open",{"part":"filter","qty":3})
        task=op("task","oil",{"vehicle":"v4","name":"Oil and filter","months":1,"miles":5000,"baselineDate":"2024-01-31","segment":"new"})
        svc=op("service","event",{"vehicle":"v4","date":"2024-02-29","work":"Oil and filter","odometer":10000,"segment":"new","task":"oil","status":"done","parts":[{"part":"filter","qty":1}]})
        send([vehicle,part,stock,task]);send([svc]);send([svc]);assert len(call("/api/changes?after=0")["ops"])==5
        autox=[op("tire_set","ax-tires",{"vehicle":"v4","make":"Fixture","model":"RT","size":"225/45R17","extra_heat_cycles":2,"tread":[{"date":"2024-03-01","depth_m":[0.0063,0.0063,None,0.006]}],"retired":""}),
               op("setup","ax-setup",{"vehicle":"v4","event":"ax-event","label":"Base","cold_pa":[220000,220000,200000,200000],"camber_deg":[-2,-2,None,None],"shock":{"bump":[None,None,None,None],"rebound":[3,3,2,2]},"bar_front":"OEM","fuel_m3":None}),
               op("event","ax-event",{"vehicle":"v4","date":"2024-03-02","tire_set":"ax-tires","setup":"ax-setup","cone_penalty_s":2,"conditions":{"air_c":12.5,"track_c":None,"source":"entered"},"runs":[{"n":1,"raw_s":50.1,"cones":1,"dnf":False,"logger":"ax-log","capture":"","can_offset_s":2.37},{"n":2,"raw_s":None,"cones":None,"dnf":True}]}),
               op("logger","ax-log",{"vehicle":"v4","event":"ax-event","run":1,"name":"fixture.vbo","bytes":40,"start":"2024-03-02T15:00:00.000+00:00","summary":{"duration_s":1.9,"distance_m":None,"top_speed_ms":14.7,"peak_lat_ms2":None,"peak_long_ms2":None},"chunks":2}),
               op("logchunk","ax-log-0",{"logger":"ax-log","seq":0,"text":"# dlog 1.0.0\ntime [s],speed [m/s]\n"}),
               op("logchunk","ax-log-1",{"logger":"ax-log","seq":1,"text":"0,14.7\n"+"1,\n"*200000})]
        send(autox);send(autox)
        with sqlite3.connect(dbpath) as db:
            assert db.execute("SELECT on_hand FROM stock_balance").fetchone()==(2.0,)
            assert db.execute("SELECT due_date FROM due_calendar").fetchone()==("2024-03-29",)
        corrected=op("service","event",{**svc["body"],"date":"2024-03-31","parts":[{"part":"filter","qty":2}]},"event","r1")
        send([corrected]); send([svc,corrected])
        send([op("job","bad",{},"absent","new")],409)
        send([op("part","should-roll-back",{}),op("service","event",{"changed":True},oid="event")],409)
        # Two offline editors of the same revision produce two reviewable branches.
        send([op("service","event",{**corrected["body"],"note":"A"},"r1","r2a")])
        send([op("service","event",{**corrected["body"],"note":"B"},"r1","r2b")])
        for ref in (["filter"], ["future"], ["circular"], "r2a"):
            send([op("service","event",{"_resolves":ref},"r2b","circular")],409)
        send([op("service","event",{**corrected["body"],"_resolves":["r2a"],"note":"A and B"},"r2b","resolved")])
        backup=pathlib.Path(temp)/"restore.sqlite3"; backup.write_bytes(call("/api/backup"))
        read=urllib.request.Request(base+"/api/read-backup",data=backup.read_bytes(),headers={"Content-Type":"application/vnd.sqlite3"})
        with urllib.request.urlopen(read,timeout=5) as response:
            assert isinstance(json.load(response)["ops"],list)
        assert not list(pathlib.Path(temp).glob("*.read-*"))
        with sqlite3.connect(backup) as restored:
            assert restored.execute("PRAGMA journal_mode").fetchone()==("delete",)
            assert restored.execute("PRAGMA integrity_check").fetchone()==("ok",)
            assert restored.execute("SELECT count(*) FROM vehicles").fetchone()==(1,)
            assert restored.execute("SELECT count(*) FROM leaves WHERE entity='event'").fetchone()==(1,)
            assert restored.execute("SELECT on_hand FROM stock_balance").fetchone()==(1.0,)
            assert restored.execute("SELECT due_date FROM due_calendar").fetchone()==("2024-04-30",)
            assert restored.execute("SELECT COUNT(*) FROM operations WHERE entity='should-roll-back'").fetchone()==(0,)
            for o in autox:
                got=restored.execute("SELECT body FROM current_records WHERE type=? AND entity=?",(o["type"],o["key"])).fetchall()
                assert len(got)==1 and json.loads(got[0][0])==o["body"],(o["type"],got)
        with socket.socket() as adjacent:
            port=urllib.parse.urlsplit(base).port
            if port<65535:
                try:adjacent.bind(("127.0.0.1",port+1));adjacent.listen()
                except OSError:pass
            sharing=call("/api/share",{"enabled":True})
        lan="http://127.0.0.1:"+str(sharing["port"])
        call("/api/info",baseurl=lan,expected=401);assert not call("/api/info",baseurl=lan,token=sharing["token"])["local"]
        call("/api/share",baseurl=lan,token=sharing["token"],expected=403)
        assert call("/api/events",baseurl=lan,token=sharing["token"])["events"]==[]
        assert not call("/api/share",{"enabled":False})["enabled"]
        print("PASS service, correction, stock, due dates, two offline revisions, retry, rollback, SQLite restore (event, setup, tire set, logger file kept, nulls kept), LAN pairing")
    finally:
        child.terminate();child.wait(timeout=12)
