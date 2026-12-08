#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <functional>

// Загрузка эффекта (Guitar Rig 6) внутрь Guitar Match. Основа — SynthHost из Voice Synth.

// Общий список установленных VST3 (один на все копии плагина), сохраняется в файл.
class FxLibrary : private juce::Timer, public juce::DeletedAtShutdown
{
public:
    static FxLibrary& get();
    juce::AudioPluginFormatManager& formats() { return fm; }
    juce::Array<juce::PluginDescription> effects() const;      // эффекты, без наших плагинов
    bool findAmp (juce::PluginDescription& out) const;           // Guitar Rig, иначе Archetype
    static int ampScore (const juce::PluginDescription& d);       // >0 — симулятор усилителя
    bool isScanning() const { return scanner != nullptr; }
    float progress() const { return scanProgress; }
    juce::String currentFile() const { return scanningName; }
    void startScan (std::function<void()> onDone);
    ~FxLibrary() override;

private:
    FxLibrary();
    static FxLibrary* instance;
    juce::AudioPluginFormatManager fm;
    juce::KnownPluginList list;
    std::unique_ptr<juce::PluginDirectoryScanner> scanner;
    std::vector<std::function<void()>> doneCallbacks;
    float scanProgress = 0.0f;
    juce::String scanningName;
    juce::File listFile() const;
    juce::File pedalFile() const;
    void save();
    void timerCallback() override;
};

// Слот с одним эффектом: звук канала проходит через него
class FxSlot
{
public:
    ~FxSlot();
    void prepare (double sampleRate, int blockSize);
    bool isActive() const { return active.load(); }
    void process (juce::AudioBuffer<float>& io, int numSamples, juce::AudioPlayHead* head); // аудиопоток, на месте

    void load (const juce::PluginDescription& d, std::function<void (const juce::String& error)> done);
    void unload();
    juce::String getName() const { return name; }
    juce::AudioPluginInstance* getInstance() { return inst.get(); }
    juce::PluginDescription getDescription() const { return desc; }
    int latency() const { return lat.load(); }
    std::unique_ptr<juce::XmlElement> saveState (const juce::String& tag);
    void restoreState (const juce::XmlElement& e);
    void setState (const juce::MemoryBlock& mb);
    void getState (juce::MemoryBlock& mb);
    std::function<void()> onChanged;
    std::function<void()> beforeUnload;

private:
    juce::CriticalSection lock;
    std::unique_ptr<juce::AudioPluginInstance> inst;
    juce::AudioBuffer<float> tmp;
    juce::MidiBuffer midi;
    std::atomic<bool> active { false };
    std::atomic<int> lat { 0 };
    double sr = 44100.0;
    int bs = 512;
    juce::String name;
    juce::PluginDescription desc;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    void install (std::unique_ptr<juce::AudioPluginInstance> p, const juce::MemoryBlock* state, const juce::PluginDescription* d = nullptr);
};

// Окно Guitar Rig
class FxWindow : public juce::DocumentWindow
{
public:
    FxWindow (juce::AudioPluginInstance& p, std::function<void()> onClose);
    void closeButtonPressed() override { if (closeFn) closeFn(); }
private:
    std::function<void()> closeFn;
};
