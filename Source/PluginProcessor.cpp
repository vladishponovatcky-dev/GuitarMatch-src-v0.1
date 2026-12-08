#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace { juce::String u (const char* s) { return juce::String::fromUTF8 (s); } }

GuitarMatchProcessor::GuitarMatchProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    formats.registerBasicFormats();
    rig.onChanged = [this]
    {
        setLatencySamples (rig.latency());
        if (onChanged) onChanged();
    };
    match.onUpdate = [this] { if (onChanged) onChanged(); };
    // последняя запись гитары
    juce::String err;
    if (guitarFile().existsAsFile()) loadGuitar (guitarFile(), err);
}

GuitarMatchProcessor::~GuitarMatchProcessor()
{
    match.cancel();
}

bool GuitarMatchProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet(), in = l.getMainInputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()) return false;
    return in == out || in == juce::AudioChannelSet::mono();
}

void GuitarMatchProcessor::prepareToPlay (double sr, int bs)
{
    hostSr = sr;
    blockSize = bs;
    rig.prepare (sr, bs);
    setLatencySamples (rig.latency());
    if (recBuf.size() != (size_t) (kMaxRecSec * sr))
    {
        recording = false;
        recBuf.assign ((size_t) (kMaxRecSec * sr), 0.0f);
        recLen = 0;
    }
}

void GuitarMatchProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals nd;
    const int n = buffer.getNumSamples();
    const int ins = getTotalNumInputChannels();
    for (int ch = ins; ch < buffer.getNumChannels(); ++ch) buffer.clear (ch, 0, n);
    if (ins == 1 && buffer.getNumChannels() > 1) buffer.copyFrom (1, 0, buffer, 0, 0, n);

    // уровень входа и запись чистой гитары (до Guitar Rig)
    float pk = 0.0f;
    const int chs = juce::jmax (1, juce::jmin (2, buffer.getNumChannels()));
    for (int i = 0; i < n; ++i)
    {
        float v = 0.0f;
        for (int ch = 0; ch < chs; ++ch) v += buffer.getSample (ch, i);
        v /= (float) chs;
        pk = juce::jmax (pk, std::abs (v));
        if (recording.load())
        {
            const int pos = recLen.load();
            if (pos < (int) recBuf.size()) { recBuf[(size_t) pos] = v; recLen = pos + 1; }
            else recording = false;
        }
    }
    inLevel = juce::jmax (pk, inLevel.load() * 0.9f);

    rig.process (buffer, n, getPlayHead());

    // прослушивание референса: вместо гитары звучит выделенный кусок трека
    if (previewing.load())
    {
        juce::SpinLock::ScopedTryLockType sl (refLock);
        if (sl.isLocked() && ! ref.empty())
        {
            const double step = refSr / hostSr;
            double pos = previewPos.load();
            const double end = juce::jlimit (0.0, (double) ref.size() - 1.0, selB * refSr);
            for (int i = 0; i < n; ++i)
            {
                if (pos >= end) pos = selA * refSr;   // по кругу
                const int k = (int) pos;
                const float fr = (float) (pos - k);
                const float v = ref[(size_t) k] + fr * (ref[(size_t) juce::jmin (k + 1, (int) ref.size() - 1)] - ref[(size_t) k]);
                for (int ch = 0; ch < buffer.getNumChannels(); ++ch) buffer.setSample (ch, i, v);
                pos += step;
            }
            previewPos = pos;
        }
    }
}

// ---------------- Guitar Rig ----------------
void GuitarMatchProcessor::loadRig (const juce::PluginDescription& d, std::function<void (const juce::String&)> done)
{
    match.cancel();
    rig.load (d, std::move (done));
}

// ---------------- чтение файлов ----------------
bool GuitarMatchProcessor::readMono (const juce::File& f, std::vector<float>& out, double& rate, double maxSec, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
    if (r == nullptr) { error = u ("Не могу прочитать файл (нужен wav, mp3, flac, aiff или ogg)"); return false; }
    rate = r->sampleRate > 0 ? r->sampleRate : 44100.0;
    const auto len = (int) juce::jmin<juce::int64> (r->lengthInSamples, (juce::int64) (maxSec * rate));
    if (len < (int) (0.5 * rate)) { error = u ("Файл слишком короткий"); return false; }
    juce::AudioBuffer<float> b ((int) juce::jmax (1u, r->numChannels), len);
    r->read (&b, 0, len, 0, true, true);
    out.assign ((size_t) len, 0.0f);
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = 0; i < len; ++i) out[(size_t) i] += b.getSample (ch, i) / (float) b.getNumChannels();
    return true;
}

// ---------------- референс ----------------
bool GuitarMatchProcessor::loadReference (const juce::File& f, juce::String& error)
{
    std::vector<float> x;
    double rate = 44100.0;
    if (! readMono (f, x, rate, 15.0 * 60.0, error)) return false;
    previewing = false;
    {
        const juce::SpinLock::ScopedLockType sl (refLock);
        ref = std::move (x);
        refSr = rate;
        selA = 0.0;
        selB = (double) ref.size() / refSr;
    }
    refPath = f;
    analyseReference();
    return true;
}

