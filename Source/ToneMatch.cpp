#include "ToneMatch.h"
#include "SafeCall.h"
#include "Embedder.h"

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }
constexpr int kBlock = 512;
constexpr int kMaxCandidates = 320;
constexpr int kMaxParams = 12;
constexpr int kBudget = 200;
constexpr int kMaxPrograms = 300;
constexpr double kSearchSec = 5.0, kSenseSec = 2.0, kValSec = 5.0;
constexpr float kEmbScale = 4.0f;      // 1 − cos ×4: тот же масштаб, что у старого отпечатка
constexpr float kAcceptGain = 2.0f;    // результат принимается, если похожесть выросла хотя бы на 2%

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

// ---------------- признаки и расстояние ----------------
bool ToneMatch::measure (const std::vector<float>& clip, Feat& f)
{
    std::vector<float> o;
    f = {};
    if (! render (*worker, clip, rate, o)) return false;
    f.fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
    if (useEmb && ! Embedder::get().embed (o.data(), (int) o.size(), rate, f.emb)) f.emb.clear();
    f.valid = ! f.fp.empty() && (! useEmb || ! f.emb.empty());
    return true;
}

float ToneMatch::dist (const Feat& a, const Feat& b) const
{
    if (! a.valid || ! b.valid) return 1e3f;
    if (useEmb) return kEmbScale * (1.0f - Embedder::cosine (a.emb, b.emb));
    return gm::toneDistance (a.fp, b.fp);
}

float ToneMatch::simOf (float d) const
{
    if (d >= 1e2f) return 0.0f;
    if (useEmb) return juce::jlimit (0.0f, 100.0f, 100.0f * (1.0f - d / kEmbScale));
    return gm::similarity (d);
}

static juce::Array<int> collectCandidates (juce::AudioPluginInstance& inst, const juce::StringArray& skip)
{
    juce::Array<int> out;
    const auto& ps = inst.getParameters();
    for (int i = 0; i < ps.size() && out.size() < kMaxCandidates; ++i)
    {
        auto* p = ps[i];
        if (! p->isAutomatable() || p->isMetaParameter() || p->isBoolean() || p->isDiscrete()) continue;
        const int steps = p->getNumSteps();
        if (steps > 1 && steps < 64) continue;
        const auto nm = p->getName (64).trim();
        if (skip.contains (nm) || ! gm::usefulParamName (nm.toLowerCase().toStdString())) continue;
        out.add (i);
    }
    return out;
}

