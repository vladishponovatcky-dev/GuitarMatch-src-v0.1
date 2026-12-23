#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace { juce::String u (const char* s) { return juce::String::fromUTF8 (s); } }

GuitarMatchProcessor::GuitarMatchProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    formats.registerBasicFormats();
    match.onUpdate = [this] { if (onChanged) onChanged(); };
    match.currentChoice = [this] { return currentChoice(); };
    match.applyChoice = [this] (const NamMatch::Choice& c) { applyChoice (c); };
    setLibraryFolder (juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Guitar Match").getChildFile ("Captures"));
    // последняя запись гитары
    juce::String err;
    if (guitarFile().existsAsFile()) loadGuitar (guitarFile(), err);
}

GuitarMatchProcessor::~GuitarMatchProcessor()
{
    match.cancel();
    sep.cancel();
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
    mono.assign ((size_t) bs + 64, 0.0f);
    {
        const juce::SpinLock::ScopedLockType sl (chainLock);
        if (live != nullptr) live->prepare (sr, bs);
    }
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

    // уровень входа и запись чистой гитары (до усилителя)
    float pk = 0.0f;
    const int chs = juce::jmax (1, juce::jmin (2, buffer.getNumChannels()));
    if ((int) mono.size() < n) mono.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        float v = 0.0f;
        for (int ch = 0; ch < chs; ++ch) v += buffer.getSample (ch, i);
        v /= (float) chs;
        mono[(size_t) i] = v;
        pk = juce::jmax (pk, std::abs (v));
        if (recording.load())
        {
            const int pos = recLen.load();
            if (pos < (int) recBuf.size()) { recBuf[(size_t) pos] = v; recLen = pos + 1; }
            else recording = false;
        }
    }
    inLevel = juce::jmax (pk, inLevel.load() * 0.9f);

    {
        const juce::SpinLock::ScopedTryLockType sl (chainLock);
        if (sl.isLocked() && live != nullptr && live->loaded())
        {
            live->process (mono.data(), n);
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) buffer.copyFrom (ch, 0, mono.data(), n);
        }
    }

    // прослушивание референса: вместо гитары звучит выделенный кусок трека
    if (previewing.load())
    {
        juce::SpinLock::ScopedTryLockType sl (refLock);
        if (sl.isLocked() && ! ref.empty())
        {
            // готова гитара из трека — звучит она, иначе весь трек
            const bool st = useStem && stemOk && ! stem.empty();
            const auto& src = st ? stem : ref;
            const double off = st ? selA * refSr : 0.0;
            const double step = refSr / hostSr;
            double pos = previewPos.load();
            const double end = juce::jlimit (0.0, (double) ref.size() - 1.0,
                                             st ? juce::jmin (selB * refSr, off + (double) stem.size() - 1.0) : selB * refSr);
            for (int i = 0; i < n; ++i)
            {
                if (pos >= end) pos = selA * refSr;   // по кругу
                const int k = juce::jlimit (0, (int) src.size() - 1, (int) (pos - off));
                const float fr = (float) (pos - off - std::floor (pos - off));
                const float v = src[(size_t) k] + fr * (src[(size_t) juce::jmin (k + 1, (int) src.size() - 1)] - src[(size_t) k]);
                for (int ch = 0; ch < buffer.getNumChannels(); ++ch) buffer.setSample (ch, i, v);
                pos += step;
            }
            previewPos = pos;
        }
    }
}

// ---------------- усилитель NAM ----------------
void GuitarMatchProcessor::buildLive (const juce::String& path, juce::String& error)
{
    auto c = std::make_unique<gm::NamChain>();
    std::string err;
    if (! c->load (path.toStdString(), err)) { error = u ("Профиль не открылся: ") + juce::String (err); return; }
    c->setCab (cabIr, cabRate);
    c->setKnobs (curKnobs);
    c->prepare (hostSr, juce::jmax (64, blockSize));
    {
        const juce::SpinLock::ScopedLockType sl (chainLock);
        std::swap (live, c);
    }
    modelPath = path;   // старая цепочка c удаляется вне блокировки
}

bool GuitarMatchProcessor::loadModel (const juce::File& f, juce::String& error)
{
    if (! f.existsAsFile()) { unloadModel(); return false; }
    juce::String e;
    buildLive (f.getFullPathName(), e);
    if (e.isNotEmpty()) { error = e; return false; }
    if (onChanged) onChanged();
    return true;
}

void GuitarMatchProcessor::unloadModel()
{
    std::unique_ptr<gm::NamChain> old;
    {
        const juce::SpinLock::ScopedLockType sl (chainLock);
        std::swap (live, old);
    }
    modelPath.clear();
    if (onChanged) onChanged();
}

