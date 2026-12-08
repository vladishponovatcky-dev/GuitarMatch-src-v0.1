#include "Embedder.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>

#if GM_ORT
 #include <onnxruntime_c_api.h>
#endif

Embedder& Embedder::get()
{
    static Embedder* e = new Embedder();   // намеренно не удаляется: выгрузка ONNX Runtime при закрытии FL опасна
    return *e;
}

float Embedder::cosine (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size() || a.empty()) return 0.0f;
    double s = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < a.size(); ++i) { s += (double) a[i] * b[i]; na += (double) a[i] * a[i]; nb += (double) b[i] * b[i]; }
    return na > 0.0 && nb > 0.0 ? (float) (s / std::sqrt (na * nb)) : 0.0f;
}

bool Embedder::embedLong (const float* x, int n, double sr, std::vector<float>& out, int maxWindows)
{
    const int win = (int) (5.0 * sr);
    if (n <= win + win / 2) return embed (x, n, sr, out);
    const int count = juce::jlimit (1, maxWindows, n / win);
    std::vector<float> sum, e;
    for (int w = 0; w < count; ++w)
    {
        const int start = (int) ((double) (n - win) * (count > 1 ? (double) w / (count - 1) : 0.0));
        if (! embed (x + start, win, sr, e)) return false;
        if (sum.empty()) sum.assign (e.size(), 0.0f);
        for (size_t i = 0; i < e.size(); ++i) sum[i] += e[i];
    }
    double nn = 0.0;
    for (auto v : sum) nn += (double) v * v;
    nn = std::sqrt (nn);
    if (nn <= 0.0) return false;
    for (auto& v : sum) v = (float) (v / nn);
    out = std::move (sum);
    return true;
}

#if GM_ORT
struct Embedder::Impl
{
    juce::DynamicLibrary lib;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* sess = nullptr;
    OrtMemoryInfo* mem = nullptr;

    // true — ошибки нет
    bool check (OrtStatus* st, juce::String& err)
    {
        if (st == nullptr) return true;
        err = juce::String::fromUTF8 (api->GetErrorMessage (st));
        api->ReleaseStatus (st);
        return false;
    }
};

Embedder::~Embedder() {}

bool Embedder::available()
{
    if (tried) return ok;
    tried = true;
    const auto module = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    const auto dir = module.getParentDirectory();
    const auto dll = dir.getChildFile ("GuitarMatch_ort.dll");
    auto model = dir.getParentDirectory().getChildFile ("Resources").getChildFile ("afx-rep.onnx");
    if (! model.existsAsFile())
        model = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Guitar Match").getChildFile ("afx-rep.onnx");
    if (! dll.existsAsFile()) { err = juce::String::fromUTF8 ("нет файла ") + dll.getFullPathName(); return false; }
    if (! model.existsAsFile()) { err = juce::String::fromUTF8 ("нет модели afx-rep.onnx"); return false; }

    impl = new Impl();
    if (! impl->lib.open (dll.getFullPathName())) { err = juce::String::fromUTF8 ("не загрузилась ") + dll.getFileName(); return false; }
    using GetBase = const OrtApiBase* (ORT_API_CALL*) (void);
    auto getBase = (GetBase) impl->lib.getFunction ("OrtGetApiBase");
    if (getBase == nullptr || getBase() == nullptr) { err = "OrtGetApiBase"; return false; }
    impl->api = getBase()->GetApi (ORT_API_VERSION);
    if (impl->api == nullptr) { err = juce::String::fromUTF8 ("другая версия ONNX Runtime"); return false; }
    auto* api = impl->api;
    if (! impl->check (api->CreateEnv (ORT_LOGGING_LEVEL_WARNING, "guitar-match", &impl->env), err)) return false;
    OrtSessionOptions* so = nullptr;
    if (! impl->check (api->CreateSessionOptions (&so), err)) return false;
    // не забираем все ядра: FL должен продолжать играть
    impl->check (api->SetIntraOpNumThreads (so, juce::jlimit (1, 4, juce::SystemStats::getNumCpus() / 2)), err);
    impl->check (api->SetSessionGraphOptimizationLevel (so, ORT_ENABLE_ALL), err);
    const bool sOk = impl->check (api->CreateSession (impl->env, model.getFullPathName().toWideCharPointer(), so, &impl->sess), err);
    api->ReleaseSessionOptions (so);
    if (! sOk) return false;
    if (! impl->check (api->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &impl->mem), err)) return false;
    err.clear();
    ok = true;
    return true;
}

bool Embedder::embed (const float* x, int n, double sr, std::vector<float>& out)
{
    if (! available() || x == nullptr || n <= 0 || sr <= 0.0) return false;
    // в 48 кГц (на этой частоте модель обучена)
    const double ratio = sr / 48000.0;
    const int n48 = (int) ((double) n / ratio) - 4;
    if (n48 < 24000) return false;
    std::vector<float> in ((size_t) n + 8, 0.0f), y ((size_t) n48);
    std::copy (x, x + n, in.begin());
    juce::LagrangeInterpolator li;
    li.process (ratio, in.data(), y.data(), n48);
    for (auto& v : y) if (! std::isfinite (v)) v = 0.0f;

    auto* api = impl->api;
    const int64_t shape[3] = { 1, 1, (int64_t) n48 };
    OrtValue* inV = nullptr;
    OrtValue* outV = nullptr;
    if (! impl->check (api->CreateTensorWithDataAsOrtValue (impl->mem, y.data(), y.size() * sizeof (float), shape, 3,
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inV), err)) return false;
    const char* inN[] = { "audio" };
    const char* outN[] = { "embed" };
    const bool rOk = impl->check (api->Run (impl->sess, nullptr, inN, (const OrtValue* const*) &inV, 1, outN, 1, &outV), err);
    api->ReleaseValue (inV);
    if (! rOk || outV == nullptr) return false;
    float* p = nullptr;
    OrtTensorTypeAndShapeInfo* info = nullptr;
    size_t count = 0;
    bool good = impl->check (api->GetTensorMutableData (outV, (void**) &p), err)
             && impl->check (api->GetTensorTypeAndShape (outV, &info), err)
             && impl->check (api->GetTensorShapeElementCount (info, &count), err);
    if (info != nullptr) api->ReleaseTensorTypeAndShapeInfo (info);
    if (good && p != nullptr && count > 0 && count < 100000) out.assign (p, p + count);
    else good = false;
    api->ReleaseValue (outV);
    for (auto v : out) if (! std::isfinite (v)) return false;
    return good;
}
#else
struct Embedder::Impl {};
Embedder::~Embedder() {}
bool Embedder::available() { tried = true; err = juce::String::fromUTF8 ("собрано без ONNX Runtime"); return false; }
bool Embedder::embed (const float*, int, double, std::vector<float>&) { return false; }
#endif
