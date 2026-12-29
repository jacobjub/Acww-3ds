"""uipic.py dump out.png [scale]: the port's own bottom screen from a dump."""
import pickle, sys, numpy as np
from PIL import Image
d = pickle.load(open(sys.argv[1], "rb")); k = int(sys.argv[3]) if len(sys.argv) > 3 else 3
if not d.get("ui"): sys.exit("panel not shown")
U = np.frombuffer(d["ui"], "<u4").reshape(240, 320); Image.fromarray(np.stack([U >> s & 255 for s in (24, 16, 8)], -1).astype(np.uint8)).resize((320 * k, 240 * k), 0).save(sys.argv[2])
