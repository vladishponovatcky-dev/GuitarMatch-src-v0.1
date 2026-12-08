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

from onnxruntime.quantization import quantize_dynamic, QuantType
quantize_dynamic(out + ".fp32.onnx", out, weight_type=QuantType.QInt8)

import onnxruntime as ort
for path in (out + ".fp32.onnx", out):
    s = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
    t = time.time(); y = s.run(None, {"audio": x.numpy()})[0]; dt = time.time() - t
    y2 = s.run(None, {"audio": (x.numpy()[:, :, :200000])})[0]
    print(path, "cos to torch:", float((y * ref).sum()), "time %.2fs" % dt, "shape", y.shape, y2.shape)
