"""Drive only the disposable Schedule API-30 emulator and its debug WebView."""
import base64
import hashlib
import json
import os
import re
import socket
import struct
import subprocess
import time
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import urlopen
from xml.etree import ElementTree

PACKAGE = "org.jste.schedule"

def until(fn, message, seconds=12):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        result = fn()
        if result:
            return result
        time.sleep(.15)
    raise AssertionError(message)

class Emulator:
    def __init__(self, port, serial):
        if not re.fullmatch(r"emulator-[0-9]+", serial):
            raise ValueError("This destructive QA driver only runs in its own synthetic emulator")
        self.cmd = ["adb", "-P", str(port), "-s", serial]
        if self.adb("emu", "avd", "name").splitlines()[0] != "schedule-api30":
            raise ValueError("Expected disposable schedule-api30 AVD")

    def adb(self, *args, binary=False):
        return subprocess.check_output([*self.cmd, *map(str,args)], text=not binary, timeout=20)

    def reset(self):
        assert "Success" in self.adb("shell", "pm", "clear", PACKAGE)

    def launch(self):
        self.adb("shell", "am", "start", "-W", "-n", PACKAGE + "/.GarageActivity")
        pid = until(lambda: self.adb("shell", "pidof", PACKAGE).strip(), "No application process")
        target = "localabstract:webview_devtools_remote_" + pid
        port = self.adb("forward", "tcp:0", target).strip()
        def connect():
            try:
                with urlopen("http://127.0.0.1:" + port + "/json/list", timeout=1) as f:
                    return next((p["webSocketDebuggerUrl"] for p in json.load(f)
                                 if p["url"].startswith("https://schedule.local/")), "")
            except OSError:
                return ""
        self.dev_port = port
        web = WebView(until(connect, "Missing Schedule debug WebView"))
        try:
            web.wait("document.getElementById('tabs') && document.getElementById('tabs').children.length")
        except AssertionError:
            web.close()
            raise
        return web

    def stop(self, web):
        web.close()
        self.adb("forward", "--remove", "tcp:" + self.dev_port)
        self.adb("shell", "am", "force-stop", PACKAGE)

    def capture(self, filename):
        Path(filename).write_bytes(self.adb("exec-out", "screencap", "-p", binary=True))

    def tree(self):
        self.adb("shell","uiautomator","dump","/data/local/tmp/schedule-ui.xml")
        return ElementTree.fromstring(self.adb("exec-out","cat","/data/local/tmp/schedule-ui.xml",binary=True))

    def document_button(self, match):
        """Tap the OS DocumentsUI on this isolated emulator, with no private files present."""
        def find():
            try:
                for node in self.tree().iter("node"):
                    a = node.attrib
                    if a.get("package") in ("com.google.android.documentsui","com.android.documentsui") and match(a):
                        x1, y1, x2, y2 = map(int,re.findall(r"\d+",a["bounds"]))
                        return (x1 + x2) // 2, (y1 + y2) // 2
            except (OSError, ElementTree.ParseError, subprocess.CalledProcessError):
                pass
        point = until(find, "Expected native document picker item", 18)
        self.adb("shell","input","tap",*point)

    def choose_file(self,name):
        # The stock API-30 DocumentsUI exposes item activation through its D-pad.
        # For a repeatable target, normalize the file list and inspect keyboard focus.
        tree=self.tree()
        if any(n.get("content-desc")=="List view" for n in tree.iter("node")):
            self.document_button(lambda a:a.get("content-desc")=="List view")
        self.adb("shell","input","keyevent","KEYCODE_DPAD_DOWN")
        for unused in range(18):
            tree=self.tree()
            active=next((n for n in tree.iter("node") if n.get("focused")=="true"),None)
            if active is not None and any(n.get("text")==name for n in active.iter("node")):
                self.adb("shell","input","keyevent","KEYCODE_ENTER")
                return
            self.adb("shell","input","keyevent","KEYCODE_DPAD_DOWN")
        raise AssertionError("Fixture absent from DocumentsUI list: "+name)

