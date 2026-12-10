#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace gm { constexpr float kEmbScale = 4.0f; }   // расстояние = 4·(1 − cos), как раньше

// Папка с профилями NAM (.nam): каждый «прослушивается» твоей записью гитары (через выбранный кабинет),
// звук снимается нейросетью AFx-Rep и запоминается. Поиск похожих по звуку референса — по этим отпечаткам.
class CaptureLibrary
{
public:
    struct Entry { juce::String path; juce::int64 size = 0, mtime = 0; std::vector<float> emb, fp; bool bad = false; };
    struct Hit { int index; float dist; };

    ~CaptureLibrary();
    void setFolder (const juce::File& dir);
    juce::File folder() const { return dir; }
    void rescan();
    int fileCount() const { return files.size(); }
    int indexedCount() const;                       // сколько профилей уже с отпечатком
    // ключ = запись гитары + кабинет + режим сравнения; при смене ключа индекс строится заново
    static juce::String makeKey (const std::vector<float>& clip, double rate, const juce::String& cabKey, bool useEmb);
    bool upToDate (const juce::String& key) const;
    bool isBuilding() const { return job != nullptr && job->running.load(); }
    float progress() const { return job != nullptr ? job->prog.load() : 0.0f; }
    // done вызывается в потоке сообщений (err пуст — всё хорошо)
    void build (const juce::String& key, std::vector<float> clip, double rate, std::vector<float> ir, double irRate,
                bool useEmb, std::function<void (juce::String)> done);
    void cancel();
    std::vector<Hit> rank (const std::vector<float>& targetEmb, const std::vector<float>& targetFp, bool useEmb) const;
    const Entry& entry (int i) const { return entries[(size_t) i]; }
    int size() const { return (int) entries.size(); }
    static juce::String niceName (const juce::String& path);

private:
    struct Job { std::atomic<bool> abort { false }, running { true }; std::atomic<float> prog { 0.0f }; };
    juce::File dir;
    juce::Array<juce::File> files;
    std::vector<Entry> entries;
    juce::String cacheKey;
    std::shared_ptr<Job> job;
    std::vector<std::pair<std::shared_ptr<Job>, std::thread>> threads;
    juce::File cacheFile() const;
    void loadCache();
    void saveCache() const;
    void joinFinished();
};
