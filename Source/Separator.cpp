#include "Separator.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include "model.hpp"
#include <mutex>
#include <stdexcept>

namespace
{
constexpr int kSr = 44100;
constexpr int kCore = (int) (6.0 * kSr);       // полезная часть куска
constexpr int kOv = (int) (0.75 * kSr);        // перекрытие с каждой стороны (кусок 7.5 с < 7.8 с сегмента Demucs)
constexpr int kGuitar = 4;                     // htdemucs_6s: drums, bass, other, vocals, guitar, piano

struct Aborted : std::runtime_error { Aborted() : std::runtime_error ("aborted") {} };

// модель грузится один раз на все копии плагина
std::mutex modelMutex;
std::unique_ptr<demucscpp::demucs_model> sharedModel;

const demucscpp::demucs_model* getModel (juce::String& err)
{
    std::lock_guard<std::mutex> lk (modelMutex);
    if (sharedModel != nullptr) return sharedModel.get();
    auto m = std::make_unique<demucscpp::demucs_model>();
    const auto f = Separator::modelFile();
    if (! f.existsAsFile()) { err = juce::String::fromUTF8 ("нет модели Demucs"); return nullptr; }
    if (! demucscpp::load_demucs_model (f.getFullPathName().toStdString(), m.get())) { err = juce::String::fromUTF8 ("модель Demucs не загрузилась"); return nullptr; }
    if (m->is_4sources) { err = juce::String::fromUTF8 ("нужна 6-дорожечная модель Demucs"); return nullptr; }
    sharedModel = std::move (m);
    return sharedModel.get();
}
}

struct Separator::Job
{
    std::atomic<bool> abort { false }, running { true }, ended { false };
    std::atomic<float> prog { 0.0f };
};

bool Separator::isRunning() const { return job != nullptr && job->running.load() && ! job->abort.load(); }
float Separator::progress() const { return job != nullptr ? job->prog.load() : 0.0f; }

juce::File Separator::modelFile()
{
    const auto name = "ggml-model-htdemucs-6s-f16.bin";
    auto f = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory()
                 .getParentDirectory().getChildFile ("Resources").getChildFile (name);
    if (f.existsAsFile()) return f;
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Guitar Match").getChildFile (name);
}

Separator::~Separator()
{
    cancel();
    for (auto& t : threads) if (t.second.joinable()) t.second.join();   // Demucs проверяет отмену часто, ждать недолго
}

void Separator::joinFinished()
{
    // подчищаем уже завершившиеся потоки (join мгновенный)
    for (auto it = threads.begin(); it != threads.end();)
    {
        if (it->first->ended.load()) { if (it->second.joinable()) it->second.join(); it = threads.erase (it); }
        else ++it;
    }
}

void Separator::cancel()
{
    if (job != nullptr) job->abort = true;
}

void Separator::start (std::vector<float> mono, double rate, Done done)
{
    cancel();
    joinFinished();
    auto j = std::make_shared<Job>();
    job = j;
    std::atomic<float>* progPtr = &j->prog;
    std::atomic<bool>* runPtr = &j->running;
    std::thread th ([j, mono = std::move (mono), rate, done, progPtr, runPtr]() mutable
    {
        std::vector<float> outMono;
        juce::String err;
        try
        {
            // в 44.1 кГц, не длиннее kMaxSec
            const double ratio = rate / (double) kSr;
            const int n = juce::jmin ((int) ((double) mono.size() / ratio) - 4, (int) (kMaxSec * kSr));
            if (n < kSr) throw std::runtime_error ("short");
            std::vector<float> x ((size_t) n);
            mono.resize (mono.size() + 8, 0.0f);
            juce::LagrangeInterpolator li;
            li.process (ratio, mono.data(), x.data(), n);

            const auto* model = getModel (err);
            if (model == nullptr) throw std::runtime_error ("model");

            const int chunks = juce::jmax (1, (n + kCore - 1) / kCore);
            std::vector<double> acc ((size_t) n, 0.0), wsum ((size_t) n, 0.0);
            std::mutex accMutex;
            std::atomic<int> next { 0 }, finished { 0 };
            const int threads = juce::jlimit (1, 3, juce::jmin (chunks, juce::SystemStats::getNumCpus() / 2));
            std::vector<std::string> errors;
            auto worker = [&]
            {
                try
                {
                    for (int c = next++; c < chunks; c = next++)
                    {
                        const int start = c * kCore - kOv;
                        const int len = kCore + 2 * kOv;
                        Eigen::MatrixXf seg = Eigen::MatrixXf::Zero (2, len);
                        for (int k = 0; k < len; ++k)
                        {
                            const int g = start + k;
                            const float v = g >= 0 && g < n ? x[(size_t) g] : 0.0f;
                            seg (0, k) = v;
                            seg (1, k) = v;
                        }
                        demucscpp::ProgressCallback cb = [&] (float p, const std::string&)
                        {
                            if (j->abort.load()) throw Aborted();
                            progPtr->store (juce::jmin (0.99f, ((float) finished.load() + juce::jlimit (0.0f, 1.0f, p)) / (float) chunks));
                        };
                        Eigen::Tensor3dXf y = demucscpp::demucs_inference (*model, seg, cb);
                        std::lock_guard<std::mutex> lk (accMutex);
                        for (int k = 0; k < len; ++k)
                        {
                            const int g = start + k;
                            if (g < 0 || g >= n) continue;
                            // плавные края кусков
                            const double w = juce::jmin (1.0, (double) (k + 1) / kOv, (double) (len - k) / kOv);
                            acc[(size_t) g] += w * 0.5 * ((double) y (kGuitar, 0, k) + (double) y (kGuitar, 1, k));
                            wsum[(size_t) g] += w;
                        }
                        ++finished;
                    }
                }
                catch (const Aborted&) { j->abort = true; }
                catch (const std::exception& e) { std::lock_guard<std::mutex> lk (accMutex); errors.push_back (e.what()); j->abort = true; }
            };
            std::vector<std::thread> pool;
            for (int t = 0; t < threads; ++t) pool.emplace_back (worker);
            for (auto& t : pool) t.join();
            if (! errors.empty()) throw std::runtime_error (errors[0]);
            if (j->abort.load()) throw Aborted();
            outMono.resize ((size_t) n);
            for (int i = 0; i < n; ++i) outMono[(size_t) i] = wsum[(size_t) i] > 0.0 ? (float) (acc[(size_t) i] / wsum[(size_t) i]) : 0.0f;
        }
        catch (const Aborted&) { err = "aborted"; }
        catch (const std::exception& e) { if (err.isEmpty()) err = juce::String::fromUTF8 ("Demucs: ") + e.what(); }
        catch (...) { err = "Demucs: ?"; }

        progPtr->store (1.0f);
        runPtr->store (false);
        if (j->abort.load() && err.isEmpty()) err = "aborted";
        juce::MessageManager::callAsync ([j, done, outMono = std::move (outMono), err]() mutable
        {
            if (err == "aborted" || j->abort.load()) return;    // отменено (или плагин закрыт) — результат не нужен
            if (done) done (std::move (outMono), (double) kSr, err);
        });
        j->ended = true;
    });
    threads.emplace_back (j, std::move (th));
}
