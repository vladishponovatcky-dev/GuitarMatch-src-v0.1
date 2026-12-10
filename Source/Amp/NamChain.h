#pragma once
// Усилитель на движке NAM (Neural Amp Modeler, MIT): профиль .nam + кабинет (IR) + эквалайзер.
// Чистый C++ без JUCE: тестируется отдельно. Моно, на месте.
#include <memory>
#include <string>
#include <vector>

namespace nam { class DSP; }

namespace gm
{
// Ручки доводки: все в дБ
struct ToneKnobs
{
    float inDb = 0.0f;       // «гейн»: громкость гитары на входе в усилитель
    float bass = 0.0f, mid = 0.0f, treble = 0.0f;
    float outDb = 0.0f;
    // нормированные 0..1 <-> дБ (для поиска)
    static constexpr int kCount = 4;
    static ToneKnobs fromUnit (const float* p);
    void toUnit (float* p) const;
};

// Потоковый передискретизатор (кубический, постоянное число отсчётов на блок)
class Resampler
{
public:
    void reset();
    // nIn → nOut отсчётов: ratio = nIn / nOut (задержка 2 отсчёта)
    void process (const float* in, int nIn, float* out, int nOut);
private:
    float hist[4] = { 0, 0, 0, 0 };
    std::vector<float> ext;
};

class NamChain
{
public:
    NamChain();
    ~NamChain();
    bool load (const std::string& path, std::string& err);   // false — файл не открылся / не поддерживается
    bool loaded() const { return model != nullptr; }
    double modelRate() const { return mRate; }
    void setCab (const std::vector<float>& ir, double irRate); // пусто — без кабинета (до prepare или после)
    void prepare (double hostRate, int maxBlock);
    void setKnobs (const ToneKnobs& k);
    void reset();
    void process (float* x, int n);                           // n ≤ maxBlock
    // офлайн: прогон записи; pre/tail — тишина до и после (секунды); возвращает ровно x.size()+tail отсчётов
    std::vector<float> render (const std::vector<float>& x, double rate, double tailSec = 0.6);

private:
    std::unique_ptr<nam::DSP> model;
    double mRate = 48000.0, hostSr = 48000.0;
    float loudGain = 1.0f;
    bool arbitraryRate = false;
    int maxBlock = 512;
    ToneKnobs knobs;
    Resampler up, down;
    std::vector<float> a, b;
    std::vector<double> din, dout;

    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void low (double sr, double f, float dB);
        void peak (double sr, double f, double q, float dB);
        void high (double sr, double f, float dB);
        float run (float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    } eq[3];
    void setEq();

    std::vector<float> irRaw, ir, irr, fir;
    double irRate = 48000.0;
    void buildCab();
};
}
