"""COITUBE bridge. LAN-only; public non-age-restricted authorized media only."""
import argparse, concurrent.futures, hashlib, hmac, html, http.server, ipaddress
import json, os, re, secrets, shutil, socket, subprocess, sys, tempfile, threading, time
from pathlib import Path
from urllib.parse import urlparse, parse_qs

BASE = Path(sys.executable if getattr(sys,"frozen",False) else __file__).resolve().parent
W,H,FPS,RATE = 128,96,10,16000
FRAME = W*H*2
GROUP = FRAME*FPS+RATE*2
MAX_SEC=600
MAX_FILE=100*1024*1024
ID=re.compile(r"^[A-Za-z0-9_-]{1,39}$")
EXT={".mp4",".webm",".mkv",".mov",".avi",".m4v"}
def binary(name):
    for p in (BASE/(name+".exe"), BASE/name):
        if p.is_file(): return str(p)
    found=shutil.which(name)
    if found: return found
    raise RuntimeError("Missing "+name)
def run(args, timeout=120):
    p=subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
    if p.returncode:
        err=p.stderr.decode("utf-8","replace").strip().splitlines()
        raise RuntimeError((err[-1] if err else "Tool failed")[:400])
    return p.stdout
def yt(args, timeout=45):
    # No account cookies, credential collection, region/age overrides or restricted-content access.
    return run([binary("yt-dlp"),"--ignore-config","--no-warnings","--age-limit","17",
                "--js-runtimes","deno:"+binary("deno"),"--socket-timeout","15",*args], timeout)
def title(s):
    return " ".join(html.unescape(str(s)).split()).encode("ascii","replace").decode()[:92]
