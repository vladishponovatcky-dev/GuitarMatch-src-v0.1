// Скриншот окна для проверки дизайна (Linux CI): GuitarMatchShot <папка>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

static void writeWav (const juce::File& f, const std::vector<float>& x, int sr)
{
    f.deleteFile();
    juce::FileOutputStream os (f);
    const auto bytes = (juce::uint32) (x.size() * 4);
    os.write ("RIFF", 4); os.writeInt ((int) (36 + bytes)); os.write ("WAVE", 4);
    os.write ("fmt ", 4); os.writeInt (16); os.writeShort (3); os.writeShort (1);
    os.writeInt (sr); os.writeInt (sr * 4); os.writeShort (4); os.writeShort (32);
    os.write ("data", 4); os.writeInt ((int) bytes);
    for (auto v : x) os.writeFloat (v);
}

static std::vector<float> riff (int sr, float sec, float drive)
{
    std::vector<float> x ((size_t) (sr * sec));
    const float notes[] = { 82.4f, 110.0f, 146.8f, 98.0f };
    for (size_t i = 0; i < x.size(); ++i)
    {
        const float t = (float) i / sr;
        const int k = (int) (t / 0.5f) % 4;
        const float tn = std::fmod (t, 0.5f);
        float s = 0.0f;
        for (int h = 1; h < 8; ++h) s += std::sin (6.2832f * notes[k] * h * t) / h;
        s *= std::exp (-tn * 4.0f) * (0.6f + 0.4f * std::sin (t * 0.7f));
        x[i] = std::tanh (s * drive) * 0.5f;
    }
    return x;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::File dir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    dir.createDirectory();
    auto proc = std::make_unique<GuitarMatchProcessor>();
    proc->setPlayConfigDetails (2, 2, 44100.0, 512);
    proc->prepareToPlay (44100.0, 512);
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc->createEditor());
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::PNGImageFormat png;
        juce::FileOutputStream os (dir.getChildFile ("shot-empty.png"));
        os.setPosition (0); os.truncate();
        png.writeImageToStream (img, os);
    }
    const auto refF = dir.getChildFile ("ref.wav"), diF = dir.getChildFile ("di.wav");
    writeWav (refF, riff (44100, 40.0f, 6.0f), 44100);
    writeWav (diF, riff (44100, 12.0f, 1.0f), 44100);
    juce::String err;
    proc->loadReference (refF, err);
    proc->setSelection (8.0, 19.5);
    proc->loadGuitar (diF, err);
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc->createEditor());
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::PNGImageFormat png;
        juce::FileOutputStream os (dir.getChildFile ("shot-loaded.png"));
        os.setPosition (0); os.truncate();
        png.writeImageToStream (img, os);
    }
    proc.reset();
    return 0;
}
