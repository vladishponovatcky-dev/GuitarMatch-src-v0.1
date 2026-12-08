#include "FxHost.h"

// ================= Список плагинов =================
FxLibrary* FxLibrary::instance = nullptr;

FxLibrary& FxLibrary::get()
{
    if (instance == nullptr) instance = new FxLibrary();   // удаляется при выгрузке JUCE (DeletedAtShutdown)
    return *instance;
}

FxLibrary::~FxLibrary()
{
    stopTimer();
    scanner.reset();
    if (instance == this) instance = nullptr;
}

FxLibrary::FxLibrary()
{
   #if JUCE_PLUGINHOST_VST3
    fm.addFormat (new juce::VST3PluginFormat());
   #endif
    auto f = listFile();
    if (auto xml = juce::XmlDocument::parse (f)) list.recreateFromXml (*xml);
}

juce::File FxLibrary::listFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("Guitar Match").getChildFile ("plugins.xml");
}

juce::File FxLibrary::pedalFile() const { return listFile().getSiblingFile ("scan_in_progress.txt"); }

void FxLibrary::save()
{
    listFile().getParentDirectory().createDirectory();
    if (auto xml = list.createXml()) xml->writeTo (listFile());
}

static bool isOurs (const juce::PluginDescription& d)
{
    return d.name.containsIgnoreCase ("Guitar Match") || d.name.containsIgnoreCase ("Voice Mic")
        || d.name.containsIgnoreCase ("Voice Synth") || d.name.containsIgnoreCase ("Melody Helper");
}

juce::Array<juce::PluginDescription> FxLibrary::effects() const
{
    juce::Array<juce::PluginDescription> out;
    for (auto& d : list.getTypes())
        if (! d.isInstrument && ! isOurs (d)) out.add (d);
    std::sort (out.begin(), out.end(), [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
    {
        const bool aa = ampScore (a) > 0, ba = ampScore (b) > 0;   // усилители — первыми
        if (aa != ba) return aa;
        return a.manufacturerName.compareIgnoreCase (b.manufacturerName) != 0 ? a.manufacturerName.compareIgnoreCase (b.manufacturerName) < 0
                                                                               : a.name.compareIgnoreCase (b.name) < 0;
    });
    return out;
}

// Усилители-симуляторы: Guitar Rig, Archetype (Neural DSP) и т.п.
int FxLibrary::ampScore (const juce::PluginDescription& d)
{
    if (d.isInstrument) return 0;
    if (d.name.containsIgnoreCase ("Guitar Rig")) return d.name.containsIgnoreCase ("MFX") ? 5 : (d.name.containsIgnoreCase ("Guitar Rig 6") ? 9 : 8);
    if (d.name.containsIgnoreCase ("Archetype") || d.manufacturerName.containsIgnoreCase ("Neural DSP")) return 7;
    return 0;
}

bool FxLibrary::findAmp (juce::PluginDescription& out) const
{
    int best = 0;
    for (auto& d : list.getTypes())
        if (ampScore (d) > best) { best = ampScore (d); out = d; }
    return best > 0;
}

void FxLibrary::startScan (std::function<void()> onDone)
{
    if (onDone) doneCallbacks.push_back (std::move (onDone));
    if (scanner != nullptr) return;
    juce::AudioPluginFormat* vst3 = nullptr;
    for (auto* f : fm.getFormats()) if (f->getName() == "VST3") vst3 = f;
    if (vst3 == nullptr)
    {
        for (auto& cb : doneCallbacks) cb();
        doneCallbacks.clear();
        return;
    }
    listFile().getParentDirectory().createDirectory();
    // pedalFile: если синт уронит сканирование, в следующий раз он будет пропущен
    scanner = std::make_unique<juce::PluginDirectoryScanner> (list, *vst3, vst3->getDefaultLocationsToSearch(), true, pedalFile(), false);
    scanProgress = 0.0f;
    startTimer (20);
}

void FxLibrary::timerCallback()
{
    if (scanner == nullptr) { stopTimer(); return; }
    juce::String next;
    const bool more = scanner->scanNextFile (true, next);
    scanningName = next;
    scanProgress = scanner->getProgress();
    if (! more)
    {
        stopTimer();
        scanner.reset();
        scanningName.clear();
        save();
        auto cbs = std::move (doneCallbacks);
        doneCallbacks.clear();
        for (auto& cb : cbs) cb();
    }
}

// ================= Слот =================
FxSlot::~FxSlot()
{
    alive.reset();
    const juce::ScopedLock sl (lock);
    active = false;
    inst.reset();
}

void FxSlot::prepare (double sampleRate, int blockSize)
{
    sr = sampleRate; bs = blockSize;
    const juce::ScopedLock sl (lock);
    if (inst != nullptr)
    {
        inst->releaseResources();
        inst->setRateAndBufferSizeDetails (sr, bs);
        inst->prepareToPlay (sr, bs);
        tmp.setSize (juce::jmax (2, inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()), juce::jmax (bs * 2, 4096));
        lat = inst->getLatencySamples();
    }
}

void FxSlot::process (juce::AudioBuffer<float>& io, int numSamples, juce::AudioPlayHead* head)
{
    if (! active.load()) return;
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked() || inst == nullptr) return;
    if (tmp.getNumSamples() < numSamples || io.getNumChannels() == 0) return;
    juce::AudioBuffer<float> view (tmp.getArrayOfWritePointers(), tmp.getNumChannels(), numSamples);
    const int ins = juce::jmax (1, inst->getTotalNumInputChannels());
    for (int ch = 0; ch < view.getNumChannels(); ++ch)
    {
        if (ch < ins) view.copyFrom (ch, 0, io, juce::jmin (ch, io.getNumChannels() - 1), 0, numSamples);
        else view.clear (ch, 0, numSamples);
    }
    midi.clear();
    inst->setPlayHead (head);
    inst->processBlock (view, midi);
    const int outs = inst->getTotalNumOutputChannels();
    if (outs <= 0) return;
    for (int ch = 0; ch < io.getNumChannels(); ++ch)
        io.copyFrom (ch, 0, view, juce::jmin (ch, outs - 1), 0, numSamples);
}

