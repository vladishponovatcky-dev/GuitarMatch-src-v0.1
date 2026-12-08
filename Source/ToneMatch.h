#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Core/Tone.h"
#include "FxHost.h"

// «ИИ-агент» подбора: копия усилителя (Guitar Rig, Archetype...), через неё прогоняется запись твоей гитары,
// ручки крутятся, пока отпечаток не станет похож на референс. Живой плагин не трогается до конца.
// Работает в потоке сообщений маленькими кусочками (таймер): так безопаснее для чужого плагина.
//
// Защита от падений:
//  - трогаем только плавные ручки (не переключатели моделей, кабинетов, микрофонов);
//  - перед каждой пробой пишем «pending.txt»: если FL упадёт, при следующем подборе эти ручки
//    попадут в исключения этого плагина (skip\<плагин>.txt) и больше трогаться не будут;
//  - на Windows сбой внутри плагина перехватывается (SafeCall.h): подбор останавливается, FL живёт.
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
    // сравнение: переключить живой плагин между «было» и «стало»
    void toggleAB (FxSlot& slot);
    bool showingBefore() const { return abBefore; }
    juce::String status() const { return statusText; }
    juce::String notice() const { return noticeText; }   // сообщение о прошлом падении и т.п.
    juce::StringArray tunedNames() const { return names; }
    std::function<void()> onUpdate;

    // офлайн-прогон моно-записи через копию эффекта; false — плагин сбойнул
    static bool render (juce::AudioPluginInstance& inst, const std::vector<float>& x, double rate, std::vector<float>& out);

private:
    enum class Phase { Programs, Sense, Search };
    void timerCallback() override;
    void finishPrograms();
    void finishSense();
    void finish (bool ok, const juce::String& msg = {});
    void crashed (const juce::StringArray& suspects);

    // исключения и отметка «пробую ручку»
    static juce::File dataDir();
    juce::File skipFile() const;
    juce::StringArray loadSkip() const;
    void addSkip (const juce::StringArray& paramNames) const;
    void markPending (const juce::StringArray& paramNames) const;
    void clearPending() const;
    void absorbPending();
    void log (const juce::String& line) const;

    std::unique_ptr<juce::AudioPluginInstance> worker;
    FxSlot* slot = nullptr;
    juce::String pluginName;
    Phase phase = Phase::Sense;
    gm::Matcher matcher;
    std::vector<float> target, senseClip, searchClip, baseFp, lastCand, initVals;
    double rate = 44100.0;
    juce::Array<int> candidates, params;
    std::vector<float> sens;
    int senseIdx = 0;
    int progIdx = 0, numProgs = 0, startProg = -1, bestProg = -1;
    float bestProgDist = 1e9f;
    float bestSim = 0.0f, startSim = 0.0f;
    juce::String statusText, noticeText;
    juce::StringArray names;
    juce::MemoryBlock undoState, resultState;
    bool abBefore = false;
};