void GuitarMatchProcessor::setKnobs (const gm::ToneKnobs& k)
{
    curKnobs = k;
    const juce::SpinLock::ScopedLockType sl (chainLock);
    if (live != nullptr) live->setKnobs (k);
}

void GuitarMatchProcessor::applyChoice (const NamMatch::Choice& c)
{
    curKnobs = c.knobs;
    if (c.path.isEmpty()) { unloadModel(); return; }
    juce::String e;
    if (c.path != modelPath) buildLive (c.path, e);
    else setKnobs (c.knobs);
    if (onChanged) onChanged();
}

juce::Array<juce::File> GuitarMatchProcessor::cabFiles() const { return cabList; }

void GuitarMatchProcessor::rescanCabs()
{
    cabList.clear();
    const auto docs = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Guitar Match").getChildFile ("Cabs");
    docs.createDirectory();
    for (auto d : { docs, lib.folder().getChildFile ("Cabs") })
        if (d.isDirectory())
            for (auto& f : d.findChildFiles (juce::File::findFiles, true, "*.wav"))
                cabList.addIfNotAlreadyThere (f);
}

void GuitarMatchProcessor::setLibraryFolder (const juce::File& dir)
{
    match.cancel();
    dir.createDirectory();
    lib.setFolder (dir);
    rescanCabs();
    if (cabSel >= cabList.size()) cabSel = -1;
    if (onChanged) onChanged();
}

void GuitarMatchProcessor::setCab (int index)
{
    cabSel = (index >= 0 && index < cabList.size()) ? index : -1;
    cabIr.clear();
    if (cabSel >= 0)
    {
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (cabList[cabSel]));
        if (r != nullptr && r->lengthInSamples > 16)
        {
            cabRate = r->sampleRate > 0 ? r->sampleRate : 48000.0;
            const int len = (int) juce::jmin<juce::int64> (r->lengthInSamples, (juce::int64) (0.5 * cabRate));
            juce::AudioBuffer<float> b ((int) juce::jmax (1u, r->numChannels), len);
            r->read (&b, 0, len, 0, true, true);
            cabIr.assign ((size_t) len, 0.0f);
            for (int i = 0; i < len; ++i) cabIr[(size_t) i] = b.getSample (0, i);
        }
    }
    match.cancel();
    const juce::SpinLock::ScopedLockType sl (chainLock);
    if (live != nullptr) { live->setCab (cabIr, cabRate); live->reset(); }
    if (onChanged) onChanged();
}

void GuitarMatchProcessor::cabData (std::vector<float>& ir, double& rate, juce::String& key) const
{
    ir = cabIr;
    rate = cabRate;
    key = cabSel >= 0 ? cabList[cabSel].getFullPathName() + "#" + juce::String (cabList[cabSel].getSize()) : juce::String ("-");
}

bool GuitarMatchProcessor::startMatch (juce::String tunePath, juce::String& error)
{
    NamMatch::Input in;
    in.guitar = di;
    in.rate = diSr;
    in.refSlice = refSelection();
    in.refRate = refSr;
    in.targetFp = refFp;
    cabData (in.ir, in.irRate, in.cabKey);
    in.tunePath = tunePath;
    in.target = matchTarget;
    return match.start (in, error);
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
    startSeparation();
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
        stemOk = false;
    }
    analyseReference();
    startSeparation();
}

std::vector<float> GuitarMatchProcessor::refSelection() const
{
    if (ref.empty()) return {};
    if (useStem && stemOk && ! stem.empty()) return stem;
    const int a = juce::jlimit (0, (int) ref.size(), (int) (selA * refSr));
    const int b = juce::jlimit (a, (int) ref.size(), (int) (selB * refSr));
    return std::vector<float> (ref.begin() + a, ref.begin() + b);
}

void GuitarMatchProcessor::analyseReference()
{
    refFp.clear();
    refClass = -1;
    if (useStem && stemOk && ! stem.empty())
        refFp = gm::toneFingerprint (stem.data(), (int) stem.size(), refSr);
    else if (! ref.empty())
    {
        const int a = (int) (selA * refSr), b = juce::jmin ((int) ref.size(), (int) (selB * refSr));
        if (b > a) refFp = gm::toneFingerprint (ref.data() + a, b - a, refSr);
    }
    if (! refFp.empty()) refClass = gm::gainClass (refFp);
    if (onChanged) onChanged();
}

