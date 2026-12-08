#include "ToneMatch.h"
#include "SafeCall.h"

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }
constexpr int kBlock = 512;
constexpr int kMaxCandidates = 320;
constexpr int kMaxParams = 12;
constexpr int kBudget = 240;
constexpr int kMaxPrograms = 300;
constexpr double kSearchSec = 4.0, kSenseSec = 1.5;

juce::String paramName (juce::AudioPluginInstance& inst, int i)
{
    const auto& ps = inst.getParameters();
    return i >= 0 && i < ps.size() ? ps[i]->getName (64).trim() : juce::String();
}
}

ToneMatch::~ToneMatch()
{
    stopTimer();
    worker.reset();
}

// ---------------- файлы ----------------
juce::File ToneMatch::dataDir()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Guitar Match");
}

juce::File ToneMatch::skipFile() const
{
    return dataDir().getChildFile ("skip").getChildFile (juce::File::createLegalFileName (pluginName) + ".txt");
}

juce::StringArray ToneMatch::loadSkip() const
{
    juce::StringArray a;
    a.addLines (skipFile().loadFileAsString());
    a.trim();
    a.removeEmptyStrings();
    return a;
}

void ToneMatch::addSkip (const juce::StringArray& paramNames) const
{
    auto a = loadSkip();
    for (auto& n : paramNames) a.addIfNotAlreadyThere (n.trim());
    a.removeEmptyStrings();
    skipFile().getParentDirectory().createDirectory();
    skipFile().replaceWithText (a.joinIntoString ("\n"));
}

void ToneMatch::markPending (const juce::StringArray& paramNames) const
{
    dataDir().createDirectory();
    dataDir().getChildFile ("pending.txt").replaceWithText (pluginName + "\n" + paramNames.joinIntoString ("\n"));
}

void ToneMatch::clearPending() const { dataDir().getChildFile ("pending.txt").deleteFile(); }

// Прошлый подбор оборвался (FL упал) — ручки, которые тогда пробовались, больше не трогаем
void ToneMatch::absorbPending()
{
    const auto f = dataDir().getChildFile ("pending.txt");
    if (! f.existsAsFile()) return;
    juce::StringArray lines;
    lines.addLines (f.loadFileAsString());
    f.deleteFile();
    if (lines.size() < 2 || lines[0] != pluginName) return;
    lines.remove (0);
    lines.removeEmptyStrings();
    if (lines.isEmpty()) return;
    if (lines[0] == "#program")
    {
        noticeText = u ("В прошлый раз плагин упал при переборе пресетов. Перебор пресетов для него выключен.");
        addSkip ({ "#program" });
    }
    else
    {
        addSkip (lines);
        noticeText = u ("В прошлый раз плагин упал на ручках: ") + lines.joinIntoString (", ") + u (". Больше их не трогаю.");
    }
    log ("crash absorbed: " + lines.joinIntoString (", "));
}

void ToneMatch::log (const juce::String& line) const
{
    auto f = dataDir().getChildFile ("log.txt");
    dataDir().createDirectory();
    if (f.getSize() > 200000) f.deleteFile();
    f.appendText (juce::Time::getCurrentTime().toString (true, true) + "  [" + pluginName + "] " + line + "\n");
}

// ---------------- рендер ----------------
bool ToneMatch::render (juce::AudioPluginInstance& inst, const std::vector<float>& x, double sr, std::vector<float>& out)
{
    const int ins = juce::jmax (1, inst.getTotalNumInputChannels());
    const int outs = juce::jmax (1, inst.getTotalNumOutputChannels());
    const int chans = juce::jmax (2, ins, outs);
    juce::AudioBuffer<float> buf (chans, kBlock);
    juce::MidiBuffer midi;
    const int pre = (int) (0.5 * sr), tail = (int) (0.6 * sr);
    const int total = pre + (int) x.size() + tail;
    out.clear();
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
        if (! safe::process (&inst, &view, &midi)) return false;
        for (int k = 0; k < len; ++k)
            if (i + k >= pre)
                out.push_back (outs > 1 ? 0.5f * (view.getSample (0, k) + view.getSample (1, k)) : view.getSample (0, k));
    }
    for (auto& v : out) if (! std::isfinite (v)) v = 0.0f;
    return true;
}