void GuitarMatchProcessor::setSelection (double a, double b)
{
    const double len = ref.empty() ? 0.0 : (double) ref.size() / refSr;
    if (a > b) std::swap (a, b);
    a = juce::jlimit (0.0, len, a);
    b = juce::jlimit (0.0, len, b);
    if (b - a < 0.5) b = juce::jmin (len, a + 0.5);
    {
        const juce::SpinLock::ScopedLockType sl (refLock);
        selA = a; selB = b;
        previewPos = selA * refSr;
    }
    analyseReference();
}

std::vector<float> GuitarMatchProcessor::refSelection() const
{
    if (ref.empty()) return {};
    const int a = juce::jlimit (0, (int) ref.size(), (int) (selA * refSr));
    const int b = juce::jlimit (a, (int) ref.size(), (int) (selB * refSr));
    return std::vector<float> (ref.begin() + a, ref.begin() + b);
}

void GuitarMatchProcessor::analyseReference()
{
    refFp.clear();
    refClass = -1;
    if (! ref.empty())
    {
        const int a = (int) (selA * refSr), b = juce::jmin ((int) ref.size(), (int) (selB * refSr));
        if (b > a) refFp = gm::toneFingerprint (ref.data() + a, b - a, refSr);
        if (! refFp.empty()) refClass = gm::gainClass (refFp);
    }
    if (onChanged) onChanged();
}

void GuitarMatchProcessor::setPreview (bool on)
{
    if (on && ref.empty()) return;
    if (on) previewPos = selA * refSr;
    previewing = on;
}

// ---------------- твоя гитара ----------------
juce::File GuitarMatchProcessor::guitarFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("Guitar Match").getChildFile ("last_guitar.wav");
}

void GuitarMatchProcessor::startRecording()
{
    recLen = 0;
    recording = true;
}

void GuitarMatchProcessor::stopRecording()
{
    recording = false;
    const int len = recLen.load();
    if (len < (int) (0.5 * hostSr)) { if (onChanged) onChanged(); return; }
    di.assign (recBuf.begin(), recBuf.begin() + len);
    diSr = hostSr;
    // сохраняем, чтобы не записывать заново после перезапуска FL
    auto f = guitarFile();
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::FileOutputStream os (f);
    if (os.openedOk())
    {
        // WAV 32-bit float, моно (пишем сами: проще, чем API писателей JUCE)
        const auto bytes = (juce::uint32) (di.size() * 4);
        os.write ("RIFF", 4); os.writeInt ((int) (36 + bytes)); os.write ("WAVE", 4);
        os.write ("fmt ", 4); os.writeInt (16); os.writeShort (3); os.writeShort (1);
        os.writeInt ((int) diSr); os.writeInt ((int) diSr * 4); os.writeShort (4); os.writeShort (32);
        os.write ("data", 4); os.writeInt ((int) bytes);
        for (auto v : di) os.writeFloat (v);
    }
    analyseGuitar();
}

bool GuitarMatchProcessor::loadGuitar (const juce::File& f, juce::String& error)
{
    std::vector<float> x;
    double rate = 44100.0;
    if (! readMono (f, x, rate, kMaxRecSec, error)) return false;
    di = std::move (x);
    diSr = rate;
    analyseGuitar();
    return true;
}

void GuitarMatchProcessor::analyseGuitar()
{
    diFp = gm::toneFingerprint (di.data(), (int) di.size(), diSr);
    if (onChanged) onChanged();
}

// ---------------- состояние проекта ----------------
void GuitarMatchProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement x ("GUITARMATCH");
    x.setAttribute ("version", 1);
    x.setAttribute ("ref", refPath.getFullPathName());
    x.setAttribute ("selA", selA);
    x.setAttribute ("selB", selB);
    if (auto e = rig.saveState ("RIG")) x.addChildElement (e.release());
    copyXmlToBinary (x, dest);
}

void GuitarMatchProcessor::setStateInformation (const void* data, int size)
{
    auto x = getXmlFromBinary (data, size);
    if (x == nullptr || ! x->hasTagName ("GUITARMATCH")) return;
    if (auto* e = x->getChildByName ("RIG")) rig.restoreState (*e);
    const juce::File f (x->getStringAttribute ("ref"));
    const double a = x->getDoubleAttribute ("selA"), b = x->getDoubleAttribute ("selB");
    auto loadRef = [this, f, a, b]
    {
        juce::String err;
        if (f.existsAsFile() && loadReference (f, err) && b > a) setSelection (a, b);
    };
    if (juce::MessageManager::getInstance()->isThisTheMessageThread()) loadRef();
    else juce::MessageManager::callAsync (loadRef);
}

juce::AudioProcessorEditor* GuitarMatchProcessor::createEditor() { return new GuitarMatchEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new GuitarMatchProcessor(); }
