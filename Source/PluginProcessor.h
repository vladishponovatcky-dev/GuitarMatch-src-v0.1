#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "CaptureLibrary.h"
#include "NamMatch.h"
#include "Amp/NamChain.h"
#include "Separator.h"

// Guitar Match: эффект на гитарный канал FL. Внутри — Guitar Rig 6.
// Референс (трек) + запись твоей гитары → подбор ручек Guitar Rig.
class GuitarMatchProcessor : public juce::AudioProcessor
{
public:
    GuitarMatchProcessor();
    ~GuitarMatchProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Guitar Match"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- усилитель NAM ----
    CaptureLibrary lib;
    bool loadModel (const juce::File& f, juce::String& error);   // в живую цепочку; пустой файл — выключить
    void unloadModel();
    bool modelActive() const { return modelPath.isNotEmpty(); }
    juce::String modelName() const { return modelPath.isEmpty() ? juce::String() : CaptureLibrary::niceName (modelPath); }
    juce::String currentModelPath() const { return modelPath; }
    gm::ToneKnobs knobs() const { return curKnobs; }
    void setKnobs (const gm::ToneKnobs& k);
    NamMatch::Choice currentChoice() const { return { modelPath, curKnobs }; }
    void applyChoice (const NamMatch::Choice& c);
    void setLibraryFolder (const juce::File& dir);
    // кабинеты (IR .wav): папки Документы\Guitar Match\Cabs и <библиотека>\Cabs
    juce::Array<juce::File> cabFiles() const;
    int cabIndex() const { return cabSel; }                       // -1 — без кабинета
    void setCab (int index);
    void cabData (std::vector<float>& ir, double& rate, juce::String& key) const;
    bool startMatch (juce::String tunePath, juce::String& error);

    // ---- референс (поток сообщений) ----
    bool loadReference (const juce::File& f, juce::String& error);
    const std::vector<float>& refAudio() const { return ref; }
    double refRate() const { return refSr; }
    juce::File refFile() const { return refPath; }
    void setSelection (double a, double b);              // секунды
    double selStart() const { return selA; }
    double selEnd() const { return selB; }
    const std::vector<float>& refPrint() const { return refFp; }
    std::vector<float> refSelection() const;              // выделенный кусок (копия)
    int refGainClass() const { return refClass; }
    // выделение гитары из референса (Demucs)
    Separator sep;
    bool stemWanted() const { return useStem; }
    void setStemWanted (bool on);
    bool stemReady() const { return stemOk; }               // гитара для текущего выделения готова
    bool separating() const { return sep.isRunning(); }
    juce::String stemError() const { return stemErr; }
    void setPreview (bool on);
    bool isPreviewing() const { return previewing.load(); }
    double previewSeconds() const { return previewPos.load() / juce::jmax (1.0, refSr); }

    // ---- твоя гитара ----
    static constexpr double kMaxRecSec = 30.0;
    void startRecording();
    void stopRecording();                                 // сохраняет запись в AppData
    bool isRecording() const { return recording.load(); }
    double recordedSeconds() const { return recLen.load() / juce::jmax (1.0, hostSr); }
    bool loadGuitar (const juce::File& f, juce::String& error);
    const std::vector<float>& guitarAudio() const { return di; }
    double guitarRate() const { return diSr; }
    const std::vector<float>& guitarPrint() const { return diFp; }
    float inputLevel() const { return inLevel.load(); }

    // ---- подбор ----
    NamMatch match { lib };
    double sampleRate() const { return hostSr; }
    std::function<void()> onChanged;                      // окно обновит всё

    juce::AudioFormatManager formats;
    void rescanCabs();
    float matchTarget = 85.0f;                            // ручка «ЦЕЛЬ», %

private:
    double hostSr = 44100.0;
    int blockSize = 512;

    std::vector<float> ref;
    double refSr = 44100.0;
    juce::File refPath;
    double selA = 0.0, selB = 0.0;
    std::vector<float> refFp;
    std::vector<float> stem;          // гитара из выделенного куска (частота refSr), начиная с selA
    bool stemOk = false, useStem = true;
    juce::String stemErr;
    void startSeparation();

    std::unique_ptr<gm::NamChain> live;
    juce::SpinLock chainLock;
    juce::String modelPath;
    gm::ToneKnobs curKnobs;
    juce::Array<juce::File> cabList;
    int cabSel = -1;
    std::vector<float> cabIr;
    double cabRate = 48000.0;
    std::vector<float> mono;
    void buildLive (const juce::String& path, juce::String& error);
    int refClass = -1;
    juce::SpinLock refLock;
    std::atomic<bool> previewing { false };
    std::atomic<double> previewPos { 0.0 };

    std::vector<float> recBuf;
    std::atomic<int> recLen { 0 };
    std::atomic<bool> recording { false };
    std::vector<float> di;
    double diSr = 44100.0;
    std::vector<float> diFp;
    std::atomic<float> inLevel { 0.0f };

    void analyseReference();
    void analyseGuitar();
    juce::File guitarFile() const;
    bool readMono (const juce::File& f, std::vector<float>& out, double& rate, double maxSec, juce::String& error);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GuitarMatchProcessor)
};
