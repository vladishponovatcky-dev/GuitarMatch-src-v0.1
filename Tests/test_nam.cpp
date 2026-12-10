#include "Amp/NamChain.h"
#include <cmath>
#include <cstdio>
using namespace gm;
static double rms (const std::vector<float>& v) { double e = 0; for (auto x : v) e += (double) x * x; return std::sqrt (e / std::max<size_t> (1, v.size())); }
int main (int argc, char** argv)
{
    int fail = 0;
    auto check = [&] (bool ok, const char* what) { std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what); if (! ok) ++fail; };
    NamChain c;
    std::string err;
    check (! c.load ("/nonexistent.nam", err), "missing file rejected");
    check (argc > 1 && c.load (argv[1], err), "model loads");
    auto mk = [] (double sr) { std::vector<float> x ((size_t) (sr * 2)); for (size_t i = 0; i < x.size(); ++i) x[i] = 0.3f * std::sin (2 * 3.14159265f * 196.0f * (float) i / (float) sr); return x; };
    auto a = c.render (mk (48000), 48000);
    auto b = c.render (mk (44100), 44100);
    check (a.size() == 48000 * 2 + (size_t) (0.6 * 48000), "render length");
    check (rms (a) > 1e-4, "model output not silent");
    for (auto v : a) if (! std::isfinite (v)) { check (false, "finite"); break; }
    std::printf ("rms 48k %.4f, 44.1k %.4f\n", rms (a), rms (b));
    check (std::abs (rms (a) - rms (b)) < 0.25 * rms (a), "44.1k level close to 48k (resampling)");
    ToneKnobs k; k.treble = 10.0f; k.bass = -10.0f;
    c.setKnobs (k);
    auto d = c.render (mk (48000), 48000);
    check (std::abs (rms (d) - rms (a)) > 1e-5, "knobs change sound");
    std::vector<float> ir (512, 0.0f); ir[0] = 1.0f; ir[40] = 0.5f;
    c.setKnobs (ToneKnobs());
    c.setCab (ir, 48000);
    auto e = c.render (mk (48000), 48000);
    check (rms (e) > 1e-4 && std::abs (rms (e) - rms (a)) > 1e-6, "cabinet applied");
    float p[4]; ToneKnobs t; t.inDb = 6; t.bass = -3; t.mid = 2; t.treble = 5; t.toUnit (p);
    auto t2 = ToneKnobs::fromUnit (p);
    check (std::abs (t2.inDb - 6) < 1e-4 && std::abs (t2.treble - 5) < 1e-4, "knob unit roundtrip");
    std::printf (fail ? "FAILED\n" : "all ok\n");
    return fail;
}
