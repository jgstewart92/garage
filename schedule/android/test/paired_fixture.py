"""Expose a real Schedule LAN receiver and a virtual CAN device to the Android emulator."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import threading
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[2]
VCAN = "scandroid0"

def request(port, path, body=None):
    enc = json.dumps(body).encode() if body is not None else None
    req = Request("http://127.0.0.1:"+str(port)+path, data=enc, headers={"Content-Type":"application/json"})
    with urlopen(req,timeout=4) as reply:
        return json.load(reply)

def relay_connection(client, port):
    """Pass bytes between the two loopbacks across a test-only network namespace."""
    with client:
        try:
            with socket.create_connection(("127.0.0.1",port),timeout=4) as receiver:
                while sockets := select.select((client,receiver),(),(),12)[0]:
                    for src in sockets:
                        buf=src.recv(65536)
                        if not buf:return
                        (receiver if src is client else client).sendall(buf)
        except OSError:
            return

def relay(listener, port):
    while True:
        try: client,_=listener.accept()
        except OSError: return
        threading.Thread(target=relay_connection,args=(client,port),daemon=True).start()

def isolated_receiver(testdir, localfd, sharefd, parent_ns):
    if os.stat("/proc/self/ns/net").st_ino == parent_ns or socket.if_nameindex()!=[(1,"lo")]:
        raise RuntimeError("An empty private network namespace is required for this CAN fixture")
    for args in (["link","set","lo","up"],["link","add",VCAN,"type","vcan"],["link","set",VCAN,"up"]):
        subprocess.run(["ip",*args],check=True)
    local,shared = socket.socket(fileno=localfd),socket.socket(fileno=sharefd)
    port=local.getsockname()[1]
    proc=subprocess.Popen([str(ROOT/"schedule-host"),"--database",str(testdir/"host.sqlite3"),
                           "--port",str(port),"--assets",str(ROOT/"web")],
                          stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True)
    try:
        if not proc.stdout.readline().startswith("Schedule ready "):raise RuntimeError("Receiver did not start")
        for listener in (local,shared):
            threading.Thread(target=relay,args=(listener,listener.getsockname()[1]),daemon=True).start()
        print("READY",flush=True)
        with socket.socket(socket.AF_CAN,socket.SOCK_RAW,socket.CAN_RAW) as fixture:
            fixture.setsockopt(socket.SOL_CAN_RAW,socket.CAN_RAW_FD_FRAMES,1)
            fixture.bind((VCAN,))
            for cmd in sys.stdin:
                if cmd.strip()=="one":
                    fixture.send(struct.pack("=IBBBB8s",0x345,3,0,0,0,b"\x00\x81\xfe"))
                elif cmd.strip()=="two":
                    fixture.send(struct.pack("=IBBBB64s",0x80000000|0x1f101010,12,5,0,0,bytes(range(12))))
                else:break
    finally:
        proc.terminate()
        try: proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        local.close()
        shared.close()

@contextmanager
def host(directory):
    for attempt in range(30):
        a,b=socket.socket(),socket.socket()
        a.bind(("127.0.0.1",0))
        port=a.getsockname()[1]
        try:
            b.bind(("127.0.0.1",port+1))
            break
        except OSError:
            a.close()
            b.close()
    else: raise OSError("No adjacent testing ports")
    a.listen(15)
    b.listen(15)
    fds=(a.fileno(),b.fileno())
    proc=subprocess.Popen(["unshare","-Urn",sys.executable,__file__,str(directory),*map(str,fds),
                            str(os.stat("/proc/self/ns/net").st_ino)],pass_fds=fds,stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
    a.close()
    b.close()
    try:
        if not select.select([proc.stdout],[],[],8)[0] or proc.stdout.readline().strip()!="READY":
            raise RuntimeError("Cannot launch isolated vcan receiver")
        yield port, proc.stdin
    finally:
        try: proc.stdin.close()
        except BrokenPipeError: pass
        try: proc.wait(8)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        proc.stdout.close()

if __name__=="__main__":
    isolated_receiver(Path(sys.argv[1]),*map(int,sys.argv[2:]))
