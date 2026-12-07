#include "ToneMatch.h"

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }
constexpr int kBlock = 512;
constexpr int kMaxCandidates = 320;
constexpr int kMaxParams = 24;
constexpr int kBudget = 240;
constexpr double kSearchSec = 4.0, kSenseSec = 1.5;
}

ToneMatch::~ToneMatch()
{
    stopTimer();
    worker.reset();
}

std::vector<float> ToneMatch::render (juce::AudioPluginInstance& inst, const std::vector<float>& x, double sr)
{
    const int ins = juce::jmax (1, inst.getTotalNumInputChannels());
    const int outs = juce::jmax (1, inst.getTotalNumOutputChannels());
    const int chans = juce::jmax (2, ins, outs);
    juce::AudioBuffer<float> buf (chans, kBlock);
    juce::MidiBuffer midi;
    const int pre = (int) (0.5 * sr), tail = (int) (0.6 * sr);
    const int total = pre + (int) x.size() + tail;
    std::vector<float> out;
    out.reserve ((size_t) (total - pre));
    for (int i = 0; i < total; i += kBlock)
    {
        const int len = juce::jmin (kBlock, total - i);
        juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), chans, len);
        view.clear();
        for (int k = 0; k < len; ++k)
        {
            const int s = i + k - pre;
            const float v = s >= 0 && s < (int) x.size() ? x[(size_t) s] : 0.0f;
            for (int ch = 0; ch < ins; ++ch) view.setSample (ch, k, v);
        }
        midi.clear();
        inst.processBlock (view, midi);
        for (int k = 0; k < len; ++k)
            if (i + k >= pre)
                out.push_back (outs > 1 ? 0.5f * (view.getSample (0, k) + view.getSample (1, k)) : view.getSample (0, k));
    }
    for (auto& v : out) if (! std::isfinite (v)) v = 0.0f;
    return out;
}

static std::unique_ptr<juce::AudioPluginInstance> makeCopy (FxSlot& s, double sr, juce::String& error)
{
    if (! s.isActive()) { error = u ("Сначала загрузи Guitar Rig"); return {}; }
    auto p = FxLibrary::get().formats().createPluginInstance (s.getDescription(), sr, kBlock, error);
    if (p == nullptr) { if (error.isEmpty()) error = u ("Не удалось создать копию Guitar Rig"); return {}; }
    p->enableAllBuses();
    p->setNonRealtime (true);
    p->setRateAndBufferSizeDetails (sr, kBlock);
    p->prepareToPlay (sr, kBlock);
    juce::MemoryBlock st;
    s.getState (st);
    if (st.getSize() > 0) p->setStateInformation (st.getData(), (int) st.getSize());
    return p;
}

bool ToneMatch::start (FxSlot& s, const std::vector<float>& guitar, double sr, const std::vector<float>& targetFp, juce::String& error)
{
    cancel();
    if (targetFp.size() != (size_t) gm::kFpSize) { error = u ("Сначала загрузи референс и выдели кусок с гитарой"); return false; }
    if (guitar.size() < (size_t) (1.0 * sr)) { error = u ("Сначала запиши свою гитару (хотя бы 3–5 секунд)"); return false; }
    worker = makeCopy (s, sr, error);
    if (worker == nullptr) return false;
    slot = &s;
    rate = sr;
    target = targetFp;

    const int n = (int) guitar.size();
    const int a = gm::densestStart (guitar.data(), n, sr, kSearchSec);
    searchClip.assign (guitar.begin() + a, guitar.begin() + juce::jmin (n, a + (int) (kSearchSec * sr)));
    const int b = gm::densestStart (searchClip.data(), (int) searchClip.size(), sr, kSenseSec);
    senseClip.assign (searchClip.begin() + b, searchClip.begin() + juce::jmin ((int) searchClip.size(), b + (int) (kSenseSec * sr)));

    candidates.clear();
    const auto& ps = worker->getParameters();
    for (int i = 0; i < ps.size() && candidates.size() < kMaxCandidates; ++i)
    {
        auto* p = ps[i];
        if (! p->isAutomatable() || p->isMetaParameter()) continue;
        if (! gm::usefulParamName (p->getName (64).toLowerCase().trim().toStdString())) continue;
        candidates.add (i);
    }
    if (candidates.isEmpty()) { worker.reset(); error = u ("У Guitar Rig не видно ручек. Загрузи в нём пресет с усилителем"); return false; }

    const auto o = render (*worker, senseClip, rate);
    baseFp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
    if (baseFp.empty()) { worker.reset(); error = u ("Guitar Rig молчит: проверь, что пресет пропускает звук"); return false; }

    undoState.reset();
    s.getState (undoState);
    sens.assign ((size_t) candidates.size(), 0.0f);
    senseIdx = 0;
    phase = Phase::Sense;
    bestSim = startSim = 0.0f;
    names.clear();
    statusText = u ("Изучаю ручки Guitar Rig...");
    startTimer (1);
    if (onUpdate) onUpdate();
    return true;
}

