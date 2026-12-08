#include "Tone.h"
#include "Fft.h"
#include <algorithm>
#include <cmath>

namespace gm
{
namespace
{
constexpr float kLoHz = 60.0f, kHiHz = 12000.0f;

float pct (std::vector<float> v, float p)
{
    if (v.empty()) return 0.0f;
    const size_t k = std::min (v.size() - 1, (size_t) (p * (float) (v.size() - 1) + 0.5f));
    std::nth_element (v.begin(), v.begin() + (long) k, v.end());
    return v[k];
}
}

std::vector<float> toneFingerprint (const float* x, int n, double sr)
{
    if (x == nullptr || sr <= 0.0 || n < (int) (0.3 * sr)) return {};
    const int N = nextPow2 ((int) (sr * 0.046));
    const int hop = N / 2;
    const float binHz = (float) sr / (float) N;

    // громкость кадров
    std::vector<float> frameDb;
    for (int s = 0; s + N <= n; s += hop)
    {
        double e = 0.0;
        for (int i = 0; i < N; ++i) e += (double) x[s + i] * x[s + i];
        frameDb.push_back ((float) (10.0 * std::log10 (e / N + 1e-14)));
    }
    if (frameDb.size() < 4) return {};
    const float maxDb = *std::max_element (frameDb.begin(), frameDb.end());
    if (maxDb < -70.0f) return {};
    const float gate = std::max (maxDb - 35.0f, -75.0f);

    std::vector<double> ltas (kBands, 0.0);
    std::vector<float> prevBand, activeDb;
    double flatSum = 0.0, harmSum = 0.0, fluxSum = 0.0, actRms = 0.0;
    int act = 0, fluxN = 0;
    float peak = 0.0f;
    std::vector<float> spec;
    std::vector<int> bandOf;
    for (size_t b = 0; b <= (size_t) N / 2; ++b)
    {
        const float hz = (float) b * binHz;
        bandOf.push_back (hz < kLoHz || hz >= kHiHz ? -1
                          : std::clamp ((int) (std::log (hz / kLoHz) / std::log (kHiHz / kLoHz) * kBands), 0, kBands - 1));
    }
    for (size_t f = 0; f < frameDb.size(); ++f)
    {
        if (frameDb[f] < gate) { prevBand.clear(); continue; }
        const int s = (int) f * hop;
        powerSpectrum (x + s, N, N, spec);
        std::vector<double> band (kBands, 1e-20);
        double sLog = 0.0, sLin = 0.0, fmax = 1e-20;
        int nb = 0;
        for (size_t b = 1; b < spec.size(); ++b)
        {
            if (bandOf[b] >= 0) band[(size_t) bandOf[b]] += spec[b];
            const float hz = (float) b * binHz;
            if (hz >= 500.0f && hz <= 8000.0f) { sLog += std::log (spec[b] + 1e-20); sLin += spec[b]; ++nb; }
            if (hz >= 200.0f && hz <= 5000.0f) fmax = std::max (fmax, (double) spec[b]);
        }
        int dense = 0, tot = 0;
        for (size_t b = 1; b < spec.size(); ++b)
        {
            const float hz = (float) b * binHz;
            if (hz >= 200.0f && hz <= 5000.0f) { ++tot; if (spec[b] > fmax * 0.01) ++dense; }
        }
        for (int k = 0; k < kBands; ++k) ltas[(size_t) k] += band[(size_t) k];
        if (nb > 0 && sLin > 1e-20) flatSum += std::exp (sLog / nb) / (sLin / nb);
        if (tot > 0) harmSum += (double) dense / tot;
        std::vector<float> bdb (kBands);
        for (int k = 0; k < kBands; ++k) bdb[(size_t) k] = (float) (10.0 * std::log10 (band[(size_t) k]));
        if (! prevBand.empty())
        {
            double d = 0.0;
            for (int k = 0; k < kBands; ++k) d += std::abs (std::max (bdb[(size_t) k], frameDb[f] - 60.0f) - std::max (prevBand[(size_t) k], frameDb[f] - 60.0f));
            fluxSum += d / kBands;
            ++fluxN;
        }
        prevBand = bdb;
        activeDb.push_back (frameDb[f]);
        for (int i = 0; i < N; ++i) { peak = std::max (peak, std::abs (x[s + i])); actRms += (double) x[s + i] * x[s + i]; }
        ++act;
    }
    if (act < 2) return {};

    std::vector<float> fp ((size_t) kFpSize, 0.0f);
    double mean = 0.0;
    std::vector<double> ldb (kBands);
    double lmax = -400.0;
    for (int k = 0; k < kBands; ++k) { ldb[(size_t) k] = 10.0 * std::log10 (ltas[(size_t) k] / act + 1e-30); lmax = std::max (lmax, ldb[(size_t) k]); }
    // пол −50 дБ от максимума и сглаживание по соседним полосам: ноты (основные тоны) влияют меньше, тембр остаётся
    for (auto& v : ldb) v = std::max (v, lmax - 50.0);
    std::vector<double> sm (kBands);
    for (int k = 0; k < kBands; ++k)
    {
        double s = 0.0, w = 0.0;
        for (int j = -2; j <= 2; ++j)
        {
            const int i = std::clamp (k + j, 0, kBands - 1);
            const double wj = 3.0 - std::abs (j);
            s += wj * ldb[(size_t) i]; w += wj;
        }
        sm[(size_t) k] = s / w;
    }
    ldb = sm;
    for (auto v : ldb) mean += v;
    mean /= kBands;
    for (int k = 0; k < kBands; ++k) fp[(size_t) k] = (float) std::clamp ((ldb[(size_t) k] - mean) / 30.0, -2.0, 2.0);

    fp[fFlat] = (float) (flatSum / act);
    const double rms = std::sqrt (actRms / ((double) act * N) + 1e-14);
    fp[fCrest] = std::clamp ((float) (20.0 * std::log10 (peak / rms + 1e-9)) / 20.0f, 0.0f, 2.0f);
    double m = 0.0, v = 0.0;
    for (auto d : activeDb) m += d;
    m /= (double) activeDb.size();
    for (auto d : activeDb) v += (d - m) * (d - m);
    fp[fSpread] = std::min (2.0f, (float) std::sqrt (v / (double) activeDb.size()) / 12.0f);
    // «пол» между нотами: реверб/дилей его поднимают
    std::vector<float> above;
    for (auto d : frameDb) if (d > maxDb - 60.0f) above.push_back (d);
    fp[fFloor] = std::clamp ((pct (above, 0.1f) - pct (above, 0.9f) + 45.0f) / 45.0f, 0.0f, 1.0f);
    fp[fFlux] = fluxN > 0 ? std::min (2.0f, (float) (fluxSum / fluxN) / 10.0f) : 0.0f;
    fp[fHarm] = (float) (harmSum / act);
    return fp;
}

float toneDistance (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != (size_t) kFpSize || b.size() != (size_t) kFpSize) return 1e9f;
    double lt = 0.0;
    for (int k = 0; k < kBands; ++k) lt += std::abs (a[(size_t) k] - b[(size_t) k]);
    lt /= kBands;                                            // 0.1 ≈ 3 дБ в среднем
    auto df = [&] (int i) { return (double) std::abs (a[(size_t) i] - b[(size_t) i]); };
    // fHarm считается, но в расстояние не входит: слишком зависит от нот
    const double d = 3.0 * lt + 3.0 * df (fFlat) + 1.0 * df (fCrest)
                   + 0.5 * df (fSpread) + 0.8 * df (fFloor) + 0.25 * df (fFlux);
    return (float) d;
}

