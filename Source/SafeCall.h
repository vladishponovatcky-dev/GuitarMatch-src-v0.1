#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

// Вызовы чужого плагина с перехватом аварии (Windows SEH): если плагин сбойнёт,
// подбор остановится, а FL продолжит работать. Без объектов с деструкторами внутри __try.
namespace safe
{
#if JUCE_WINDOWS && defined (_MSC_VER)
inline bool process (juce::AudioPluginInstance* p, juce::AudioBuffer<float>* b, juce::MidiBuffer* m)
{
    __try { p->processBlock (*b, *m); return true; }
    __except (1) { return false; }
}
inline bool setValue (juce::AudioProcessorParameter* p, float v)
{
    __try { p->setValue (v); return true; }
    __except (1) { return false; }
}
inline bool setProgram (juce::AudioPluginInstance* p, int i)
{
    __try { p->setCurrentProgram (i); return true; }
    __except (1) { return false; }
}
#else
inline bool process (juce::AudioPluginInstance* p, juce::AudioBuffer<float>* b, juce::MidiBuffer* m) { p->processBlock (*b, *m); return true; }
inline bool setValue (juce::AudioProcessorParameter* p, float v) { p->setValue (v); return true; }
inline bool setProgram (juce::AudioPluginInstance* p, int i) { p->setCurrentProgram (i); return true; }
#endif
}