float ToneMatch::progress() const
{
    if (worker == nullptr) return 1.0f;
    if (phase == Phase::Sense) return 0.3f * (float) senseIdx / (float) juce::jmax (1, candidates.size());
    return 0.3f + 0.7f * matcher.progress();
}

void ToneMatch::cancel()
{
    if (worker == nullptr) return;
    stopTimer();
    worker.reset();
    statusText = u ("Остановлено, Guitar Rig не изменён");
    if (onUpdate) onUpdate();
}

void ToneMatch::undo (FxSlot& s)
{
    if (undoState.getSize() == 0) return;
    s.setState (undoState);
    undoState.reset();
    statusText = u ("Вернул как было");
    if (onUpdate) onUpdate();
}

void ToneMatch::timerCallback()
{
    if (worker == nullptr) { stopTimer(); return; }
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto& ps = worker->getParameters();
    do
    {
        if (phase == Phase::Sense)
        {
            if (senseIdx >= candidates.size()) { finishSense(); return; }
            auto* p = ps[candidates[senseIdx]];
            const float v0 = p->getValue();
            float best = 0.0f;
            for (float v : { 0.15f, 0.85f })
            {
                p->setValue (v);
                const auto o = render (*worker, senseClip, rate);
                const auto fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
                best = juce::jmax (best, fp.empty() ? 1.0f : gm::toneDistance (baseFp, fp));
            }
            p->setValue (v0);
            sens[(size_t) senseIdx++] = best;
        }
        else
        {
            std::vector<float> c;
            if (! matcher.next (c)) { finish (true); return; }
            for (int k = 0; k < params.size(); ++k) ps[params[k]]->setValue (c[(size_t) k]);
            const auto o = render (*worker, searchClip, rate);
            const auto fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
            const float d = fp.empty() ? 1e3f : gm::toneDistance (target, fp);
            if (matcher.evaluations() == 0) startSim = gm::similarity (d);
            matcher.report (d);
            bestSim = gm::similarity (matcher.bestDist());
        }
    }
    while (juce::Time::getMillisecondCounterHiRes() - t0 < 30.0);

    const int pct = juce::roundToInt (progress() * 100.0f);
    statusText = phase == Phase::Sense
                   ? u ("Изучаю ручки Guitar Rig: ") + juce::String (pct) + "%"
                   : u ("Подбираю звук: ") + juce::String (pct) + u ("% · похожесть ") + juce::String (juce::roundToInt (bestSim)) + "%";
    if (onUpdate) onUpdate();
}

void ToneMatch::finishSense()
{
    std::vector<std::pair<float, int>> order;
    for (int i = 0; i < candidates.size(); ++i)
        if (sens[(size_t) i] > 0.02f) order.push_back ({ sens[(size_t) i], candidates[i] });
    std::sort (order.begin(), order.end(), [] (auto& x, auto& y) { return x.first > y.first; });
    params.clear();
    names.clear();
    auto& ps = worker->getParameters();
    std::vector<float> init;
    for (auto& o : order)
    {
        if (params.size() >= kMaxParams) break;
        params.add (o.second);
        names.add (ps[o.second]->getName (64));
        init.push_back (ps[o.second]->getValue());
    }
    if (params.isEmpty())
    {
        finish (false, u ("Ни одна ручка не меняет звук. Загрузи в Guitar Rig пресет с усилителем и эффектами"));
        return;
    }
    matcher.start (init, kBudget, (uint32_t) juce::Time::getMillisecondCounter());
    phase = Phase::Search;
}

void ToneMatch::finish (bool ok, const juce::String& msg)
{
    stopTimer();
    if (ok && slot != nullptr && slot->getInstance() != nullptr && worker != nullptr)
    {
        // применяем к живому Guitar Rig так, чтобы его окно показало новые положения ручек
        auto& live = slot->getInstance()->getParameters();
        const auto& b = matcher.best();
        for (int k = 0; k < params.size(); ++k)
            if (params[k] < live.size())
            {
                auto* p = live[params[k]];
                p->beginChangeGesture();
                p->setValueNotifyingHost (b[(size_t) k]);
                p->endChangeGesture();
            }
        bestSim = gm::similarity (matcher.bestDist());
        statusText = u ("Готово: похожесть ") + juce::String (juce::roundToInt (startSim)) + u ("% → ")
                   + juce::String (juce::roundToInt (bestSim)) + u ("%. Подкручено ручек: ") + juce::String (params.size());
    }
    else
    {
        statusText = msg;
        undoState.reset();
    }
    worker.reset();
    if (onUpdate) onUpdate();
}