int gainClass (const std::vector<float>& fp)
{
    if (fp.size() != (size_t) kFpSize) return 0;
    // перегруз сжимает пики (малый пик/RMS) и «заполняет» спектр
    const float score = fp[fCrest] - 2.0f * fp[fFlat];
    return score > 0.5f ? 0 : (score > 0.32f ? 1 : 2);
}

const char* gainClassName (int c)
{
    return c == 0 ? "clean" : (c == 1 ? "crunch" : "high-gain");
}

int densestStart (const float* x, int n, double sr, double sec)
{
    const int w = (int) (sec * sr);
    if (x == nullptr || n <= w || w <= 0) return 0;
    const int hop = std::max (1, (int) (0.05 * sr));
    std::vector<double> blk;
    for (int s = 0; s < n; s += hop)
    {
        double e = 0.0;
        for (int i = s; i < std::min (n, s + hop); ++i) e += (double) x[i] * x[i];
        blk.push_back (e);
    }
    const int wb = w / hop;
    double cur = 0.0, best = -1.0;
    int bestB = 0;
    for (int i = 0; i < (int) blk.size(); ++i)
    {
        cur += blk[(size_t) i];
        if (i >= wb) cur -= blk[(size_t) (i - wb)];
        if (i >= wb - 1 && cur > best) { best = cur; bestB = i - wb + 1; }
    }
    return std::clamp (bestB * hop, 0, n - w);
}