static std::unique_ptr<juce::AudioPluginInstance> makeCopy (FxSlot& s, double sr, juce::String& error)
{
    if (! s.isActive()) { error = u ("Сначала загрузи усилитель (Guitar Rig или Archetype)"); return {}; }
    auto p = FxLibrary::get().formats().createPluginInstance (s.getDescription(), sr, kBlock, error);
    if (p == nullptr) { if (error.isEmpty()) error = u ("Не удалось создать копию плагина"); return {}; }
    p->enableAllBuses();
    p->setNonRealtime (true);
    p->setRateAndBufferSizeDetails (sr, kBlock);
    p->prepareToPlay (sr, kBlock);
    juce::MemoryBlock st;
    s.getState (st);
    if (st.getSize() > 0) p->setStateInformation (st.getData(), (int) st.getSize());
    return p;
}

// ---------------- запуск ----------------
bool ToneMatch::start (FxSlot& s, const std::vector<float>& guitar, double sr, const std::vector<float>& targetFp, juce::String& error)
{
    cancel();
    noticeText.clear();
    if (targetFp.size() != (size_t) gm::kFpSize) { error = u ("Сначала загрузи референс и выдели кусок с гитарой"); return false; }
    if (guitar.size() < (size_t) (1.0 * sr)) { error = u ("Сначала запиши свою гитару (хотя бы 3–5 секунд)"); return false; }
    pluginName = s.getDescription().name.isNotEmpty() ? s.getDescription().name : s.getName();
    absorbPending();
    worker = makeCopy (s, sr, error);
    if (worker == nullptr) return false;
    slot = &s;
    rate = sr;
    target = targetFp;
    log ("start");

    const int n = (int) guitar.size();
    const int a = gm::densestStart (guitar.data(), n, sr, kSearchSec);
    searchClip.assign (guitar.begin() + a, guitar.begin() + juce::jmin (n, a + (int) (kSearchSec * sr)));
    const int b = gm::densestStart (searchClip.data(), (int) searchClip.size(), sr, kSenseSec);
    senseClip.assign (searchClip.begin() + b, searchClip.begin() + juce::jmin ((int) searchClip.size(), b + (int) (kSenseSec * sr)));

    // кандидаты: только плавные ручки, не из исключений
    const auto skip = loadSkip();
    candidates.clear();
    const auto& ps = worker->getParameters();
    for (int i = 0; i < ps.size() && candidates.size() < kMaxCandidates; ++i)
    {
        auto* p = ps[i];
        if (! p->isAutomatable() || p->isMetaParameter() || p->isBoolean() || p->isDiscrete()) continue;
        const int steps = p->getNumSteps();
        if (steps > 1 && steps < 64) continue;
        const auto nm = p->getName (64).trim();
        if (skip.contains (nm) || ! gm::usefulParamName (nm.toLowerCase().toStdString())) continue;
        candidates.add (i);
    }

    std::vector<float> o;
    if (! render (*worker, senseClip, rate, o)) { crashed ({}); error = statusText; return false; }
    baseFp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
    if (baseFp.empty()) { worker.reset(); error = u ("Плагин молчит: проверь, что пресет пропускает звук"); return false; }

    undoState.reset();
    resultState.reset();
    abBefore = false;
    s.getState (undoState);
    sens.assign ((size_t) candidates.size(), 0.0f);
    senseIdx = 0;
    bestSim = 0.0f;
    names.clear();

    // пресеты плагина (если он их отдаёт хосту): сначала ищем самый похожий
    numProgs = worker->getNumPrograms();
    startProg = worker->getCurrentProgram();
    bestProg = -1;
    bestProgDist = gm::toneDistance (target, baseFp);
    startSim = gm::similarity (bestProgDist);   // как звучит сейчас
    progIdx = 0;
    if (numProgs >= 2 && numProgs <= kMaxPrograms && ! skip.contains ("#program"))
    {
        phase = Phase::Programs;
        statusText = u ("Перебираю пресеты плагина...");
    }
    else
    {
        if (candidates.isEmpty()) { worker.reset(); error = u ("У плагина не видно плавных ручек. Загрузи в нём пресет с усилителем"); return false; }
        phase = Phase::Sense;
        statusText = u ("Изучаю ручки...");
    }
    startTimer (1);
    if (onUpdate) onUpdate();
    return true;
}

float ToneMatch::progress() const
{
    if (worker == nullptr) return 1.0f;
    if (phase == Phase::Programs) return 0.1f * (float) progIdx / (float) juce::jmax (1, numProgs);
    if (phase == Phase::Sense) return 0.1f + 0.25f * (float) senseIdx / (float) juce::jmax (1, candidates.size());
    return 0.35f + 0.65f * matcher.progress();
}

void ToneMatch::cancel()
{
    if (worker == nullptr) return;
    stopTimer();
    clearPending();
    worker.reset();
    statusText = u ("Остановлено, плагин не изменён");
    if (onUpdate) onUpdate();
}

