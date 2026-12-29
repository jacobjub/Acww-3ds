"""play.py <load> <save> <frames> <inputs|mash[:every]> [pictures]: play on from a save point, save again, and make build/play_<save>.png.
inputs are relative to the save point: "10:6:A,60:6:128/100". "mash:30" presses A every 30 frames."""
import os, sys, pickle, subprocess, time
from concurrent.futures import ThreadPoolExecutor
from PIL import Image
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here); b = os.path.join(root, "build")
load, save, n, inp = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]; pics = int(sys.argv[5]) if len(sys.argv) > 5 else 8
f0 = pickle.load(open(os.path.join(b, f"state_{load}.bin"), "rb"))[1]["frames"]
if inp.startswith("mash"):
    e = int((inp + ":45").split(":")[1]); inp = ",".join(f"{a}:5:A" for a in range(5, n - 8, e))
inp = ",".join(f"{f0 + int(x.split(':')[0])}:" + x.split(":", 1)[1] for x in inp.split(",") if x)
shots = [f0 + n * (i + 1) // pics - 2 for i in range(pics)]
env = dict(os.environ, LOAD=load, SAVE=f"{f0 + n}:{save}", INPUT=inp, DUMP=",".join(map(str, shots)), TAG=save + "_", NUDGE="0", SPEED="20")
t = time.time()
r = subprocess.run([sys.executable, "-I", os.path.join(here, "porttest.py"), os.path.join(root, "rom", "acww.nds"), str(f0 + n + 8), os.environ.get("LIMIT", "240")], env=env, capture_output=True, text=True)
open(os.path.join(b, f"play_{save}.txt"), "w").write(r.stdout + r.stderr)
for l in (r.stdout + r.stderr).splitlines():
    if any(k in l for k in ("save written", "save command", "saved", "frames, at", "Error", "!!", "stats:", "unknown", "left with")): print(l[:330])
def draw(x):
    d, o = os.path.join(b, f"dump_{save}_{x}.bin"), os.path.join(b, f"w_{save}_{x}.png")
    if not os.path.exists(d) or os.path.getmtime(d) < t: return None
    subprocess.run([sys.executable, "-I", os.path.join(here, "render.py"), d, o, "400", "240"], capture_output=True)
    return o
with ThreadPoolExecutor(6) as p: outs = list(p.map(draw, shots))
im = Image.new("RGB", (1616, (pics + 3) // 4 * 488), (90, 90, 90))
for i, o in enumerate(outs):
    if o: im.paste(Image.open(o), (i % 4 * 404, i // 4 * 488))
im.save(os.path.join(b, f"play_{save}.png")); print("frames", shots)