void FxSlot::install (std::unique_ptr<juce::AudioPluginInstance> p, const juce::MemoryBlock* state, const juce::PluginDescription* d)
{
    if (d != nullptr) desc = *d;
    if (p != nullptr)
    {
        p->enableAllBuses();
        p->setRateAndBufferSizeDetails (sr, bs);
        p->prepareToPlay (sr, bs);
        if (state != nullptr && state->getSize() > 0) p->setStateInformation (state->getData(), (int) state->getSize());
    }
    std::unique_ptr<juce::AudioPluginInstance> old;
    {
        const juce::ScopedLock sl (lock);
        active = false;
        old = std::move (inst);
        inst = std::move (p);
        if (inst != nullptr)
        {
            tmp.setSize (juce::jmax (2, inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()), juce::jmax (bs * 2, 4096));
            name = inst->getName();
            lat = inst->getLatencySamples();
            active = true;
        }
        else { name.clear(); lat = 0; }
    }
    old.reset();   // удаляем вне аудиопотока
    if (onChanged) onChanged();
}

void FxSlot::load (const juce::PluginDescription& d, std::function<void (const juce::String&)> done)
{
    if (beforeUnload) beforeUnload();
    auto& fm = FxLibrary::get().formats();
    std::weak_ptr<bool> w = alive;
    fm.createPluginInstanceAsync (d, sr, bs, [this, w, done, d] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err)
    {
        if (w.expired()) return;
        if (p == nullptr) { if (done) done (err.isEmpty() ? juce::String::fromUTF8 ("не удалось загрузить") : err); return; }
        install (std::move (p), nullptr, &d);
        if (done) done ({});
    });
}

void FxSlot::setState (const juce::MemoryBlock& mb)
{
    const juce::ScopedLock sl (lock);
    if (inst != nullptr && mb.getSize() > 0) inst->setStateInformation (mb.getData(), (int) mb.getSize());
}

void FxSlot::getState (juce::MemoryBlock& mb)
{
    const juce::ScopedLock sl (lock);
    if (inst != nullptr) inst->getStateInformation (mb);
}

void FxSlot::unload()
{
    if (beforeUnload) beforeUnload();
    install (nullptr, nullptr);
}

std::unique_ptr<juce::XmlElement> FxSlot::saveState (const juce::String& tag)
{
    const juce::ScopedLock sl (lock);
    if (inst == nullptr) return {};
    auto e = std::make_unique<juce::XmlElement> (tag);
    e->addChildElement ((desc.fileOrIdentifier.isNotEmpty() ? desc : inst->getPluginDescription()).createXml().release());
    juce::MemoryBlock mb;
    inst->getStateInformation (mb);
    e->setAttribute ("state", mb.toBase64Encoding());
    return e;
}

void FxSlot::restoreState (const juce::XmlElement& e)
{
    juce::PluginDescription d;
    auto* dx = e.getChildByName ("PLUGIN");
    if (dx == nullptr || ! d.loadFromXml (*dx)) return;
    auto state = std::make_shared<juce::MemoryBlock>();
    state->fromBase64Encoding (e.getStringAttribute ("state"));
    std::weak_ptr<bool> w = alive;
    auto doLoad = [this, w, d, state]
    {
        if (w.expired()) return;
        if (beforeUnload) beforeUnload();
        juce::String err;
        auto p = FxLibrary::get().formats().createPluginInstance (d, sr, bs, err);
        install (std::move (p), state.get(), &d);
    };
    if (juce::MessageManager::getInstance()->isThisTheMessageThread()) doLoad();
    else juce::MessageManager::callAsync (doLoad);
}

// ================= Окно Guitar Rig =================
FxWindow::FxWindow (juce::AudioPluginInstance& p, std::function<void()> onClose)
    : juce::DocumentWindow (p.getName(), juce::Colour (0xff22252b), juce::DocumentWindow::minimiseButton | juce::DocumentWindow::closeButton),
      closeFn (std::move (onClose))
{
    setUsingNativeTitleBar (true);
    if (auto* ed = p.createEditorIfNeeded()) setContentOwned (ed, true);
    else
    {
        auto* gen = new juce::GenericAudioProcessorEditor (p);
        gen->setSize (500, 400);
        setContentOwned (gen, true);
    }
    // обычное окно: не «поверх всех», можно свернуть и закрыть; заголовок всегда на экране
    setAlwaysOnTop (false);
    setResizable (false, false);
    auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr
                    ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea
                    : juce::Rectangle<int> (0, 0, 1280, 720);
    auto b = getBounds().withCentre (area.getCentre());
    b.setX (juce::jlimit (area.getX(), juce::jmax (area.getX(), area.getRight() - b.getWidth()), b.getX()));
    b.setY (juce::jlimit (area.getY(), juce::jmax (area.getY(), area.getBottom() - b.getHeight()), b.getY()));
    setBounds (b);
    setVisible (true);
    toFront (true);
}