// ---------------- запуск ----------------
bool ToneMatch::start (FxSlot& s, const std::vector<float>& guitar, double sr, const std::vector<float>& refSlice, double refRate,
                       const std::vector<float>& targetFp, juce::String& error)
{
    cancel();
    noticeText.clear();
    if (targetFp.size() != (size_t) gm::kFpSize) { error = u ("Сначала загрузи референс и выдели кусок с гитарой"); return false; }
    if (guitar.size() < (size_t) (1.0 * sr)) { error = u ("Сначала запиши свою гитару (хотя бы 5–10 секунд)"); return false; }
    pluginName = s.getDescription().name.isNotEmpty() ? s.getDescription().name : s.getName();
    absorbPending();

    // цель: нейросеть по выделенному куску (если есть), иначе старый отпечаток
    targetF = {};
    targetF.fp = targetFp;
    useEmb = Embedder::get().available() && Embedder::get().embedLong (refSlice.data(), (int) refSlice.size(), refRate, targetF.emb);
    targetF.valid = true;
    if (! useEmb) noticeText = u ("Нейросеть не загрузилась (") + Embedder::get().error() + u ("), сравниваю простым анализом.");

    worker = makeCopy (s, sr, error);
    if (worker == nullptr) return false;
    slot = &s;
    rate = sr;
    log (juce::String ("start, neural=") + (useEmb ? "yes" : "no"));

    // куски твоей записи: для поиска, для «щупанья» ручек и отдельный — для самопроверки
    const int n = (int) guitar.size();
    const int a = gm::densestStart (guitar.data(), n, sr, kSearchSec);
    const int aEnd = juce::jmin (n, a + (int) (kSearchSec * sr));
    searchClip.assign (guitar.begin() + a, guitar.begin() + aEnd);
    const int b = gm::densestStart (searchClip.data(), (int) searchClip.size(), sr, kSenseSec);
    senseClip.assign (searchClip.begin() + b, searchClip.begin() + juce::jmin ((int) searchClip.size(), b + (int) (kSenseSec * sr)));
    {
        // проверка — на другом месте записи (другие ноты), если запись достаточно длинная
        std::vector<float> rest (guitar.begin(), guitar.begin() + a);
        rest.insert (rest.end(), guitar.begin() + aEnd, guitar.end());
        if (rest.size() >= (size_t) (3.0 * sr))
        {
            const int v = gm::densestStart (rest.data(), (int) rest.size(), sr, kValSec);
            valClip.assign (rest.begin() + v, rest.begin() + juce::jmin ((int) rest.size(), v + (int) (kValSec * sr)));
        }
        else valClip = searchClip;
    }

    const auto skip = loadSkip();
    candidates = collectCandidates (*worker, skip);

    Feat f;
    if (! measure (valClip, f)) { crashed ({}); error = statusText; return false; }
    valStartDist = dist (targetF, f);
    if (! measure (senseClip, baseF)) { crashed ({}); error = statusText; return false; }
    if (! baseF.valid) { worker.reset(); error = u ("Плагин молчит: проверь, что пресет пропускает звук"); return false; }

    undoState.reset();
    resultState.reset();
    abBefore = false;
    s.getState (undoState);
    sens.assign ((size_t) candidates.size(), 0.0f);
    senseIdx = 0;
    bestSim = 0.0f;
    attempt = 0;
    acceptedSim = -1.0f;
    acceptedVals.clear();
    finalVals.clear();
    names.clear();

    numProgs = worker->getNumPrograms();
    startProg = worker->getCurrentProgram();
    bestProg = -1;
    bestProgDist = dist (targetF, baseF);
    startSim = simOf (valStartDist);   // как звучит сейчас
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
    if (phase == Phase::Sense) return 0.1f + 0.2f * (float) senseIdx / (float) juce::jmax (1, candidates.size());
    const float per = 0.7f / (float) kAttempts;
    return 0.3f + per * ((float) attempt + matcher.progress());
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
    Feat f;
    do
    {
        if (phase == Phase::Programs)
        {
            if (progIdx >= numProgs) { finishPrograms(); if (worker == nullptr) return; continue; }
            markPending ({ "#program" });
            const int pi = progIdx++;
            if (! safe::setProgram (worker.get(), pi) || ! measure (senseClip, f)) { crashed ({}); return; }
            const float d = dist (targetF, f);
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
                if (! safe::setValue (p, v) || ! measure (senseClip, f)) { crashed ({ nm }); return; }
                best = juce::jmax (best, f.valid ? dist (baseF, f) : 1.0f);
            }
            if (! safe::setValue (p, v0)) { crashed ({ nm }); return; }
            clearPending();
            sens[(size_t) senseIdx++] = best;
        }
        else
        {
            std::vector<float> c;
            if (! matcher.next (c)) { verifyOrRetry(); return; }
            juce::StringArray changed;
            for (int k = 0; k < params.size(); ++k)
                if (lastCand.size() != c.size() || std::abs (lastCand[(size_t) k] - c[(size_t) k]) > 1e-4f) changed.add (names[k]);
            if (changed.size() <= 3) markPending (changed); else clearPending();
            for (int k = 0; k < params.size(); ++k)
                if (! safe::setValue (ps[params[k]], c[(size_t) k])) { crashed (changed.size() <= 3 ? changed : juce::StringArray()); return; }
            if (! measure (searchClip, f)) { crashed (changed.size() <= 3 ? changed : juce::StringArray()); return; }
            lastCand = c;
            float d = dist (targetF, f);
            // штраф за уход от исходных ручек: меняем только то, что реально приближает звук
            float dev = 0.0f;
            for (size_t k = 0; k < c.size(); ++k) dev += std::abs (c[k] - initVals[k]);
            d += 0.25f * dev / (float) juce::jmax<size_t> (1, c.size());
            matcher.report (d);
            bestSim = juce::jmax (acceptedSim, simOf (matcher.bestDist()));
        }
    }
    while (juce::Time::getMillisecondCounterHiRes() - t0 < 30.0);

    const int pct = juce::roundToInt (progress() * 100.0f);
    statusText = phase == Phase::Programs ? u ("Перебираю пресеты плагина: ") + juce::String (pct) + "%"
               : phase == Phase::Sense    ? u ("Изучаю ручки: ") + juce::String (pct) + "%"
                                          : u ("Подбираю звук (попытка ") + juce::String (attempt + 1) + u (" из ") + juce::String (kAttempts)
                                              + u (", цель ") + juce::String (juce::roundToInt (target)) + u ("%): ") + juce::String (pct)
                                              + u ("% · похожесть ") + juce::String (juce::roundToInt (bestSim)) + "%";
    if (onUpdate) onUpdate();
}

