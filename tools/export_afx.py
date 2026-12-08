"""Экспорт AFx-Rep (st-ito, Apache-2.0) в ONNX для Guitar Match.
python tools/export_afx.py <st-ito dir> <afx-rep.ckpt|-> <config.yaml|-> <out.onnx>
'-' вместо весов — случайные веса (проверка экспорта)."""
import sys, time, yaml, torch, numpy as np

stito, ckpt, cfg, out = sys.argv[1:5]
sys.path.insert(0, stito)
from st_ito.models.panns import Cnn14

if cfg != "-":
    conf = yaml.safe_load(open(cfg))["model"]["init_args"]["encoder"]["init_args"]
else:
    conf = dict(embed_dim=512, sample_rate=48000, window_size=2048, hop_size=1024, mel_bins=128,
                fmin=20, fmax=20000, use_batchnorm=True, input_norm="minmax")
print("encoder config:", conf)
model = Cnn14(**conf)
if ckpt != "-":
    sd = torch.load(ckpt, map_location="cpu", weights_only=False)["state_dict"]
    sd = {k.replace("encoder.", "", 1): v for k, v in sd.items() if k.startswith("encoder")}
    model.load_state_dict(sd)
model.eval()

class Wrap(torch.nn.Module):
    """вход: моно 48 кГц [1, 1, T]; выход: эмбеддинг mid [1, 512], нормирован L2"""
    def __init__(self, m):
        super().__init__(); self.m = m
    def forward(self, x):
        x = x / x.abs().max().clamp(min=1e-8)
        mid, _ = self.m(x)
        return torch.nn.functional.normalize(mid, p=2, dim=-1)

w = Wrap(model).eval()
x = torch.randn(1, 1, 240000) * 0.1
with torch.no_grad():
    ref = w(x).numpy()
torch.onnx.export(w, (x,), out + ".fp32.onnx", input_names=["audio"], output_names=["embed"],
                  dynamic_axes={"audio": {2: "T"}}, opset_version=17, dynamo=False)

# веса в float16 (файл вдвое меньше), вычисления остаются float32: Cast при загрузке сворачивается ORT
import onnx
from onnx import numpy_helper, helper, TensorProto
m = onnx.load(out + ".fp32.onnx")
g = m.graph
new_inits, casts = [], []
for init in list(g.initializer):
    arr = numpy_helper.to_array(init)
    if arr.dtype == np.float32 and arr.size >= 1024:
        name16 = init.name + "__fp16"
        new_inits.append(numpy_helper.from_array(arr.astype(np.float16), name16))
        casts.append(helper.make_node("Cast", [name16], [init.name], to=TensorProto.FLOAT, name=init.name + "__cast"))
        g.initializer.remove(init)
g.initializer.extend(new_inits)
for c in reversed(casts):
    g.node.insert(0, c)
onnx.save(m, out)
import os
print("size MB:", os.path.getsize(out) / 1e6)

# проверка: насколько int8 совпадает с fp32 и сохраняет ли «расстояния» между разными звуками
import onnxruntime as ort
sr = 48000
t = np.arange(sr * 5) / sr
def guitar(drive, tone):
    f = [82.4, 110.0, 146.8, 98.0]
    x = np.zeros_like(t)
    for k in range(10):
        m = (t >= k * 0.5) & (t < k * 0.5 + 0.5)
        tn = t[m] - k * 0.5
        s = sum(np.sin(2 * np.pi * f[k % 4] * h * t[m]) / h for h in range(1, 10)) * np.exp(-tn * 4)
        x[m] = s
    x = np.tanh(x * drive)
    y = np.zeros_like(x); a = 1 - np.exp(-2 * np.pi * tone / sr); acc = 0.0
    for i in range(len(x)):
        acc += a * (x[i] - acc); y[i] = acc
    return y.astype(np.float32)[None, None, :] * 0.5
sigs = [guitar(1, 6000), guitar(20, 6000), guitar(20, 1500), guitar(3, 3000)]
for path in (out + ".fp32.onnx", out):
    s = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
    tt = time.time(); y = s.run(None, {"audio": x.numpy()})[0]; dt = time.time() - tt
    E = [s.run(None, {"audio": g})[0][0] for g in sigs]
    D = [[round(float(1 - (a * b).sum()), 3) for b in E] for a in E]
    print(path, "cos to torch:", float((y * ref).sum()), "time %.2fs" % dt, "dist matrix:", D)