// Гитара из выделенного куска (не длиннее Separator::kMaxSec): в фоне, по готовности — пересчёт цели
void GuitarMatchProcessor::startSeparation()
{
    sep.cancel();
    {
        const juce::SpinLock::ScopedLockType sl (refLock);
        stem.clear();
        stemOk = false;
    }
    stemErr.clear();
    if (! useStem || ref.empty()) return;
    if (! Separator::modelAvailable()) { stemErr = u ("нет модели Demucs, сравниваю со всем треком"); return; }
    const int a = juce::jlimit (0, (int) ref.size(), (int) (selA * refSr));
    const int b = juce::jlimit (a, (int) ref.size(), (int) (juce::jmin (selB, selA + Separator::kMaxSec) * refSr));
    if (b - a < (int) (0.5 * refSr)) return;
    std::vector<float> piece (ref.begin() + a, ref.begin() + b);
    const double sa = selA, sb = selB;
    match.cancel();
    sep.start (std::move (piece), refSr, [this, sa, sb] (std::vector<float> g, double rate, juce::String e)
    {
        if (sa != selA || sb != selB) return;                 // выделение уже другое
        if (e.isNotEmpty() || g.empty()) { stemErr = e.isNotEmpty() ? e : u ("гитара не выделилась"); analyseReference(); return; }
        // обратно в частоту трека
        std::vector<float> out;
        if (std::abs (rate - refSr) > 1.0)
        {
            const double ratio = rate / refSr;
            out.resize ((size_t) ((double) g.size() / ratio));
            juce::LagrangeInterpolator li;
            li.process (ratio, g.data(), out.data(), (int) out.size());
        }
        else out = std::move (g);
        // тишина (в куске нет гитары) — не годится
        double e2 = 0.0;
        for (auto v : out) e2 += (double) v * v;
        if (out.empty() || e2 / (double) out.size() < 1e-7) { stemErr = u ("в этом куске гитары почти не слышно"); analyseReference(); return; }
        {
            const juce::SpinLock::ScopedLockType sl (refLock);
            stem = std::move (out);
            stemOk = true;
        }
        analyseReference();
    });
    if (onChanged) onChanged();
}

void GuitarMatchProcessor::setStemWanted (bool on)
{
    if (useStem == on) return;
    useStem = on;
    if (on && ! stemOk) startSeparation();
    else if (! on) sep.cancel();
    analyseReference();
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
    x.setAttribute ("stem", useStem);
    x.setAttribute ("target", (double) matchTarget);
    x.setAttribute ("model", modelPath);
    x.setAttribute ("lib", lib.folder().getFullPathName());
    x.setAttribute ("cab", cabSel >= 0 ? cabList[cabSel].getFullPathName() : juce::String());
    x.setAttribute ("gain", (double) curKnobs.inDb);
    x.setAttribute ("bass", (double) curKnobs.bass);
    x.setAttribute ("mid", (double) curKnobs.mid);
    x.setAttribute ("treble", (double) curKnobs.treble);
    copyXmlToBinary (x, dest);
}

namespace
{
// Проект мог прислать кто угодно. Сетевой путь заставил бы Windows подключиться к чужому компьютеру
// и отправить туда данные входа, поэтому из проекта открываем файлы только с этого компьютера.
juce::File localFile (const juce::String& path)
{
    const auto p = path.replaceCharacter ('/', '\\');
    if (path.length() > 4096 || p.startsWith ("\\\\") || ! juce::File::isAbsolutePath (path)) return {};
    return juce::File (path);
}

float number (const juce::XmlElement& x, const char* id, double lo, double hi, double fallback)
{
    const double v = x.getDoubleAttribute (id, fallback);
    return (float) (std::isfinite (v) ? juce::jlimit (lo, hi, v) : fallback);
}
}

void GuitarMatchProcessor::setStateInformation (const void* data, int size)
{
    auto x = getXmlFromBinary (data, size);
    if (x == nullptr || ! x->hasTagName ("GUITARMATCH")) return;
    {
        const auto libDir = localFile (x->getStringAttribute ("lib"));
        if (libDir.isDirectory() && libDir != lib.folder()) setLibraryFolder (libDir);
        const auto cab = localFile (x->getStringAttribute ("cab"));
        if (cab.existsAsFile()) { const int i = cabList.indexOf (cab); if (i >= 0) setCab (i); }
        curKnobs.inDb = number (*x, "gain", -60.0, 60.0, 0.0);
        curKnobs.bass = number (*x, "bass", -60.0, 60.0, 0.0);
        curKnobs.mid = number (*x, "mid", -60.0, 60.0, 0.0);
        curKnobs.treble = number (*x, "treble", -60.0, 60.0, 0.0);
        const auto model = localFile (x->getStringAttribute ("model"));
        auto loadM = [this, model] { juce::String e; if (model.existsAsFile()) loadModel (model, e); };
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) loadM();
        else juce::MessageManager::callAsync (loadM);
    }
    useStem = x->getBoolAttribute ("stem", true);
    matchTarget = number (*x, "target", 60.0, 95.0, 85.0);
    const auto f = localFile (x->getStringAttribute ("ref"));
    const double a = number (*x, "selA", 0.0, 86400.0, 0.0), b = number (*x, "selB", 0.0, 86400.0, 0.0);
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
