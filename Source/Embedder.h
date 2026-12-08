#pragma once
#include <juce_core/juce_core.h>
#include <vector>

// Нейросеть AFx-Rep (st-ito, C. Steinmetz, Apache-2.0): «отпечаток обработки» звука — 512 чисел,
// которые описывают усилитель/эквалайзер/эффекты и почти не зависят от сыгранных нот.
// Запуск через ONNX Runtime (Windows): GuitarMatch_ort.dll рядом с плагином, модель в Contents/Resources/afx-rep.onnx.
// Если чего-то нет — available() == false, и подбор работает по старому отпечатку.
class Embedder
{
public:
    static Embedder& get();
    bool available();                       // грузит при первом вызове (поток сообщений)
    juce::String error() const { return err; }
    // моно-звук → нормированный эмбеддинг (512). false — ошибка
    bool embed (const float* x, int n, double sr, std::vector<float>& out);
    // эмбеддинг длинного куска: среднее по окнам до 5 с (не больше maxWindows)
    bool embedLong (const float* x, int n, double sr, std::vector<float>& out, int maxWindows = 6);
    static float cosine (const std::vector<float>& a, const std::vector<float>& b);

    ~Embedder();
private:
    Embedder() = default;
    bool tried = false, ok = false;
    juce::String err;
    struct Impl;
    Impl* impl = nullptr;
};