// ---------------- поиск ----------------
void Matcher::start (const std::vector<float>& init, int b, uint32_t seed, float globalShare)
{
    bestP = cur = init;
    bestD = 1e9f;
    budget = std::max (1, b);
    done = issued = 0;
    global = globalShare;
    rng.seed (seed);
}

bool Matcher::next (std::vector<float>& c)
{
    if (issued >= budget) return false;
    const int k = issued++;
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    const size_t P = bestP.size();
    if (k == 0) c = bestP; // как сейчас
    else if ((float) k < global * (float) budget)
    {
        // обзор рядом с текущим звуком: ручки сдвигаются не дальше ±0.35 (без «случайных» крайностей)
        c = bestP;
        for (size_t i = 0; i < P; ++i)
            if (u (rng) < 0.4f) c[i] = std::clamp (c[i] + (u (rng) - 0.5f) * 0.7f, 0.0f, 1.0f);
    }
    else
    {
        const float frac = (float) k / (float) budget;
        const float sigma = 0.2f * (1.0f - frac) + 0.02f;
        std::normal_distribution<float> nd (0.0f, sigma);
        c = bestP;
        const int m = 1 + (int) (u (rng) * 3.0f);
        for (int j = 0; j < m && P > 0; ++j)
        {
            const size_t i = std::min (P - 1, (size_t) (u (rng) * (float) P));
            c[i] = std::clamp (c[i] + nd (rng), 0.0f, 1.0f);
        }
    }
    cur = c;
    return true;
}

void Matcher::report (float d)
{
    ++done;
    if (d < bestD) { bestD = d; bestP = cur; }
}

bool usefulParamName (const std::string& n)
{
    if (n.empty() || n == "-" || n.rfind ("param", 0) == 0 || n.rfind ("unused", 0) == 0) return false;
    if (n == "ir" || n.find (" ir") != std::string::npos || n.rfind ("ir ", 0) == 0) return false;
    // не трогаем: служебное, переключатели моделей/кабинетов/микрофонов (у многих плагинов смена модели
    // грузит файлы в фоне — частые переключения роняют хост), стерео/даблер, тюнер
    static const char* bad[] = { "tuner", "metronome", "tape", "loop", "bpm", "tempo", "midi", "preset", "sync",
                                 "solo", "mute", "master", "output", "out level", "bypass", "learn", "click", "beat",
                                 "record", "play", "speed", "pitch", "transpose", "time sig", "panic",
                                 "mic", "cab", "model", "impulse", "select", "type", "mode", "doubler", "oversampl",
                                 "quality", "power", "on/off", "enable", "active", "engage", "switch", "position",
                                 "distance", "pan", "phase", "stereo", "width", "routing", "order", "slot", "page",
                                 "view", "ui ", "zoom", "lock", "link", "dual", "split" };
    for (auto* b : bad) if (n.find (b) != std::string::npos) return false;
    return true;
}
}