def convert(src,dest):
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        tmp=Path(tmp); v=tmp/"video.raw"; a=tmp/"audio.raw"
        ff=[binary("ffmpeg"),"-hide_banner","-loglevel","error","-nostdin","-y","-i",str(src),"-t",str(MAX_SEC)]
        run(ff+["-map","0:v:0","-an","-vf",
                "fps=10,scale=128:96:force_original_aspect_ratio=decrease,pad=128:96:(ow-iw)/2:(oh-ih)/2,setsar=1",
                "-pix_fmt","rgb555le","-f","rawvideo",str(v)],180)
        try:
            run(ff+["-map","0:a:0","-vn","-ac","1","-ar",str(RATE),"-f","s16le",str(a)],180)
        except RuntimeError as e:
            if "matches no streams" not in str(e) and "does not contain any stream" not in str(e): raise
            a.write_bytes(b"")
        frames=v.stat().st_size//FRAME
        if not frames: raise RuntimeError("Empty video")
        partial=dest.with_suffix(".part")
        try:
            with v.open("rb") as vf,a.open("rb") as af,partial.open("wb") as out:
                out.write(b"COIV001\n")
                last=b"\0"*FRAME
                for _ in range((frames+FPS-1)//FPS):
                    pcm=af.read(RATE*2)
                    out.write(pcm.ljust(RATE*2,b"\0"))
                    for _ in range(FPS):
                        b=vf.read(FRAME)
                        if len(b)==FRAME:last=b
                        out.write(last)
            partial.replace(dest)
        finally:
            partial.unlink(missing_ok=True)
class Bridge:
    def __init__(self,media,root,token):
        self.media=media;self.root=root;self.token=token
        self.items={};self.jobs={};self.lock=threading.Lock()
        self.pool=concurrent.futures.ThreadPoolExecutor(max_workers=1)
    def search(self,mode,q):
        rows=[]
        if mode=="local":
            for p in sorted(self.media.iterdir()):
                if p.is_file() and p.suffix.lower() in EXT|{".cov"} and q.casefold() in p.stem.casefold():
                    i=hashlib.sha256(p.name.encode()).hexdigest()[:24]
                    rows.append(("L",i,title(p.stem),p))
        elif mode=="youtube":
            if not q.strip():return b""
            j=json.loads(yt(["--flat-playlist","--dump-single-json","--skip-download","--","ytsearch10:"+q]))
            for e in j.get("entries",[]):
                if not e:continue
                i=e.get("id","")
                if not re.fullmatch(r"[A-Za-z0-9_-]{11}",i):continue
                if e.get("age_limit",0) and e["age_limit"]>17:continue
                if e.get("is_live") or e.get("live_status") in ("is_live","is_upcoming"):continue
                rows.append(("Y",i,title(e.get("title","Untitled")),None))
        else: raise ValueError("Invalid source")
        rows=rows[:10]
        with self.lock:
            for k,i,t,p in rows:self.items[("youtube" if k=="Y" else "local",i)]=p
        return "".join(f"{k}\t{i}\t{t}\n" for k,i,t,p in rows).encode("ascii")
    def start(self,k):
        with self.lock:
            if k not in self.items:return "E Unknown video; search again"
            if k in self.jobs:return self.jobs[k][0]
            if any(j[0].startswith("P") for j in self.jobs.values()):return "E Another video is preparing"
            # Limit temporary storage. Files are immutable while the handler streams them.
            if len(self.jobs)>=5:return "E Restart bridge to clear cache"
            self.jobs[k]=("P Preparing",None)
            self.pool.submit(self.prepare,k,self.items[k])
        return "P Preparing"
    def set(self,k,status,path=None):
        with self.lock:self.jobs[k]=(status,path)
    def prepare(self,k,src):
        mode,i=k
        folder=self.root/(mode+"_"+i);folder.mkdir(exist_ok=True)
        dest=folder/"video.cov"
        try:
            if mode=="youtube":
                url="https://www.youtube.com/watch?v="+i
                self.set(k,"P Checking video")
                info=json.loads(yt(["--no-playlist","--dump-single-json","--skip-download","--",url],60))
                if info.get("age_limit") is None or info["age_limit"]>17:raise RuntimeError("Age-restricted or unverified")
                if info.get("is_live") or info.get("live_status") in ("is_live","is_upcoming","post_live"):raise RuntimeError("Live not supported")
                d=info.get("duration")
                if not isinstance(d,(int,float)) or not 0<d<=MAX_SEC:raise RuntimeError("Video must be 10 minutes or less")
                if info.get("availability") not in (None,"public","unlisted"):raise RuntimeError("Restricted video")
                self.set(k,"P Downloading authorized media")
                yt(["--no-playlist","--match-filter","age_limit <= 17 & duration <= 600 & !is_live",
                    "--max-filesize","100M","-f","best[height<=360][vcodec!=none][acodec!=none]/best[height<=480][vcodec!=none][acodec!=none]",
                    "-o",str(folder/"input.%(ext)s"),"--",url],240)
                candidates=[p for p in folder.glob("input.*") if p.suffix in EXT]
                if len(candidates)!=1 or candidates[0].stat().st_size>MAX_FILE:raise RuntimeError("No compatible video stream")
                src=candidates[0]
            if src.suffix.lower()==".cov":
                with src.open("rb") as fh:
                    if fh.read(8)!=b"COIV001\n":raise RuntimeError("Invalid COV")
                n=src.stat().st_size
                if n<=8 or (n-8)%GROUP or n>8+MAX_SEC*GROUP:raise RuntimeError("Invalid COV size")
                shutil.copyfile(src,dest)
            else:
                self.set(k,"P Converting for Nintendo DS")
                convert(src,dest)
            if mode=="youtube":src.unlink(missing_ok=True)
            self.set(k,"R Ready",dest)
        except Exception as e:
            print("Video error:",e,flush=True)
            self.set(k,"E "+title(str(e))[:90])
    def state(self,k):
        with self.lock:return self.jobs.get(k,("E Unknown video",None))
def handler(bridge):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version="HTTP/1.0"
        def reply(self,status,data):
            self.send_response(status);self.send_header("Content-Type","text/plain")
            self.send_header("Content-Length",str(len(data)));self.end_headers();self.wfile.write(data)
        def do_GET(self):
            if not hmac.compare_digest(self.headers.get("X-Coitube-Token",""),bridge.token):
                self.reply(403,b"Forbidden");return
            p=urlparse(self.path);parts=p.path.strip("/").split("/")
            try:
                if p.path=="/search":
                    q=parse_qs(p.query);s=q.get("q",[""])[0][:48];mode=q.get("mode",["local"])[0]
                    self.reply(200,bridge.search(mode,s));return
                if len(parts)==3 and parts[1] in ("local","youtube") and ID.fullmatch(parts[2]):
                    k=tuple(parts[1:])
                    if parts[0]=="prepare":
                        self.reply(200,bridge.start(k).encode("ascii"));return
                    state,path=bridge.state(k)
                    if parts[0]=="status":
                        self.reply(200,state.encode("ascii"));return
                    if parts[0]=="video" and state.startswith("R") and path:
                        self.send_response(200);self.send_header("Content-Type","application/octet-stream")
                        self.send_header("Content-Length",str(path.stat().st_size));self.end_headers()
                        with path.open("rb") as fh:shutil.copyfileobj(fh,self.wfile,65536)
                        return
                self.reply(404,b"Not found")
            except (BrokenPipeError,ConnectionResetError):pass
            except Exception as e:
                print("Request error:",e,flush=True)
                self.reply(503,b"Service unavailable")
    return Handler
def local_ip():
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
        s.connect(("192.0.2.1",9));return s.getsockname()[0]
def demo(path):
    if path.exists():return
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        src=Path(tmp)/"demo.mp4"
        run([binary("ffmpeg"),"-hide_banner","-loglevel","error","-y","-f","lavfi","-i","testsrc2=size=128x96:rate=10","-f","lavfi","-i","sine=frequency=440:sample_rate=16000","-t","3","-c:v","mpeg4","-c:a","aac",str(src)],30)
        convert(src,path)
def selftest():
    from urllib.request import Request,urlopen
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);media=p/"media";media.mkdir();root=p/"cache";root.mkdir();demo(media/"demo.cov")
        b=Bridge(media,root,"test-token")
        with http.server.ThreadingHTTPServer(("127.0.0.1",0),handler(b)) as s:
            thread=threading.Thread(target=s.serve_forever,daemon=True);thread.start()
            base="http://127.0.0.1:"+str(s.server_port)
            def get(path):return urlopen(Request(base+path,headers={"X-Coitube-Token":"test-token"}),timeout=10).read()
            row=get("/search?mode=local&q=demo").decode().split("\t");assert row[0]=="L"
            key="/local/"+row[1];assert get("/prepare"+key).startswith(b"P")
            for _ in range(100):
                r=get("/status"+key)
                if r.startswith(b"R"):break
                assert not r.startswith(b"E"),r
                time.sleep(.05)
            data=get("/video"+key);assert data[:8]==b"COIV001\n" and len(data)==8+3*GROUP
            s.shutdown();thread.join();b.pool.shutdown()
    print("PASS: generated video, audio, local search, prepare, status, HTTP transfer")