void ToneMatch::finishPrograms()
{
    const int prog = bestProg >= 0 ? bestProg : startProg;
    markPending ({ "#program" });
    if (! safe::setProgram (worker.get(), juce::jmax (0, prog))) { crashed ({}); return; }
    if (bestProg < 0 && undoState.getSize() > 0)   // исходный пресет мог быть «несохранённым»
        worker->setStateInformation (undoState.getData(), (int) undoState.getSize());
    if (! measure (senseClip, baseF)) { crashed ({}); return; }
    clearPending();
    log ("programs: " + juce::String (numProgs) + ", best " + juce::String (bestProg)
         + (bestProg >= 0 ? " (" + worker->getProgramName (bestProg) + ")" : juce::String()));
    candidates = collectCandidates (*worker, loadSkip());
    sens.assign ((size_t) candidates.size(), 0.0f);
    senseIdx = 0;
    if (! baseF.valid || candidates.isEmpty()) { verifyOrRetry(); return; }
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
    if (params.isEmpty()) { verifyOrRetry(); return; }
    lastCand.clear();
    initVals = init;
    attempt = 0;
    matcher.start (init, kBudget, (uint32_t) juce::Time::getMillisecondCounter());
    phase = Phase::Search;
}

// Самопроверка: лучший вариант прогоняется на ДРУГОМ куске твоей записи и сравнивается с исходным звуком.
// Засчитывается, только если похожесть выросла хотя бы на kAcceptGain. Попытки идут, пока не достигнута цель:
// каждая следующая уточняет лучший засчитанный вариант (или начинает заново с исходных ручек).
void ToneMatch::verifyOrRetry()
{
    stopTimer();
    auto& ps = worker->getParameters();
    const auto b = matcher.best();
    const bool haveKnobs = params.size() > 0 && b.size() == (size_t) params.size();
    if (haveKnobs)
        for (int k = 0; k < params.size(); ++k)
            if (! safe::setValue (ps[params[k]], b[(size_t) k])) { crashed ({ names[k] }); return; }
    Feat f;
    if (! measure (valClip, f)) { crashed ({}); return; }
    const float sNew = simOf (dist (targetF, f)), sOld = simOf (valStartDist);
    log ("verify attempt " + juce::String (attempt + 1) + ": " + juce::String (sOld, 1) + " -> " + juce::String (sNew, 1)
         + " (target " + juce::String (target, 0) + ")");
    if (sNew >= sOld + kAcceptGain && sNew > acceptedSim)
    {
        acceptedSim = sNew;
        acceptedVals = haveKnobs ? b : std::vector<float>();
    }
    const bool reached = acceptedSim >= target;
    if (! reached && haveKnobs && attempt + 1 < kAttempts)
    {
        ++attempt;
        const bool refine = ! acceptedVals.empty() && (attempt % 3 != 0);   // каждая 3-я — с чистого листа
        const auto& from = refine ? acceptedVals : initVals;
        for (int k = 0; k < params.size(); ++k) safe::setValue (ps[params[k]], from[(size_t) k]);
        lastCand.clear();
        matcher.start (from, kBudget, (uint32_t) juce::Time::getMillisecondCounter() + (uint32_t) attempt * 7919u,
                       refine ? 0.2f : 0.35f + 0.1f * (float) attempt);
        phase = Phase::Search;
        startTimer (1);
        return;
    }
    if (acceptedSim >= 0.0f)
    {
        bestSim = acceptedSim;
        finalVals = acceptedVals;
        finish (true, reached ? juce::String()
                              : u (" Цель ") + juce::String (juce::roundToInt (target)) + u ("% не достигнута, это лучшее из ")
                                  + juce::String (attempt + 1) + u (" попыток."));
        return;
    }
    finish (false, u ("Проверил себя ") + juce::String (attempt + 1) + u (" раз(а): лучше исходного звука (")
                   + juce::String (juce::roundToInt (sOld)) + u ("%) не получилось, оставил как было. Попробуй другой усилитель или пресет, ")
                   + u ("или выдели другой кусок референса."));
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
        const auto& b = finalVals;
        if (b.size() == (size_t) params.size())
            for (int k = 0; k < params.size(); ++k)
                if (params[k] < lp.size())
                {
                    auto* p = lp[params[k]];
                    p->beginChangeGesture();
                    p->setValueNotifyingHost (b[(size_t) k]);
                    p->endChangeGesture();
                }
        statusText = u ("Готово и проверено: похожесть ") + juce::String (juce::roundToInt (startSim)) + u ("% → ")
                   + juce::String (juce::roundToInt (bestSim)) + "%"
                   + (bestProg >= 0 ? u (". Пресет: ") + live->getProgramName (bestProg) : juce::String())
                   + u (". Ручек: ") + juce::String (params.size()) + (useEmb ? u (" (нейросеть)") : juce::String()) + msg;
        log ("done " + juce::String (bestSim, 1) + "%");
        resultState.reset();
        live->getStateInformation (resultState);
        abBefore = false;
    }
    else
    {
        statusText = msg;
        undoState.reset();
        bestSim = 0.0f;
    }
    worker.reset();
    if (onUpdate) onUpdate();
}
