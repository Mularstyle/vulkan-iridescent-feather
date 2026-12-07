"""Assemble the presentation videos (about 72 s and 30 s, 1920x1080, 60 fps, no audio) with ffmpeg.

No screen capture: every frame comes from offscreen renderer recordings or from the evaluation figures.
Usage: .venv/Scripts/python.exe scripts/make_video.py [OUT_DIR]   (default results/video/d5)

Inputs (generated locally, not in the repository):
  results/video/{default_airy,default_multilayer,rockdove,starling,bronzewing}.mp4   turntable clips (viewer --record)
  OUT_DIR/airy_n4.mp4, OUT_DIR/airy_n50.mp4   single-film turntable at N = 4 and N = 50 (viewer --samples N --record)
  results/eval/gpu_n*_tonemapped.png, heatmap_n*.png   from scripts/eval.py
  docs/report/figures/*.png   angle strips, peak vs angle, RMSE-vs-time plots (copies of the results/ figures)
Outputs in OUT_DIR: video_75s.mp4, video_30s.mp4 (segments in seg/, drawtext strings in txt/).
Numbers on the cards are copied from results/eval/results.md, the species tables and results/lut; update them if
the evaluation is re-run. Requires ffmpeg on PATH and the Segoe UI fonts (Windows)."""
import os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
OUT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "results", "video", "d5"))
os.makedirs(OUT, exist_ok=True)
os.chdir(OUT)  # segments, lists and outputs are written relative to OUT
VID = os.path.join(ROOT, "results", "video")
FIG = os.path.join(ROOT, "docs", "report", "figures")
BS = chr(92)
FONT_B = "C" + BS + ":/Windows/Fonts/segoeuib.ttf"
FONT_R = "C" + BS + ":/Windows/Fonts/segoeui.ttf"
FPS = 60
ENC = ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "18", "-r", str(FPS), "-an"]
os.makedirs("txt", exist_ok=True)
os.makedirs("seg", exist_ok=True)
_n = [0]


def txt(s):
    _n[0] += 1
    p = f"txt/t{_n[0]}.txt"
    with open(p, "w", encoding="utf-8") as f:
        f.write(s)
    return p


def dt(s, size, y, bold=False, color="white", box=False, x="(w-text_w)/2", start=None):
    """One drawtext per line (drawtext's own line spacing is too loose with Segoe UI); line pitch 1.45 x size."""
    out = []
    for i, line in enumerate(s.split("\n")):
        f = (f"drawtext=fontfile='{FONT_B if bold else FONT_R}':textfile='{txt(line)}':fontsize={size}"
             f":fontcolor={color}:x={x}:y={int(y + i * size * 1.45)}:expansion=none")
        if box:
            f += ":box=1:boxcolor=black@0.6:boxborderw=12"
        if start is not None:
            f += f":enable='gte(t,{start})'"
        out.append(f)
    return ",".join(out)


HIDE_LABEL = "drawbox=x=0:y=ih*0.92:w=iw:h=ih*0.08:color=black:t=fill"  # covers the viewer's burned-in caption


def run(args):
    r = subprocess.run(["ffmpeg", "-v", "error", "-y"] + args)
    if r.returncode:
        sys.exit(f"ffmpeg failed: {args}")


def card(out, dur, filters):
    run(["-f", "lavfi", "-i", f"color=c=0x0b0b10:s=1920x1080:r={FPS}:d={dur}", "-vf", ",".join(filters)] + ENC
        + ["-t", str(dur), out])


def clip(out, src, ss, dur, filters):
    run(["-ss", str(ss), "-i", src, "-t", str(dur), "-vf",
         ",".join([HIDE_LABEL, "scale=1920:1080:flags=lanczos", "setsar=1"] + filters)] + ENC + [out])


def image(out, srcs, dur, filters, h=820, y=60, pad="white"):
    """One or two figures side by side, fitted into 1920 x h, on the dark background."""
    ins, fc = [], []
    for i, s in enumerate(srcs):
        ins += ["-loop", "1", "-t", str(dur), "-i", s]
    w = 1920 // len(srcs) - 40
    for i in range(len(srcs)):
        fc.append(f"[{i}:v]scale={w}:{h}:force_original_aspect_ratio=decrease,pad={w + 40}:{h}:(ow-iw)/2:(oh-ih)/2:color={pad}[i{i}]")
    stack = "".join(f"[i{i}]" for i in range(len(srcs)))
    fc.append(f"{stack}hstack=inputs={len(srcs)}[s]" if len(srcs) > 1 else "[i0]copy[s]")
    fc.append(f"color=c=0x0b0b10:s=1920x1080:r={FPS}:d={dur}[bg]")
    fc.append(f"[bg][s]overlay=0:{y}:shortest=1," + ",".join(filters) + "[o]")
    run(ins + ["-filter_complex", ";".join(fc), "-map", "[o]"] + ENC + ["-t", str(dur), out])


