"""Evidence-branch only: exact portable binaries, tiled synthetic 1080p, CPU."""
from __future__ import annotations

import array
import ctypes as c
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess as sp
import time
import zipfile

repo = "sanskarIN/frametrellis"
artifact_id = 16881226340
artifact_hash = "ed200c2153abb4658cd07531c4954e07ed2cc4dda8f82a09dad8bc53738b4aba"
baseline_hash = "4248b1aca2c5ba1c9743d81926bfe91e27c614070644b92fb4ccc76dceb7e031"
root = Path("_perf_evidence").resolve()
root.mkdir(exist_ok=False)
stage = root / "stage"
stage.mkdir()
(root / "provenance.json").write_text(json.dumps(dict(artifact_id=artifact_id, expected_artifact_sha256=artifact_hash, expected_baseline_sha256=baseline_hash),indent=2),encoding="utf-8")

def checked(args, **kwargs):
    return sp.run(list(map(str,args)), check=True, timeout=300, **kwargs)

def hashfile(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def assert_hash(path, expected):
    digest = hashfile(path)
    if digest != expected:
        raise ValueError(f"{path.name}: sha256 mismatch: {digest}")
    return digest

def gx(args):
    return checked(["gh",*args],capture_output=True).stdout

candidate_meta = json.loads(gx(["api",f"repos/{repo}/actions/artifacts/{artifact_id}"]))
if (candidate_meta["workflow_run"]["head_sha"] != "e2a8f9c6a021408f01a89a3ac46995d2c62e59d3"
        or candidate_meta["digest"] != "sha256:" + artifact_hash):
    raise ValueError("Candidate artifact commit or digest mismatch")

original = stage / "FrameTrellis-1.6.1-windows-x64.zip"
checked(["gh","release","download","v1.6.1","--repo",repo,"--pattern",original.name,"--dir",stage])
assert_hash(original,baseline_hash)
jobzip = stage / "candidate-action.zip"
with jobzip.open("xb") as f:
    checked(["gh","api",f"repos/{repo}/actions/artifacts/{artifact_id}/zip"],stdout=f)
assert_hash(jobzip,artifact_hash)
candidate = stage / "FrameTrellis-1.6.2-windows-x64.zip"
with zipfile.ZipFile(jobzip) as z, z.open(candidate.name) as src, candidate.open("xb") as dest:
    shutil.copyfileobj(src,dest)
executables = {}
for version,path in [("1.6.1",original),("1.6.2",candidate)]:
    with zipfile.ZipFile(path) as z:
        z.extractall(stage / version)
    executables[version] = stage / version / path.stem / "frametrellis-render.exe"

env = dict(os.environ)
env.pop("GH_TOKEN",None)
sysroot = os.environ["SystemRoot"]
env["PATH"] = os.pathsep.join([sysroot,sysroot+r"\System32",sysroot+r"\System32\Wbem"])
for key in ("QT_PLUGIN_PATH","QML_IMPORT_PATH","QML2_IMPORT_PATH","MLT_REPOSITORY",
            "MLT_DATA","FRAMETRELLIS_MLT_REPOSITORY","QT_QPA_PLATFORM"):
    env.pop(key,None)
fixture = stage / "fixture"
checked([executables["1.6.2"],"--self-test",fixture],env=env)
source = fixture / "sample-1080p.mp4"
ffmpeg = shutil.which("ffmpeg")
ffprobe = shutil.which("ffprobe")
if not ffmpeg or not ffprobe:
    raise RuntimeError("Independent FFmpeg/FFprobe missing")
checked([ffmpeg,"-v","error","-f","lavfi","-i","testsrc2=size=1920x1080:rate=25",
         "-frames:v","50","-an","-pix_fmt","yuv420p","-c:v","libx264","-preset","ultrafast",
         "-threads","2","-crf","15",source])
project = fixture / "paired-1080p.ftproj"
doc = json.loads((fixture / "self-test.ftproj").read_text(encoding="utf-8"))
p = doc["project"]
p["settings"].update(width=1920,height=1080)
p.pop("subtitles",None)
video, tone, _ = p["media"]
p["media"] = [video,tone]
p["tracks"][1]["clips"] = []
video.update(name=source.name,path=source.as_posix(),relativePath=source.name)
video["info"].update(fileSize=source.stat().st_size, width=1920,height=1080,durationUs=2000000,
                     hasAudio=False,audioChannels=0,audioSampleRate=0,audioCodec="")
project.write_text(json.dumps(doc),encoding="utf-8")

class Counters(c.Structure):
    _fields_ = [("cb",c.c_ulong),("Faults",c.c_ulong)] + [
        (x,c.c_size_t) for x in ("PeakWS","WS","PeakPaged","Paged","PeakNonPaged","NonPaged",
                               "Pagefile","PeakPagefile")]

memory_query = c.WinDLL("psapi",use_last_error=True).GetProcessMemoryInfo
memory_query.argtypes = [c.c_void_p,c.POINTER(Counters),c.c_ulong]
memory_query.restype = c.c_bool

def media_report(path):
    probe = json.loads(checked([ffprobe,"-v","error","-count_frames","-show_entries",
        "stream=codec_type,width,height,avg_frame_rate,nb_read_frames","-of","json",path],
        capture_output=True).stdout)
    tracks = probe["streams"]
    v = next(s for s in tracks if s["codec_type"]=="video")
    if (v["width"],v["height"],v["avg_frame_rate"],v["nb_read_frames"]) != (1920,1080,"25/1","50"):
        raise ValueError(f"Wrong output dimensions/rate/decoded count: {v}")
    frames = checked([ffmpeg,"-v","error","-i",path,"-map","0:v:0","-f","framemd5","-"],
                     capture_output=True).stdout
    if len([l for l in frames.splitlines() if l and not l.startswith(b"#")])!=50:
        raise ValueError("Frame checksum count does not match FFprobe")
    pcm = checked([ffmpeg,"-v","error","-i",path,"-map","0:a:0","-ac","2","-ar","48000",
                   "-f","s16le","-"],capture_output=True).stdout
    samples = array.array("h",pcm)
    if not samples:
        raise ValueError("Decoded PCM is empty")
    rms = math.sqrt(sum(x*x for x in samples)/len(samples))
    if rms<=100:
        raise ValueError("Decoded audio is silent")
    return dict(width=v["width"],height=v["height"],fps=v["avg_frame_rate"],frames=50,
                frame_list_sha256=hashlib.sha256(frames).hexdigest(),
                pcm_sha256=hashlib.sha256(pcm).hexdigest(),pcm_stereo_sample_frames=len(samples)//2,
                pcm_rms=rms,mp4_bytes=path.stat().st_size)

def render(version,label):
    dest = stage / f"{label}-{version}.mp4"
    args = [executables[version],"--project",project,"--output",dest,
            "--width","1920","--fps","25","--preset","veryfast","--refuse-existing-output"]
    peak = None
    count = 0
    t = time.perf_counter()
    with (root/f"{label}-{version}.log").open("xb") as log, sp.Popen(
            list(map(str,args)),env=env,stdout=log,stderr=sp.STDOUT) as proc:
        while proc.poll() is None:
            state = Counters()
            state.cb = c.sizeof(state)
            if memory_query(int(proc._handle),c.byref(state),state.cb):
                peak = max(peak or 0,state.PeakWS)
                count += 1
            if time.perf_counter()-t>180:
                proc.kill()
                raise TimeoutError(label)
            time.sleep(.035)
        code = proc.returncode
    seconds = time.perf_counter()-t
    if code:
        raise RuntimeError(f"{label} {version} failed: exit {code}")
    event_log = (root / f"{label}-{version}.log").read_text(encoding="utf-8",errors="replace")
    starts = [json.loads(line[4:]) for line in event_log.splitlines() if line.startswith("@ft ") and '"event":"started"' in line]
    if len(starts)!=1 or starts[0].get("encoder")!="libx264":
        raise ValueError(f"Expected CPU libx264: {starts}")
    return dict(version=version,label=label,seconds=round(seconds,6),peak_working_set_bytes=peak,
                memory_samples=count,quality=media_report(dest))

rows = []
result = dict(candidate_sha="e2a8f9c6a021408f01a89a3ac46995d2c62e59d3",
              outer_artifact_sha256=artifact_hash,candidate_portable_sha256=hashfile(candidate),
              baseline_portable_sha256=baseline_hash,fixture_sha256=hashfile(source),
              verifier=checked([ffmpeg,"-version"],capture_output=True).stdout.decode(errors="replace").splitlines()[0],
              scope="CPU libx264, 1080p 25fps, 2s, two warmups then AB/BA/AB",rows=rows)
for label,order in [("warmup",("1.6.1","1.6.2")),("pair1",("1.6.1","1.6.2")),
                    ("pair2",("1.6.2","1.6.1")),("pair3",("1.6.1","1.6.2"))]:
    for v in order:
        rows.append(render(v,label))
        (root/"timings-and-media.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
    a,b=rows[-2:]
    if a["quality"]["frame_list_sha256"] != b["quality"]["frame_list_sha256"]:
        raise ValueError(f"{label}: decoded frame content mismatch")
for v in ("1.6.1","1.6.2"):
    times=[q["seconds"] for q in rows if q["version"]==v and q["label"]!="warmup"]
    result.setdefault("medians",{})[v]={"seconds":statistics.median(times),
        "frames_per_second":50/statistics.median(times)}
result["passed"]=True
(root/"timings-and-media.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
print(json.dumps(result,indent=2))
