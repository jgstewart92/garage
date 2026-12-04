#!/usr/bin/env python3
"""Serve Schedule's paired LAN listener over trusted local HTTPS using system TLS."""
import argparse
import os
from pathlib import Path
import select
import socket
import socketserver
import ssl
import subprocess
import tempfile

def prepare(folder, host):
    import ipaddress
    try:
        address=ipaddress.ip_address(host)
    except ValueError:
        raise SystemExit("Use the garage host's LAN IP address when preparing a certificate")
    if not address.is_private or address.is_loopback:
        raise SystemExit("Enter a private LAN address")
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    names=("local-ca.pem","local-ca.key","server.pem","server.key")
    if any((folder/n).exists() for n in names):
        raise SystemExit("Certificates already exist; choose a separate folder to prepare a new identity")
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        def openssl(*args):
            subprocess.run(["openssl",*args],cwd=tmp,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        openssl("req","-x509","-newkey","ec","-pkeyopt","ec_paramgen_curve:P-256","-nodes","-sha256","-days","1825","-subj","/CN=Schedule local garage CA","-addext","basicConstraints=critical,CA:TRUE,pathlen:0","-addext","keyUsage=critical,keyCertSign,cRLSign","-addext","subjectKeyIdentifier=hash","-keyout","local-ca.key","-out","local-ca.pem")
        openssl("req","-new","-newkey","ec","-pkeyopt","ec_paramgen_curve:P-256","-nodes","-subj","/CN=Schedule garage","-keyout","server.key","-out","request.pem")
        (Path(tmp)/"server.ext").write_text("basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid:always\nsubjectAltName=IP:"+str(address)+",IP:127.0.0.1,DNS:localhost\n")
        openssl("x509","-req","-in","request.pem","-CA","local-ca.pem","-CAkey","local-ca.key","-CAcreateserial","-sha256","-days","365","-extfile","server.ext","-out","server.pem")
        for name in names:
            os.chmod(Path(tmp)/name,0o600 if name.endswith(".key") else 0o644)
            (Path(tmp)/name).rename(folder/name)
    print("Trust this public certificate on each browser device:",folder/"local-ca.pem")
    subprocess.run(["openssl","x509","-in",str(folder/"local-ca.pem"),"-noout","-fingerprint","-sha256"],check=True)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--prepare",metavar="LAN_IP");p.add_argument("--certificates",type=Path,default=Path(os.environ.get("XDG_DATA_HOME",Path.home()/".local/share"))/"schedule"/"tls")
    p.add_argument("--listen",default="0.0.0.0");p.add_argument("--port",type=int,default=48741);p.add_argument("--backend-port",type=int,default=48740)
    a=p.parse_args();os.umask(0o077)
    if a.prepare:return prepare(a.certificates,a.prepare)
    context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);context.minimum_version=ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(a.certificates/"server.pem",a.certificates/"server.key")
    class Relay(socketserver.BaseRequestHandler):
        def handle(self):
            import ipaddress
            if not ipaddress.ip_address(self.client_address[0]).is_private:return
            try:
                self.request.settimeout(10)
                with context.wrap_socket(self.request,server_side=True) as client, socket.create_connection(("127.0.0.1",a.backend_port),timeout=5) as backend:
                    # Send only to the paired listener, including connections originating on this host.
                    while True:
                        ready=[client] if client.pending() else select.select([client,backend],[],[],30)[0]
                        if not ready:return
                        for source in ready:
                            buf=source.recv(65536)
                            if not buf:return
                            (backend if source is client else client).sendall(buf)
            except (OSError,ssl.SSLError):return
    class Server(socketserver.ThreadingTCPServer):
        allow_reuse_address=True;daemon_threads=True
    with Server((a.listen,a.port),Relay) as srv:
        print(f"Schedule HTTPS listening on port {a.port}, forwarding to paired port {a.backend_port}",flush=True)
        srv.serve_forever()
if __name__=="__main__":main()