void ToneMatch::toggleAB (FxSlot& s)
{
    if (undoState.getSize() == 0 || resultState.getSize() == 0) return;
    abBefore = ! abBefore;
    s.setState (abBefore ? undoState : resultState);
    statusText = abBefore ? u ("Сейчас звучит: БЫЛО (до подбора)") : u ("Сейчас звучит: СТАЛО (после подбора)");
    if (onUpdate) onUpdate();
}

void ToneMatch::undo (FxSlot& s)
{
    if (undoState.getSize() == 0) return;
    s.setState (undoState);
    undoState.reset();
    resultState.reset();
    abBefore = false;
    statusText = u ("Вернул как было");
    if (onUpdate) onUpdate();
}

// Плагин сбойнул внутри (перехвачено): копию не удаляем (её удаление может уронить FL), запоминаем ручки
void ToneMatch::crashed (const juce::StringArray& suspects)
{
    stopTimer();
    clearPending();
    if (suspects.isEmpty()) addSkip ({ "#program" });
    else addSkip (suspects);
    log ("plugin fault: " + suspects.joinIntoString (", "));
    worker.release();   // намеренно: сломанный экземпляр не трогаем
    undoState.reset();
    statusText = u ("Плагин сбойнул во время подбора, подбор остановлен.")
               + (suspects.isEmpty() ? juce::String() : u (" Ручки ") + suspects.joinIntoString (", ") + u (" больше трогать не буду."))
               + u (" Попробуй ещё раз.");
    if (onUpdate) onUpdate();
}

void ToneMatch::timerCallback()
{
    if (worker == nullptr) { stopTimer(); return; }
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto& ps = worker->getParameters();
    std::vector<float> o;
    do
    {
        if (phase == Phase::Programs)
        {
            if (progIdx >= numProgs) { finishPrograms(); if (worker == nullptr) return; continue; }
            markPending ({ "#program" });
            const int pi = progIdx++;
            if (! safe::setProgram (worker.get(), pi) || ! render (*worker, senseClip, rate, o)) { crashed ({}); return; }
            const auto fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
            const float d = fp.empty() ? 1e3f : gm::toneDistance (target, fp);
            if (d < bestProgDist) { bestProgDist = d; bestProg = pi; }
            clearPending();
        }
        else if (phase == Phase::Sense)
        {
            if (senseIdx >= candidates.size()) { finishSense(); return; }
            auto* p = ps[candidates[senseIdx]];
            const auto nm = p->getName (64).trim();
            const float v0 = p->getValue();
            float best = 0.0f;
            markPending ({ nm });
            for (float v : { 0.15f, 0.85f })
            {
                if (! safe::setValue (p, v) || ! render (*worker, senseClip, rate, o)) { crashed ({ nm }); return; }
                const auto fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
                best = juce::jmax (best, fp.empty() ? 1.0f : gm::toneDistance (baseFp, fp));
            }
            if (! safe::setValue (p, v0)) { crashed ({ nm }); return; }
            clearPending();
            sens[(size_t) senseIdx++] = best;
        }
        else
        {
            std::vector<float> c;
            if (! matcher.next (c)) { finish (true); return; }
            // какие ручки меняются (для отметки на случай падения)
            juce::StringArray changed;
            for (int k = 0; k < params.size(); ++k)
                if (lastCand.size() != c.size() || std::abs (lastCand[(size_t) k] - c[(size_t) k]) > 1e-4f) changed.add (names[k]);
            if (changed.size() <= 3) markPending (changed); else clearPending();
            for (int k = 0; k < params.size(); ++k)
                if (! safe::setValue (ps[params[k]], c[(size_t) k])) { crashed (changed.size() <= 3 ? changed : juce::StringArray()); return; }
            if (! render (*worker, searchClip, rate, o)) { crashed (changed.size() <= 3 ? changed : juce::StringArray()); return; }
            lastCand = c;
            const auto fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
            float d = fp.empty() ? 1e3f : gm::toneDistance (target, fp);
            // штраф за уход от исходных ручек: меняем только то, что реально приближает звук
            float dev = 0.0f;
            for (size_t k = 0; k < c.size(); ++k) dev += std::abs (c[k] - initVals[k]);
            d += 0.25f * dev / (float) juce::jmax<size_t> (1, c.size());
            matcher.report (d);
            bestSim = gm::similarity (matcher.bestDist());
        }
    }
    while (juce::Time::getMillisecondCounterHiRes() - t0 < 30.0);

    const int pct = juce::roundToInt (progress() * 100.0f);
    statusText = phase == Phase::Programs ? u ("Перебираю пресеты плагина: ") + juce::String (pct) + "%"
               : phase == Phase::Sense    ? u ("Изучаю ручки: ") + juce::String (pct) + "%"
                                          : u ("Подбираю звук: ") + juce::String (pct) + u ("% · похожесть ") + juce::String (juce::roundToInt (bestSim)) + "%";
    if (onUpdate) onUpdate();
}

