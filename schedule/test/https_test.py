#!/usr/bin/env python3
import json, pathlib, socket, ssl, subprocess, sys, tempfile, time, urllib.error, urllib.request
root=pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="schedule-tls-") as td:
    folder=pathlib.Path(td);certs=folder/"tls"
    subprocess.run([sys.executable,str(root/"lan_tls.py"),"--prepare","fd00::19","--certificates",str(certs)],check=True,stdout=subprocess.DEVNULL)
    host=subprocess.Popen([str(root/"schedule-host"),"--assets",str(root/"web"),"--database",str(folder/"fixture.db"),"--port","0"],stdout=subprocess.PIPE,text=True)
    relay=None
    try:
        base=host.stdout.readline().strip().split()[-1].rstrip("/")
        req=urllib.request.Request(base+"/api/share",data=b'{"enabled":true}',headers={"Content-Type":"application/json"})
        with urllib.request.urlopen(req,timeout=5) as response:pair=json.load(response)
        with socket.socket() as sock:sock.bind(("127.0.0.1",0));port=sock.getsockname()[1]
        relay=subprocess.Popen([sys.executable,str(root/"lan_tls.py"),"--certificates",str(certs),"--listen","127.0.0.1","--port",str(port),"--backend-port",str(pair["port"])],stdout=subprocess.PIPE,text=True)
        assert "HTTPS listening" in relay.stdout.readline()
        context=ssl.create_default_context(cafile=certs/"local-ca.pem")
        def get(path,auth=False):
            req=urllib.request.Request("https://localhost:"+str(port)+path,headers={"Authorization":"Bearer "+pair["token"]} if auth else {})
            try:
                with urllib.request.urlopen(req,context=context,timeout=5) as res:return res.status,res.read()
            except urllib.error.HTTPError as e:return e.code,e.read()
        assert get("/api/info")[0]==401
        code,b=get("/api/info",True);assert code==200 and json.loads(b)["local"] is False
        assert get("/api/share",True)[0]==403 and get("/index.html")[0]==200
        print("PASS trusted LAN HTTPS, offline shell assets, paired data and host-only controls")
    finally:
        if relay:relay.terminate();relay.wait(8)
        host.terminate();host.wait(8)
