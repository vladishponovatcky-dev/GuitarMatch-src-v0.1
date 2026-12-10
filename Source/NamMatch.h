#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "CaptureLibrary.h"
#include "Core/Tone.h"
#include "Amp/NamChain.h"
#include <atomic>
#include <memory>
#include <thread>

// «ИИ-агент» подбора на движке NAM:
//  1) индекс: каждый профиль в папке прослушан твоей записью (если ещё нет);
//  2) поиск: нейросеть AFx-Rep сравнивает гитару референса с каждым профилем — 10 ближайших;
//  3) доводка: у выбранного профиля подбираются гейн и три полосы эквалайзера, с самопроверкой на другом куске записи.
class NamMatch
{
public:
    struct Choice { juce::String path; gm::ToneKnobs knobs; };
    struct HitInfo { juce::String path, name; float sim = 0.0f; };
    struct Input
    {
        std::vector<float> guitar, refSlice, targetFp, ir;
        double rate = 44100.0, refRate = 44100.0, irRate = 48000.0;
        juce::String cabKey;
        juce::String tunePath;      // пусто — доводить лучший из найденных
        float target = 85.0f;
    };

    explicit NamMatch (CaptureLibrary& l) : lib (l) {}
    ~NamMatch();

    std::function<void()> onUpdate;
    std::function<Choice()> currentChoice;                     // что звучит сейчас
    std::function<void (const Choice&)> applyChoice;           // включить профиль и ручки

    bool start (const Input& in, juce::String& error);
    void cancel();
    bool isRunning() const { return running.load(); }
    float progress() const;
    float bestSimilarity() const { return bestSim; }
    float startSimilarity() const { return startSim; }
    bool usingNeural() const { return useEmb; }
    bool canUndo() const { return haveBefore; }
    void undo();
    void toggleAB();
    bool showingBefore() const { return abBefore; }
    juce::String status() const { return statusText; }
    juce::String notice() const { return noticeText; }
    const std::vector<HitInfo>& hits() const { return hitList; }
    juce::String tunedLabel() const { return tunedText; }

private:
    struct Job { std::atomic<bool> abort { false }; };
    CaptureLibrary& lib;
    std::shared_ptr<Job> job;
    std::thread th;
    std::atomic<bool> running { false };
    std::atomic<float> prog { 0.0f };
    std::atomic<int> stage { 0 };            // 0 индекс, 1 поиск, 2 доводка
    std::atomic<int> attemptNo { 0 };
    bool useEmb = false, haveBefore = false, abBefore = false;
    float bestSim = 0.0f, startSim = 0.0f;
    juce::String statusText, noticeText, tunedText;
    Choice before, after;
    std::vector<HitInfo> hitList;
    Input in;
    juce::String key;
    void afterIndex();
    void setStatus (const juce::String& s) { statusText = s; if (onUpdate) onUpdate(); }
    void joinThread();
};
