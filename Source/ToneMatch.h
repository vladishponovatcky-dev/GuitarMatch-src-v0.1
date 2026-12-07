#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Core/Tone.h"
#include "FxHost.h"

// «ИИ-агент» подбора: копия Guitar Rig, через неё прогоняется запись твоей гитары,
// ручки крутятся, пока отпечаток не станет похож на референс. Живой Guitar Rig не трогается до конца.
// Работает в потоке сообщений маленькими кусочками (таймер): так безопаснее для чужого плагина.
class ToneMatch : private juce::Timer
{
public:
    ~ToneMatch() override;

    bool start (FxSlot& slot, const std::vector<float>& guitar, double rate, const std::vector<float>& targetFp, juce::String& error);
    void cancel();
    bool isRunning() const { return worker != nullptr; }
    float progress() const;
    float bestSimilarity() const { return bestSim; }
    float startSimilarity() const { return startSim; }
    bool canUndo() const { return undoState.getSize() > 0; }
    void undo (FxSlot& slot);
    juce::String status() const { return statusText; }
    juce::StringArray tunedNames() const { return names; }
    std::function<void()> onUpdate;

    // офлайн-прогон моно-записи через копию эффекта, результат моно
    static std::vector<float> render (juce::AudioPluginInstance& inst, const std::vector<float>& x, double rate);

private:
    enum class Phase { Sense, Search };
    void timerCallback() override;
    void finishSense();
    void finish (bool ok, const juce::String& msg = {});

    std::unique_ptr<juce::AudioPluginInstance> worker;
    FxSlot* slot = nullptr;
    Phase phase = Phase::Sense;
    gm::Matcher matcher;
    std::vector<float> target, senseClip, searchClip, baseFp;
    double rate = 44100.0;
    juce::Array<int> candidates, params;
    std::vector<float> sens;
    int senseIdx = 0;
    float bestSim = 0.0f, startSim = 0.0f;
    juce::String statusText;
    juce::StringArray names;
    juce::MemoryBlock undoState;
};