def side_by_side(out, srcs, labels, ss, dur, filters, tile_w):
    ins, fc = [], []
    for s in srcs:
        ins += ["-ss", str(ss), "-t", str(dur), "-i", s]
    th = tile_w * 9 // 16
    for i in range(len(srcs)):
        fc.append(f"[{i}:v]{HIDE_LABEL},scale={tile_w}:{th}:flags=lanczos,setsar=1[v{i}]")
    fc.append("".join(f"[v{i}]" for i in range(len(srcs))) + f"hstack=inputs={len(srcs)}[s]")
    y = (1080 - th) // 2
    fc.append(f"color=c=0x0b0b10:s=1920x1080:r={FPS}:d={dur}[bg]")
    lab = [dt(l, 40, y - 90, bold=True, x=f"{i * tile_w + (1920 - len(srcs) * tile_w) // 2}+({tile_w}-text_w)/2")
           for i, l in enumerate(labels)]
    fc.append(f"[bg][s]overlay=(W-w)/2:{y}:shortest=1," + ",".join(lab + filters) + "[o]")
    run(ins + ["-filter_complex", ";".join(fc), "-map", "[o]"] + ENC + ["-t", str(dur), out])


AIRY = os.path.join(VID, "default_airy.mp4")
N4, N50 = "airy_n4.mp4", "airy_n50.mp4"
TITLE = "How Few Wavelengths Does an\nIridescent Feather Need?"
SUB = "Spectral thin-film rendering in Vulkan on a laptop GPU"
REPO = "github.com/Mularstyle/vulkan-iridescent-feather"
WEB = "mularstyle.github.io/vulkan-iridescent-feather"
NUMS = "Within 5 % error (vs 401-wavelength reference):\nsingle film  N = 6   1.38 ms\nmultilayer   N = 8   6.00 ms\n1920 x 1080, RTX 3050 Laptop GPU"

# ---- 75 s version: short scenes (4-8 s), one idea each
EVAL = os.path.join(ROOT, "results", "eval")
ML = os.path.join(VID, "default_multilayer.mp4")
SPECIES = [os.path.join(VID, f) for f in ("rockdove.mp4", "starling.mp4", "bronzewing.mp4")]
SP_LAB = ["rock dove: N = 16", "starling: N = 6", "bronzewing: N = 8"]
A = []


def seg(name):
    A.append(name)
    return f"seg/{name}.mp4"


clip(seg("a01"), AIRY, 0, 5, ["eq=brightness=-0.25", dt(TITLE, 84, 330, bold=True), dt(SUB, 44, 600),
                              dt("Dachatorn Chitnatham  -  2110479 Computer Graphics", 34, 900, color="0xbbbbbb")])
clip(seg("a02"), AIRY, 5, 6, [dt("Thin-film interference: the colour changes with viewing angle.\n"
                                 "RGB cannot represent it, so the renderer sums N wavelengths per pixel.", 40, 60, box=True)])
clip(seg("a03"), ML, 2, 5, [dt("Second material: a melanin-keratin multilayer (3 pairs).\n"
                               "Sharper spectrum, more saturated colour.", 40, 60, box=True)])
image(seg("a04"), [os.path.join(FIG, "angle_strips.png")], 5,
      [dt("Dense model: every structure shifts towards blue as the view tilts", 40, 950)], h=860, y=40)
image(seg("a05"), [os.path.join(FIG, "peak_vs_angle.png")], 5,
      [dt("Reflectance peak vs angle follows the thin-film / Bragg prediction", 40, 950)], h=860, y=40)
card(seg("a06"), 8, [dt("Method", 64, 140, bold=True),
                     dt("GPU   one Vulkan fragment pass, N = 4 ... 50 wavelengths, timestamp queries\n"
                        "CPU   dense reference: 401 wavelengths, double precision\n"
                        "Error relative RMSE in linear RGB, before tone mapping (target 5 %)\n"
                        "      + FLIP for perceived difference\n"
                        "Check GPU and CPU agree to 0.0015 % at equal N", 42, 330, x="260"),
                     dt("Question: what is the smallest N that stays within 5 %?", 44, 860, bold=True, color="0xffd27a")])
def sweep(segf, prefix, step):
    """N sweep: render | error heatmap (shared colour scale), `step` seconds per N."""
    for n, e in ((4, "17.6 %"), (6, "4.8 %"), (8, "3.0 %"), (16, "0.31 %")):
        ok = "within 5 %" if n > 4 else "fails 5 %"
        image(segf(f"{prefix}_{n}"), [os.path.join(EVAL, f"gpu_n{n}_tonemapped.png"), os.path.join(EVAL, f"heatmap_n{n}.png")], step,
              [dt(f"N = {n}    relative RMSE {e}    ({ok})", 48, 120, bold=True, color="0xffd27a" if n > 4 else "0xff8080"),
               dt("render (left)  |  error vs 401-wavelength reference, same scale (right)", 36, 900, color="0xbbbbbb")],
              h=600, y=240, pad="0x0b0b10")