def main():
    a=argparse.ArgumentParser();a.add_argument("--selftest",action="store_true");a.add_argument("--bind");a.add_argument("--port",type=int,default=8765);args=a.parse_args()
    if args.selftest:selftest();return
    ip=args.bind or local_ip()
    if not ipaddress.ip_address(ip).is_private:raise SystemExit("Use a private LAN IPv4 address")
    media=BASE/"videos";media.mkdir(exist_ok=True)
    sd=BASE/"COPY_TO_SD"/"coitube";sd.mkdir(parents=True,exist_ok=True)
    token=secrets.token_hex(16)
    (sd/"server.txt").write_text(f"{ip} {args.port} {token}\n",encoding="ascii")
    demo(sd/"demo.cov")
    print("COITUBE bridge | "+ip+":"+str(args.port),flush=True)
    print("Copy COPY_TO_SD/coitube to your SD card root. Keep this window open.",flush=True)
    print("Use only videos you are authorized to download and convert. No restricted or live videos.",flush=True)
    with tempfile.TemporaryDirectory(prefix="coitube-") as tmp:
        b=Bridge(media,Path(tmp),token)
        with http.server.ThreadingHTTPServer((ip,args.port),handler(b)) as s:
            try:s.serve_forever()
            except KeyboardInterrupt:pass
            finally:b.pool.shutdown()
if __name__=="__main__":
    try:main()
    except Exception as e:
        print("COITUBE error:",e,file=sys.stderr,flush=True);sys.exit(1)
