// Тесты ядра: g++ -O2 -std=c++17 -I Source Tests/test_core.cpp Source/Core/*.cpp
#include "Core/Tone.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace gm;
static int fails = 0;
#define CHECK(c, msg) do { if (! (c)) { std::printf ("FAIL: %s\n", msg); ++fails; } else std::printf ("ok: %s\n", msg); } while (0)

constexpr double SR = 44100.0;

// «гитара»: Карплус-Стронг, ноты подряд
static std::vector<float> guitar (const std::vector<int>& notes, float noteSec, uint32_t seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::vector<float> out;
    for (int nt : notes)
    {
        const double f = 440.0 * std::pow (2.0, (nt - 69) / 12.0);
        const int L = std::max (2, (int) (SR / f));
        std::vector<float> d ((size_t) L);
        for (auto& v : d) v = u (rng) * 0.5f;
        const int len = (int) (noteSec * SR);
        for (int i = 0; i < len; ++i)
        {
            const size_t k = (size_t) (i % L), k2 = (size_t) ((i + 1) % L);
            const float y = d[k];
            d[k] = 0.996f * 0.5f * (d[k] + d[k2]);
            out.push_back (y);
        }
    }
    return out;
}

// игрушечный «Guitar Rig»: p = {drive, tone, bass, room}
static std::vector<float> amp (const std::vector<float>& x, const std::vector<float>& p)
{
    const float g = std::pow (10.0f, p[0] * 2.0f);             // 1..100
    const float cut = 800.0f * std::pow (10.0f, p[1]);          // 800..8000 Гц
    const float a = 1.0f - std::exp (-2.0f * 3.14159f * cut / (float) SR);
    const float hp = 1.0f - std::exp (-2.0f * 3.14159f * (40.0f + 400.0f * (1.0f - p[2])) / (float) SR);
    std::vector<float> y (x.size());
    float lp = 0.0f, lo = 0.0f;
    std::vector<float> c1 (1601, 0.0f), c2 (2203, 0.0f);
    size_t i1 = 0, i2 = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        float s = std::tanh (x[i] * g) / std::tanh (g * 0.5f + 0.01f);
        lo += hp * (s - lo);
        s -= lo;
        lp += a * (s - lp);
        float o1 = c1[i1], o2 = c2[i2];
        c1[i1] = lp + 0.8f * o1; c2[i2] = lp + 0.78f * o2;
        i1 = (i1 + 1) % c1.size(); i2 = (i2 + 1) % c2.size();
        y[i] = lp + p[3] * 0.4f * (o1 + o2);
    }
    return y;
}

static std::vector<float> fpOf (const std::vector<float>& x) { return toneFingerprint (x.data(), (int) x.size(), SR); }