sweep(seg, "a07", 1.5)
side_by_side(seg("a08"), [N4, N50], ["N = 4   (17.6 % error)", "N = 50   (0.0065 %)"], 0, 7,
             [dt("Too few wavelengths do not add noise: they shift the hue (N = 4 turns magenta-green).", 38, 900)], 950)
image(seg("a09"), [os.path.join(FIG, "airy_rmse_vs_time.png"), os.path.join(FIG, "ml_rmse_vs_time.png")], 5,
      [dt("single film", 40, 700, bold=True, x="(960-text_w)/2"), dt("multilayer", 40, 700, bold=True, x="960+(960-text_w)/2"), dt(NUMS, 36, 790, box=True)], h=640, y=40)
side_by_side(seg("a10"), SPECIES, SP_LAB, 0, 6,
             [dt("The answer depends on the nanostructure (literature structures, Yu et al. 2024)", 38, 860)], 640)
card(seg("a11"), 5, [dt("Offline test: precomputed table (LUT)", 60, 200, bold=True),
                     dt("Fixed light + fixed material: colour = table(angle, thickness)\n"
                        "rock dove   N = 8: 11.0 %    LUT 32 x 8 (2 KB): 0.79 %\n"
                        "single film N = 8: 1.20 %    LUT 32 x 8 (2 KB): 0.29 %\n"
                        "More accurate here (GPU time not measured) - but not spectral:\n"
                        "a new light or material needs a new table.", 40, 400)])
card(seg("a12"), 5, [dt("Limitations", 64, 220, bold=True),
                     dt("Numerical convergence within the model only - not validated against real feathers.\n"
                        "Times measured on one GPU (RTX 3050 Laptop); sample counts do not depend on the GPU.\n"
                        "Procedural feather, illuminant E, no mesh or texture.", 40, 420)])
card(seg("a13"), 4, [dt("Code and report", 56, 330, bold=True), dt(REPO, 46, 470),
                     dt("Interactive viewer", 56, 620, bold=True), dt(WEB, 46, 760)])

with open("list75.txt", "w") as f:
    f.writelines(f"file 'seg/{a}.mp4'\n" for a in A)
run(["-f", "concat", "-safe", "0", "-i", "list75.txt", "-c", "copy", "-movflags", "+faststart", "video_75s.mp4"])

# ---- 30 s version
B = []


def segb(name):
    B.append(name)
    return f"seg/{name}.mp4"


clip(segb("b1"), AIRY, 0, 2.5, ["eq=brightness=-0.25", dt(TITLE, 84, 380, bold=True)])
clip(segb("b2"), AIRY, 3, 3.5, [dt("Thin-film colour changes with angle. A spectral renderer pays per wavelength.", 40, 60, box=True)])
card(segb("b3"), 4, [dt("How many wavelengths N are enough?", 56, 200, bold=True, color="0xffd27a"),
                     dt("GPU (Vulkan): sum N = 4 ... 50 wavelengths per pixel, timed with GPU queries\n"
                        "CPU: dense reference, 401 wavelengths\n"
                        "Score: relative RMSE in linear RGB, target 5 %", 42, 420)])
sweep(segb, "b4", 1.0)
side_by_side(segb("b5"), [N4, N50], ["N = 4   (17.6 % error)", "N = 50   (0.0065 %)"], 0, 4,
             [dt("Too few wavelengths shift the hue.", 40, 900)], 950)
image(segb("b6"), [os.path.join(FIG, "airy_rmse_vs_time.png"), os.path.join(FIG, "ml_rmse_vs_time.png")], 4,
      [dt("single film", 40, 720, bold=True, x="(960-text_w)/2"), dt("multilayer", 40, 720, bold=True, x="960+(960-text_w)/2"), dt("Within 5 %:  single film N = 6 (1.38 ms)   |   multilayer N = 8 (6.00 ms)   -   RTX 3050 Laptop, 1080p", 38, 830,
          bold=True, box=True)], h=640, y=60)
side_by_side(segb("b7"), SPECIES, SP_LAB, 0, 4,
             [dt("The answer depends on the feather's nanostructure.", 38, 860)], 640)
card(segb("b8"), 4, [dt(REPO, 46, 420), dt(WEB, 46, 560)])
with open("list30.txt", "w") as f:
    f.writelines(f"file 'seg/{b}.mp4'\n" for b in B)
run(["-f", "concat", "-safe", "0", "-i", "list30.txt", "-c", "copy", "-movflags", "+faststart", "video_30s.mp4"])
print("done")