void ToneMatch::finishPrograms()
{
    // ставим лучший пресет (или возвращаем исходный) и пересчитываем базу
    const int prog = bestProg >= 0 ? bestProg : startProg;
    markPending ({ "#program" });
    std::vector<float> o;
    if (! safe::setProgram (worker.get(), juce::jmax (0, prog)) || ! render (*worker, senseClip, rate, o)) { crashed ({}); return; }
    clearPending();
    if (bestProg < 0)
    {
        // исходный пресет мог быть «несохранённым»: восстановим состояние целиком
        if (undoState.getSize() > 0) worker->setStateInformation (undoState.getData(), (int) undoState.getSize());
        if (! render (*worker, senseClip, rate, o)) { crashed ({}); return; }
    }
    baseFp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
    log ("programs: " + juce::String (numProgs) + ", best " + juce::String (bestProg)
         + (bestProg >= 0 ? " (" + worker->getProgramName (bestProg) + ")" : juce::String()));

    // ручки после смены пресета могли поменяться — заново собираем кандидатов
    const auto skip = loadSkip();
    candidates.clear();
    const auto& ps = worker->getParameters();
    for (int i = 0; i < ps.size() && candidates.size() < kMaxCandidates; ++i)
    {
        auto* p = ps[i];
        if (! p->isAutomatable() || p->isMetaParameter() || p->isBoolean() || p->isDiscrete()) continue;
        const int steps = p->getNumSteps();
        if (steps > 1 && steps < 64) continue;
        const auto nm = p->getName (64).trim();
        if (skip.contains (nm) || ! gm::usefulParamName (nm.toLowerCase().toStdString())) continue;
        candidates.add (i);
    }
    sens.assign ((size_t) candidates.size(), 0.0f);
    senseIdx = 0;
    if (baseFp.empty() || candidates.isEmpty()) { finish (bestProg >= 0, u ("Не нашёл плавных ручек для подбора")); return; }
    phase = Phase::Sense;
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
        names.add (ps[o.second]->getName (64).trim());
        init.push_back (ps[o.second]->getValue());
    }
    log ("knobs: " + names.joinIntoString (", "));
    if (params.isEmpty())
    {
        finish (bestProg >= 0, u ("Ни одна ручка не меняет звук. Загрузи в плагине пресет с усилителем и эффектами"));
        return;
    }
    lastCand.clear();
    initVals = init;
    matcher.start (init, kBudget, (uint32_t) juce::Time::getMillisecondCounter());
    phase = Phase::Search;
}

void ToneMatch::finish (bool ok, const juce::String& msg)
{
    stopTimer();
    clearPending();
    auto* live = slot != nullptr ? slot->getInstance() : nullptr;
    if (ok && live != nullptr && worker != nullptr)
    {
        // применяем к живому плагину так, чтобы его окно показало новые положения ручек
        if (bestProg >= 0) live->setCurrentProgram (bestProg);
        auto& lp = live->getParameters();
        const auto& b = matcher.best();
        if (b.size() == (size_t) params.size())
            for (int k = 0; k < params.size(); ++k)
                if (params[k] < lp.size())
                {
                    auto* p = lp[params[k]];
                    p->beginChangeGesture();
                    p->setValueNotifyingHost (b[(size_t) k]);
                    p->endChangeGesture();
                }
        if (b.size() == (size_t) params.size() && params.size() > 0) bestSim = gm::similarity (matcher.bestDist());
        else bestSim = gm::similarity (bestProgDist);
        statusText = u ("Готово: похожесть ") + juce::String (juce::roundToInt (startSim)) + u ("% → ")
                   + juce::String (juce::roundToInt (bestSim)) + "%"
                   + (bestProg >= 0 ? u (". Пресет: ") + live->getProgramName (bestProg) : juce::String())
                   + u (". Подкручено ручек: ") + juce::String (params.size());
        log ("done " + juce::String (bestSim, 1) + "%");
        resultState.reset();
        live->getStateInformation (resultState);
        abBefore = false;
    }
    else
    {
        statusText = msg;
        undoState.reset();
    }
    worker.reset();
    if (onUpdate) onUpdate();
}
