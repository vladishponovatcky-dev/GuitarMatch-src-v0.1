#pragma once
// «Отпечаток» гитарного звука и поиск ручек (чистый C++ без JUCE, тестируется отдельно).
// Отпечаток не зависит от сыгранных нот: средний спектр, перегруз, сжатие, «воздух» (реверб/дилей).
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace gm
{
constexpr int kBands = 32;          // полосы среднего спектра 60 Гц – 12 кГц
enum Feat { fFlat = kBands, fCrest, fSpread, fFloor, fFlux, fHarm, kFpSize };

// x — моно. Если x короче 0.3 с или тишина — пустой вектор.
std::vector<float> toneFingerprint (const float* x, int n, double sr);
float toneDistance (const std::vector<float>& a, const std::vector<float>& b);
inline float similarity (float dist) { return 100.0f / (1.0f + 1.5f * dist); } // для показа, %

// 0 — чистый, 1 — кранч, 2 — хай-гейн
int gainClass (const std::vector<float>& fp);
const char* gainClassName (int c);

// Кусок записи с самой плотной игрой длиной sec (начало в отсчётах)
int densestStart (const float* x, int n, double sr, double sec);

// Поиск: случайный обзор, затем доводка вокруг лучшего.
class Matcher
{
public:
    void start (const std::vector<float>& init, int budget, uint32_t seed, float globalShare = 0.35f);
    bool next (std::vector<float>& candidate); // false — бюджет исчерпан
    void report (float dist);
    const std::vector<float>& best() const { return bestP; }
    float bestDist() const { return bestD; }
    float progress() const { return budget > 0 ? (float) done / (float) budget : 1.0f; }
    int evaluations() const { return done; }

private:
    std::vector<float> bestP, cur;
    float bestD = 1e9f;
    int budget = 0, done = 0, issued = 0;
    float global = 0.35f;
    std::mt19937 rng;
};

// Подходит ли ручка Guitar Rig для подбора (по названию): тюнер, метроном, лупер и т.п. — нет
bool usefulParamName (const std::string& lowerName);
}
