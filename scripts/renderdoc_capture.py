"""One-frame RenderDoc capture of the viewer, then replay and a text summary.

Run inside RenderDoc's UI process (it provides the `renderdoc` Python module):
    (from the repository root) & "C:\Program Files\RenderDoc\qrenderdoc.exe" --python scripts\renderdoc_capture.py
Writes results/renderdoc/: feather_frame<N>.rdc, captured_frame.png (the render target), summary.txt (action list,
pipeline state at the fullscreen draw). Tested with RenderDoc 1.46. Replay GPU durations include RenderDoc overhead;
use the viewer's timestamp queries for performance numbers.
"""
import os, sys, time, traceback
import renderdoc as rd

try:
    ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repository root (scripts/..)
except NameError:  # qrenderdoc runs the file without __file__: start it from the repository root
    ROOT = os.getcwd()
OUT = os.path.join(ROOT, "results", "renderdoc")
os.makedirs(OUT, exist_ok=True)
log = open(os.path.join(OUT, "summary.txt"), "w")
def p(*a):
    print(*a); log.write(" ".join(str(x) for x in a) + "\n"); log.flush()

try:
    exe = os.path.join(ROOT, "build", "release", "feather-viewer.exe")
    args = "--species bronzewing --samples 16 --frames 400 --turntable --no-validation"
    opts = rd.CaptureOptions()
    opts.captureCallstacks = False
    res = rd.ExecuteAndInject(exe, ROOT, args, [], os.path.join(OUT, "feather"), opts, False)
    p("inject:", res.result, "ident", res.ident)
    tc = rd.CreateTargetControl("", res.ident, "feather-capture", True)
    if tc is None:
        raise RuntimeError("no target control")
    p("target:", tc.GetTarget(), "api:", tc.GetAPI())
    t0 = time.time(); triggered = False; path = None
    while time.time() - t0 < 30:
        msg = tc.ReceiveMessage(None)
        if not triggered and time.time() - t0 > 2.0:
            tc.TriggerCapture(1); triggered = True; p("triggered capture")
        if msg.type == rd.TargetControlMessageType.NewCapture:
            path = msg.newCapture.path; p("new capture:", path, "frame", msg.newCapture.frameNumber); break
        if msg.type == rd.TargetControlMessageType.Disconnected:
            p("disconnected"); break
        time.sleep(0.05)
    tc.Shutdown()
    if not path:
        raise RuntimeError("no capture produced")

    cap = rd.OpenCaptureFile()
    st = cap.OpenFile(path, "", None)
    if st != rd.ResultCode.Succeeded:
        raise RuntimeError("open file failed: %s" % st)
    st, ctrl = cap.OpenCapture(rd.ReplayOptions(), None)
    if st != rd.ResultCode.Succeeded:
        raise RuntimeError("open capture failed: %s" % st)
    sf = ctrl.GetStructuredFile()

    def walk(actions, depth=0):
        for a in actions:
            p("  " * depth + "#%d %s" % (a.eventId, a.GetName(sf)))
            walk(a.children, depth + 1)
    p("== action list")
    walk(ctrl.GetRootActions())

    # Pipeline state at the fullscreen draw
    draws = []
    def collect(actions):
        for a in actions:
            if a.flags & rd.ActionFlags.Drawcall: draws.append(a)
            collect(a.children)
    collect(ctrl.GetRootActions())
    if draws:
        d = draws[-1]
        ctrl.SetFrameEvent(d.eventId, True)
        ps = ctrl.GetPipelineState()
        p("== draw event", d.eventId, d.GetName(sf), "vertices", d.numIndices)
        for stage in (rd.ShaderStage.Vertex, rd.ShaderStage.Pixel):
            refl = ps.GetShaderReflection(stage)
            if refl:
                p("stage", stage, "entry", refl.entryPoint, "push constant blocks", len(refl.constantBlocks),
                  "read-only resources", len(refl.readOnlyResources))
        vp = ps.GetViewport(0)
        p("viewport", vp.width, "x", vp.height)
        outs = ps.GetOutputTargets()
        if outs:
            texid = outs[0].resource
            for t in ctrl.GetTextures():
                if t.resourceId == texid:
                    p("render target", t.width, "x", t.height, "format", t.format.Name())
            save = rd.TextureSave()
            save.resourceId = texid
            save.destType = rd.FileType.PNG
            ctrl.SaveTexture(save, os.path.join(OUT, "captured_frame.png"))
            p("saved captured_frame.png")
    # GPU duration counter per event, if supported
    counters = ctrl.EnumerateCounters()
    if rd.GPUCounter.EventGPUDuration in counters:
        for r in ctrl.FetchCounters([rd.GPUCounter.EventGPUDuration]):
            p("event", r.eventId, "GPU duration ms", round(r.value.d * 1000.0, 3))
    ctrl.Shutdown(); cap.Shutdown()
    p("capture file:", path)
except Exception:
    p(traceback.format_exc())
finally:
    log.close()
    os._exit(0)
