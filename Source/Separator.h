#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

// Выделение гитары из трека: Demucs v4 (htdemucs_6s, 6 дорожек, есть отдельная «guitar»)
// через demucs.cpp (C++ + Eigen, MIT). Работает в фоновом потоке, FL не блокирует.
// Модель: Contents/Resources/ggml-model-htdemucs-6s-f16.bin рядом с плагином (или AppData\Guitar Match).
class Separator
{
public:
    ~Separator();
    static juce::File modelFile();
    static bool modelAvailable() { return modelFile().existsAsFile(); }
    static constexpr double kMaxSec = 30.0;     // дольше не разделяем (время)

    using Done = std::function<void (std::vector<float> guitar, double rate, juce::String error)>;
    // mono — кусок трека; done вызывается в потоке сообщений
    void start (std::vector<float> mono, double rate, Done done);
    void cancel();                               // не ждёт: результат просто выбросится
    bool isRunning() const;
    float progress() const;

private:
    struct Job;
    std::shared_ptr<Job> job;
    std::vector<std::pair<std::shared_ptr<Job>, std::thread>> threads;   // отменённые дорабатывают в фоне, ждём их только в деструкторе
    void joinFinished();
};
