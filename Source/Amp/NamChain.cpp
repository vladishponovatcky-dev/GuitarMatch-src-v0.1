#include "NamChain.h"
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include "NAM/get_dsp.h"
#include <algorithm>
#include <cmath>

namespace gm
{
static float db2lin (float d) { return std::pow (10.0f, d / 20.0f); }

// 0..1 → дБ
ToneKnobs ToneKnobs::fromUnit (const float* p)
{
    ToneKnobs k;
    k.inDb = -12.0f + 30.0f * p[0];
    k.bass = -10.0f + 20.0f * p[1];
    k.mid = -10.0f + 20.0f * p[2];
    k.treble = -10.0f + 20.0f * p[3];
    return k;
}

void ToneKnobs::toUnit (float* p) const
{
    p[0] = (inDb + 12.0f) / 30.0f;
    p[1] = (bass + 10.0f) / 20.0f;
    p[2] = (mid + 10.0f) / 20.0f;
    p[3] = (treble + 10.0f) / 20.0f;
}

// ---------- передискретизация ----------
void Resampler::reset() { for (auto& h : hist) h = 0.0f; }

void Resampler::process (const float* in, int nIn, float* out, int nOut)
{
    if (nIn <= 0 || nOut <= 0) return;
    ext.resize ((size_t) nIn + 4);
    for (int i = 0; i < 4; ++i) ext[(size_t) i] = hist[i];
    std::copy (in, in + nIn, ext.begin() + 4);
    const double ratio = (double) nIn / (double) nOut;
    for (int k = 0; k < nOut; ++k)
    {
        const double q = 2.0 + k * ratio;
        const int i0 = (int) q;
        const float t = (float) (q - i0);
        const float p0 = ext[(size_t) i0 - 1], p1 = ext[(size_t) i0], p2 = ext[(size_t) i0 + 1], p3 = ext[(size_t) i0 + 2];
        out[k] = p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
    }
    for (int i = 0; i < 4; ++i) hist[i] = ext[(size_t) nIn + (size_t) i];
}

// ---------- эквалайзер (RBJ) ----------
void NamChain::Biquad::low (double sr, double f, float dB)
{
    const double A = std::pow (10.0, dB / 40.0), w = 2.0 * 3.14159265358979323846 * f / sr, cs = std::cos (w), sn = std::sin (w);
    const double al = sn / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * al;   // S = 1
    const double a0 = (A + 1) + (A - 1) * cs + sq;
    b0 = (float) ((A * ((A + 1) - (A - 1) * cs + sq)) / a0);
    b1 = (float) ((2 * A * ((A - 1) - (A + 1) * cs)) / a0);
    b2 = (float) ((A * ((A + 1) - (A - 1) * cs - sq)) / a0);
    a1 = (float) ((-2 * ((A - 1) + (A + 1) * cs)) / a0);
    a2 = (float) (((A + 1) + (A - 1) * cs - sq) / a0);
}

void NamChain::Biquad::high (double sr, double f, float dB)
{
    const double A = std::pow (10.0, dB / 40.0), w = 2.0 * 3.14159265358979323846 * f / sr, cs = std::cos (w), sn = std::sin (w);
    const double al = sn / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * al;
    const double a0 = (A + 1) - (A - 1) * cs + sq;
    b0 = (float) ((A * ((A + 1) + (A - 1) * cs + sq)) / a0);
    b1 = (float) ((-2 * A * ((A - 1) + (A + 1) * cs)) / a0);
    b2 = (float) ((A * ((A + 1) + (A - 1) * cs - sq)) / a0);
    a1 = (float) ((2 * ((A - 1) - (A + 1) * cs)) / a0);
    a2 = (float) (((A + 1) - (A - 1) * cs - sq) / a0);
}

void NamChain::Biquad::peak (double sr, double f, double q, float dB)
{
    const double A = std::pow (10.0, dB / 40.0), w = 2.0 * 3.14159265358979323846 * f / sr, cs = std::cos (w), al = std::sin (w) / (2.0 * q);
    const double a0 = 1 + al / A;
    b0 = (float) ((1 + al * A) / a0);
    b1 = (float) ((-2 * cs) / a0);
    b2 = (float) ((1 - al * A) / a0);
    a1 = b1;
    a2 = (float) ((1 - al / A) / a0);
}

// ---------- цепочка ----------
NamChain::NamChain() = default;
NamChain::~NamChain() = default;

bool NamChain::load (const std::string& path, std::string& err)
{
    try
    {
        auto m = nam::get_dsp (std::filesystem::u8path (path));
        if (m == nullptr) { err = "не открылся"; return false; }
        mRate = m->GetExpectedSampleRate() > 0 ? m->GetExpectedSampleRate() : 48000.0;
        arbitraryRate = m->SupportsArbitrarySampleRate();
        loudGain = m->HasLoudness() ? db2lin ((float) (-18.0 - m->GetLoudness())) : 1.0f;
        loudGain = std::min (loudGain, 8.0f);
        model = std::move (m);
        return true;
    }
    catch (const std::exception& e) { err = e.what(); }
    catch (...) { err = "ошибка модели"; }
    model.reset();
    return false;
}

void NamChain::setCab (const std::vector<float>& r, double rate)
{
    irRaw = r;
    irRate = rate;
    if (hostSr > 0) buildCab();
}

void NamChain::buildCab()
{
    ir.clear();
    irr.clear();
    fir.clear();
    if (irRaw.empty()) return;
    const int want = std::min ((int) irRaw.size(), (int) (irRate * 0.03));   // до 30 мс
    std::vector<float> src (irRaw.begin(), irRaw.begin() + std::max (want, 16));
    int n = (int) src.size();
    std::vector<float> res;
    if (std::abs (irRate - hostSr) > 0.5)
    {
        const int m = std::max (16, (int) std::lround ((double) n * hostSr / irRate));
        src.resize ((size_t) n + 8, 0.0f);
        res.assign ((size_t) m, 0.0f);
        Resampler r;
        r.process (src.data(), n, res.data(), m);
    }
    else res = src;
    const int taps = std::min ((int) res.size(), 1536);
    res.resize ((size_t) taps);
    const int fade = std::min (64, taps / 4);
    for (int i = 0; i < fade; ++i) res[(size_t) (taps - 1 - i)] *= (float) i / (float) fade;
    double e = 0.0;
    for (auto v : res) e += (double) v * v;
    if (e < 1e-12) return;
    const float g = (float) (1.0 / std::sqrt (e));
    for (auto& v : res) v *= g;
    ir = res;
    irr.assign (ir.rbegin(), ir.rend());
    fir.assign ((size_t) taps + (size_t) std::max (maxBlock, 1), 0.0f);
}

void NamChain::setEq()
{
    eq[0].low (hostSr, 120.0, knobs.bass);
    eq[1].peak (hostSr, 800.0, 0.8, knobs.mid);
    eq[2].high (hostSr, 3200.0, knobs.treble);
}

void NamChain::setKnobs (const ToneKnobs& k) { knobs = k; if (hostSr > 0) setEq(); }

void NamChain::prepare (double rate, int block)
{
    hostSr = rate;
    maxBlock = std::max (16, block);
    const double r = arbitraryRate || ! model ? 1.0 : mRate / hostSr;
    const int mb = (int) std::ceil (maxBlock * r) + 16;
    a.assign ((size_t) std::max (mb, maxBlock) + 8, 0.0f);
    b.assign (a.size(), 0.0f);
    din.assign (a.size(), 0.0);
    dout.assign (a.size(), 0.0);
    if (model) model->Reset (arbitraryRate ? hostSr : mRate, mb);
    setEq();
    buildCab();
    reset();
}

void NamChain::reset()
{
    up.reset();
    down.reset();
    for (auto& q : eq) { q.z1 = 0; q.z2 = 0; }
    std::fill (fir.begin(), fir.end(), 0.0f);
}

void NamChain::process (float* x, int n)
{
    if (n <= 0) return;
    const float gin = db2lin (knobs.inDb);
    if (model)
    {
        const bool rs = ! arbitraryRate && std::abs (mRate - hostSr) > 0.5;
        const int m = rs ? std::max (1, (int) std::lround ((double) n * mRate / hostSr)) : n;
        if ((int) din.size() < m) { din.resize ((size_t) m); dout.resize ((size_t) m); a.resize ((size_t) m); b.resize ((size_t) m); }
        if (rs)
        {
            for (int i = 0; i < n; ++i) x[i] *= gin;
            up.process (x, n, a.data(), m);
            for (int i = 0; i < m; ++i) din[(size_t) i] = a[(size_t) i];
        }
        else
            for (int i = 0; i < n; ++i) din[(size_t) i] = (double) (x[i] * gin);
        double* ip = din.data();
        double* op = dout.data();
        model->process (&ip, &op, m);
        if (rs)
        {
            for (int i = 0; i < m; ++i) b[(size_t) i] = (float) dout[(size_t) i];
            down.process (b.data(), m, x, n);
        }
        else
            for (int i = 0; i < n; ++i) x[i] = (float) dout[(size_t) i];
        const float g = loudGain * db2lin (knobs.outDb);
        for (int i = 0; i < n; ++i) x[i] *= g;
    }
    else
        for (int i = 0; i < n; ++i) x[i] *= gin * db2lin (knobs.outDb);

    if (! ir.empty())
    {
        const int N = (int) ir.size();
        if ((int) fir.size() < N + n) fir.resize ((size_t) N + (size_t) n, 0.0f);
        std::copy (fir.begin() + n, fir.begin() + n + (N - 1), fir.begin());   // сдвиг: хвост в начало
        std::copy (x, x + n, fir.begin() + (N - 1));
        for (int i = 0; i < n; ++i)
        {
            const float* w = fir.data() + i;
            float s = 0.0f;
            for (int k = 0; k < N; ++k) s += irr[(size_t) k] * w[k];
            x[i] = s;
        }
    }
    for (int i = 0; i < n; ++i)
    {
        float v = x[i];
        for (auto& q : eq) v = q.run (v);
        x[i] = std::isfinite (v) ? v : 0.0f;
    }
}

std::vector<float> NamChain::render (const std::vector<float>& x, double rate, double tailSec)
{
    prepare (rate, 512);
    const int pre = (int) (0.4 * rate), tail = (int) (tailSec * rate);
    const int total = pre + (int) x.size() + tail;
    std::vector<float> out;
    out.reserve ((size_t) total - (size_t) pre);
    std::vector<float> buf (512);
    for (int i = 0; i < total; i += 512)
    {
        const int len = std::min (512, total - i);
        for (int k = 0; k < len; ++k)
        {
            const int s = i + k - pre;
            buf[(size_t) k] = s >= 0 && s < (int) x.size() ? x[(size_t) s] : 0.0f;
        }
        process (buf.data(), len);
        for (int k = 0; k < len; ++k) if (i + k >= pre) out.push_back (buf[(size_t) k]);
    }
    return out;
}
}