class WebView:
    def __init__(self, url):
        u = urlsplit(url)
        if u.hostname not in ("127.0.0.1", "localhost"):
            raise ValueError("DevTools must be forwarded on loopback")
        self.socket = socket.create_connection((u.hostname,u.port), timeout=18)
        self.reader = self.socket.makefile("rb")
        key = base64.b64encode(os.urandom(16)).decode()
        expected = base64.b64encode(hashlib.sha1((key+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        request = f"GET {u.path} HTTP/1.1\r\nHost: {u.netloc}\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        self.socket.sendall(request.encode())
        assert b" 101 " in self.reader.readline()
        headers = {}
        while (line := self.reader.readline().strip()):
            name,value=line.split(b":",1)
            headers[name.lower()] = value.strip()
        assert headers[b"sec-websocket-accept"] == expected
        self.seq = 0

    def close(self):
        self.reader.close()
        self.socket.close()

    def send(self,payload,opcode=1):
        count = len(payload)
        start = bytes((0x80|opcode, 0x80 | (count if count<126 else 126 if count<=65535 else 127)))
        extra = b"" if count<126 else struct.pack(">H" if count<=65535 else ">Q",count)
        mask = os.urandom(4)
        self.socket.sendall(start+extra+mask+bytes(b^mask[i%4] for i,b in enumerate(payload)))

    def recv(self):
        result = bytearray()
        while True:
            header=self.reader.read(2)
            if len(header)!=2: raise OSError("Debug WebView disconnected")
            opcode=header[0]&15
            count=header[1]&127
            if header[1]&128: raise ValueError("Unexpected masked server frame")
            if count in (126,127):
                n=2 if count==126 else 8
                count=int.from_bytes(self.reader.read(n),"big")
            if count>20*1024*1024: raise ValueError("Oversized DevTools packet")
            chunk=self.reader.read(count)
            if opcode==8: raise OSError("Debug WebView closed")
            if opcode==9:
                self.send(chunk,10)
                continue
            if opcode==10: continue
            result.extend(chunk)
            if header[0]&128: return json.loads(result)

    def js(self, code):
        self.seq+=1
        args={"expression":"(async()=>{"+code+"})()","awaitPromise":True,"returnByValue":True,"userGesture":True}
        self.send(json.dumps({"id":self.seq,"method":"Runtime.evaluate","params":args}).encode())
        while True:
            reply=self.recv()
            if reply.get("id")==self.seq: break
        if reply.get("error"): raise RuntimeError(reply["error"]["message"])
        response=reply["result"]
        if "exceptionDetails" in response:
            info=response["exceptionDetails"]
            raise RuntimeError(str(info.get("exception",{}).get("description") or info["text"]).split("\n")[0])
        return response["result"].get("value")

    def wait(self, expression, seconds=15):
        def diagnostic():
            try: return self.js("return [document.title,document.querySelector('#formError')?.textContent,document.querySelector('#garageStatus')?.textContent,document.querySelector('#notice')?.textContent].join(' / ')")
            except OSError: return "WebView unavailable"
        try: until(lambda:self.js("return !!("+expression+")"),"WebView condition",seconds)
        except AssertionError:
            raise AssertionError(expression+" | "+diagnostic()) from None

    def click(self,label,scope="document"):
        selector="Array.from("+scope+".querySelectorAll('button')).find(b=>b.textContent==="+json.dumps(label)+"&&!b.disabled)"
        script = "const button="+selector+";if(!button)return false;button.click();return true;"
        until(lambda:self.js(script), "Button unavailable: "+label)

    def tab(self, name): self.click(name,"document.getElementById('tabs')")

    def set_fields(self, fields):
        self.wait("document.getElementById('dialog').open")
        self.js("for(const [k,v] of Object.entries("+json.dumps(fields)+")){const el=document.querySelector('[name='+k+']');if(!el)throw Error('Missing form field '+k);el.value=v;el.dispatchEvent(new Event('change'));}")

    def form(self,fields):
        self.set_fields(fields)
        self.js("document.querySelector('#formButtons button[type=submit]').click()")
        self.wait("!document.getElementById('dialog').open")