int main()
{
    const auto riffA = guitar ({ 40, 47, 52, 55, 52, 47, 45, 52, 57, 60, 57, 52 }, 0.35f, 1);
    const auto riffB = guitar ({ 43, 50, 55, 59, 62, 55, 50, 48, 55, 60, 64, 60 }, 0.3f, 7);

    const std::vector<float> clean { 0.0f, 0.6f, 0.5f, 0.0f }, crunch { 0.45f, 0.5f, 0.5f, 0.0f }, hot { 1.0f, 0.45f, 0.6f, 0.0f };
    const auto fc = fpOf (amp (riffA, clean)), fr = fpOf (amp (riffA, crunch)), fh = fpOf (amp (riffA, hot));
    CHECK (fc.size() == (size_t) kFpSize, "отпечаток считается");
    std::printf ("  классы: %d %d %d  (harm %.2f %.2f %.2f, flat %.3f %.3f %.3f, crest %.2f %.2f %.2f)\n",
                 gainClass (fc), gainClass (fr), gainClass (fh), fc[fHarm], fr[fHarm], fh[fHarm],
                 fc[fFlat], fr[fFlat], fh[fFlat], fc[fCrest], fr[fCrest], fh[fCrest]);
    CHECK (gainClass (fc) == 0, "чистый звук → clean");
    CHECK (gainClass (fr) == 1, "средний перегруз → crunch");
    CHECK (gainClass (fh) == 2, "сильный перегруз → high-gain");

    // громкость не влияет
    auto quiet = amp (riffA, crunch);
    for (auto& v : quiet) v *= 0.2f;
    const float dq = toneDistance (fr, fpOf (quiet));
    std::printf ("  тише в 5 раз: %.4f\n", dq);
    CHECK (dq < 0.02f, "громкость не меняет отпечаток");

    // другие ноты, тот же звук ближе, чем те же ноты, другой звук
    const float sameAmp = toneDistance (fr, fpOf (amp (riffB, crunch)));
    const float otherAmp = toneDistance (fr, fpOf (amp (riffA, { 0.45f, 0.1f, 0.5f, 0.0f })));
    const float reverb = toneDistance (fr, fpOf (amp (riffA, { 0.45f, 0.5f, 0.5f, 0.8f })));
    std::printf ("  другие ноты %.3f, другой тон %.3f, + реверб %.3f\n", sameAmp, otherAmp, reverb);
    CHECK (sameAmp < otherAmp, "ноты влияют меньше, чем тембр");
    CHECK (sameAmp < reverb, "реверб заметен");

    // подбор: цель — рифф A через неизвестные ручки
    const std::vector<float> secret { 0.7f, 0.3f, 0.8f, 0.5f };
    const auto target = fpOf (amp (riffA, secret));
    auto run = [&] (const std::vector<float>& di, float& startD)
    {
        Matcher m;
        m.start ({ 0.5f, 0.5f, 0.5f, 0.5f }, 250, 42);
        std::vector<float> c;
        startD = -1.0f;
        while (m.next (c))
        {
            const float d = toneDistance (target, fpOf (amp (di, c)));
            if (startD < 0.0f) startD = d;
            m.report (d);
        }
        return m;
    };
    float s0 = 0.0f;
    auto m1 = run (riffA, s0); // тот же рифф: ручки должны найтись
    auto b = m1.best();
    std::printf ("  тот же рифф: %.0f%% → %.0f%%, ручки %.2f %.2f %.2f %.2f (цель 0.70 0.30 0.80 0.50)\n",
                 similarity (s0), similarity (m1.bestDist()), b[0], b[1], b[2], b[3]);
    CHECK (similarity (m1.bestDist()) > 90.0f, "тот же рифф: похожесть > 90%");
    CHECK (std::abs (b[0] - 0.7f) < 0.15f && std::abs (b[1] - 0.3f) < 0.15f, "перегруз и тон найдены");
    auto m2 = run (riffB, s0); // другой рифф (как в жизни: играешь не то же, что в треке)
    const float trueD = toneDistance (target, fpOf (amp (riffB, secret)));
    std::printf ("  другой рифф: %.0f%% → %.0f%% (настоящие ручки дали бы %.0f%%)\n",
                 similarity (s0), similarity (m2.bestDist()), similarity (trueD));
    CHECK (m2.bestDist() <= trueD && similarity (m2.bestDist()) > 75.0f, "другой рифф: не хуже настоящих ручек");

    const std::vector<float> sil (44100, 0.0f);
    CHECK (fpOf (sil).empty(), "тишина → пустой отпечаток");
    CHECK (densestStart (riffA.data(), (int) riffA.size(), SR, 1.0) >= 0, "densestStart");
    CHECK (! usefulParamName ("tuner mute") && usefulParamName ("amp gain"), "фильтр ручек");
    CHECK (! usefulParamName ("cab mic 1 type") && ! usefulParamName ("amp model") && ! usefulParamName ("ir loader")
           && usefulParamName ("rhythm treble") && usefulParamName ("reverb mix") && usefulParamName ("delay feedback"),
           "фильтр ручек: модели/кабинеты/микрофоны не трогаем");

    std::printf (fails == 0 ? "ALL OK\n" : "%d FAILED\n", fails);
    return fails == 0 ? 0 : 1;
}
