#include "NamMatch.h"
#include "Embedder.h"
#include <juce_events/juce_events.h>

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }
constexpr int kBudget = 60;
constexpr int kAttempts = 4;
constexpr double kSearchSec = 3.0, kValSec = 3.0, kIndexSec = 3.0;
constexpr float kAcceptGain = 1.0f;

struct Feat { std::vector<float> fp, emb; bool valid = false; };

bool measure (gm::NamChain& c, const std::vector<float>& clip, double rate, bool useEmb, Feat& f)
{
    f = {};
    const auto o = c.render (clip, rate);
    f.fp = gm::toneFingerprint (o.data(), (int) o.size(), rate);
    if (useEmb && ! Embedder::get().embed (o.data(), (int) o.size(), rate, f.emb)) f.emb.clear();
    f.valid = ! f.fp.empty() && (! useEmb || ! f.emb.empty());
    return f.valid;
}

float distOf (const Feat& t, const Feat& a, bool useEmb)
{
    if (! a.valid) return 1e3f;
    return useEmb ? gm::kEmbScale * (1.0f - Embedder::cosine (t.emb, a.emb)) : gm::toneDistance (t.fp, a.fp);
}

float simOf (float d, bool useEmb)
{
    if (d >= 1e2f) return 0.0f;
    return useEmb ? juce::jlimit (0.0f, 100.0f, 100.0f * (1.0f - d / gm::kEmbScale)) : gm::similarity (d);
}
}

NamMatch::~NamMatch()
{
    cancel();
    joinThread();
}

void NamMatch::joinThread() { if (th.joinable()) th.join(); }

float NamMatch::progress() const
{
    if (! running.load()) return haveBefore ? 1.0f : 0.0f;
    switch (stage.load())
    {
        case 0:  return 0.4f * lib.progress();
        case 1:  return 0.4f;
        default: return 0.4f + 0.6f * juce::jmin (1.0f, prog.load());
    }
}

void NamMatch::cancel()
{
    if (job != nullptr) job->abort = true;
    lib.cancel();
    if (running.load())
    {
        running = false;
        statusText = u ("Остановлено");
        if (onUpdate) onUpdate();
    }
}

bool NamMatch::start (const Input& input, juce::String& error)
{
    cancel();
    joinThread();
    noticeText.clear();
    if (input.targetFp.size() != (size_t) gm::kFpSize) { error = u ("Сначала загрузи референс и выдели кусок с гитарой"); return false; }
    if (input.guitar.size() < (size_t) (1.0 * input.rate)) { error = u ("Сначала запиши свою гитару (хотя бы 5–10 секунд)"); return false; }
    if (lib.fileCount() == 0) { error = u ("В папке библиотеки нет профилей .nam. Скачай профили и положи их в папку"); return false; }
    in = input;
    useEmb = Embedder::get().available();
    if (! useEmb) noticeText = u ("Нейросеть не загрузилась (") + Embedder::get().error() + u ("), сравниваю простым анализом.");
    // кусок записи для «прослушивания» профилей и для доводки
    const int n = (int) in.guitar.size();
    const int a = gm::densestStart (in.guitar.data(), n, in.rate, kIndexSec);
    std::vector<float> clip (in.guitar.begin() + a, in.guitar.begin() + juce::jmin (n, a + (int) (kIndexSec * in.rate)));
    key = CaptureLibrary::makeKey (clip, in.rate, in.cabKey, useEmb);

    before = currentChoice ? currentChoice() : Choice();
    haveBefore = false;
    abBefore = false;
    bestSim = startSim = 0.0f;
    hitList.clear();
    tunedText.clear();
    running = true;
    stage = 0;
    prog = 0.0f;
    if (lib.upToDate (key)) { afterIndex(); return true; }
    setStatus (u ("Прослушиваю профили твоей гитарой (один раз, потом запомню)..."));
    lib.build (key, std::move (clip), in.rate, in.ir, in.irRate, useEmb, [this] (juce::String err)
    {
        if (! running.load()) return;
        if (err.isNotEmpty()) { running = false; setStatus (err); return; }
        afterIndex();
    });
    return true;
}

// Поиск и доводка в отдельном потоке: движок NAM свой, чужих плагинов нет — FL не рискует
void NamMatch::afterIndex()
{
    stage = 1;
    prog = 0.0f;
    setStatus (u ("Ищу похожие профили..."));
    auto j = std::make_shared<Job>();
    job = j;
    const bool emb = useEmb;
    th = std::thread ([this, j, emb]
    {
        struct Result { bool ok = false; juce::String msg; std::vector<HitInfo> hits; Choice choice; float startS = 0, bestS = 0; juce::String tuned; };
        auto res = std::make_shared<Result>();
        auto finish = [&]
        {
            juce::MessageManager::callAsync ([this, j, res]
            {
                if (j->abort.load() || job != j) return;
                running = false;
                hitList = res->hits;
                if (res->ok)
                {
                    after = res->choice;
                    startSim = res->startS;
                    bestSim = res->bestS;
                    tunedText = res->tuned;
                    haveBefore = true;
                    abBefore = false;
                    if (applyChoice) applyChoice (after);
                }
                statusText = res->msg;
                if (onUpdate) onUpdate();
            });
        };
        // цель: нейросеть по куску референса
        Feat target;
        target.fp = in.targetFp;
        if (emb && ! Embedder::get().embedLong (in.refSlice.data(), (int) in.refSlice.size(), in.refRate, target.emb)) { res->msg = u ("Нейросеть не смогла разобрать референс"); finish(); return; }
        target.valid = true;
        const auto ranked = lib.rank (target.emb, target.fp, emb);
        if (ranked.empty()) { res->msg = u ("Не нашёл подходящих профилей (ни один не прослушался)"); finish(); return; }
        for (size_t i = 0; i < ranked.size() && i < 10; ++i)
        {
            HitInfo h;
            h.path = lib.entry (ranked[i].index).path;
            h.name = CaptureLibrary::niceName (h.path);
            h.sim = simOf (ranked[i].dist, emb);
            res->hits.push_back (h);
        }
        if (j->abort.load()) return;
        juce::String path = in.tunePath.isNotEmpty() ? in.tunePath : res->hits.front().path;
        const float rankSim = simOf (ranked.front().dist, emb);
        for (auto& r : ranked) if (lib.entry (r.index).path == path) { res->startS = simOf (r.dist, emb); break; }
        stage = 2;
        attemptNo = 0;
        prog = 0.0f;

        gm::NamChain chain;
        std::string err;
        if (! chain.load (path.toStdString(), err)) { res->msg = u ("Профиль не открылся: ") + juce::String (err); finish(); return; }
        chain.setCab (in.ir, in.irRate);
        // куски записи: поиск и самопроверка — разные места
        const int n = (int) in.guitar.size();
        const int a = gm::densestStart (in.guitar.data(), n, in.rate, kSearchSec);
        const int aEnd = juce::jmin (n, a + (int) (kSearchSec * in.rate));
        std::vector<float> searchClip (in.guitar.begin() + a, in.guitar.begin() + aEnd), valClip = searchClip;
        {
            std::vector<float> rest (in.guitar.begin(), in.guitar.begin() + a);
            rest.insert (rest.end(), in.guitar.begin() + aEnd, in.guitar.end());
            if (rest.size() >= (size_t) (2.0 * in.rate))
            {
                const int v = gm::densestStart (rest.data(), (int) rest.size(), in.rate, kValSec);
                valClip.assign (rest.begin() + v, rest.begin() + juce::jmin ((int) rest.size(), v + (int) (kValSec * in.rate)));
            }
        }
        res->choice = { path, gm::ToneKnobs() };
        Feat f;
        if (! measure (chain, valClip, in.rate, emb, f)) { res->msg = u ("Профиль молчит"); finish(); return; }
        const float sOld = simOf (distOf (target, f, emb), emb);
        res->startS = sOld;
        res->bestS = sOld;
        res->ok = true;

        gm::ToneKnobs flat;
        float init[4];
        flat.toUnit (init);
        const std::vector<float> initV (init, init + 4);
        gm::Matcher m;
        std::vector<float> accepted;
        float acceptedSim = -1.0f;
        int att = 0;
        for (; att < kAttempts && ! j->abort.load(); ++att)
        {
            attemptNo = att + 1;
            const bool refine = ! accepted.empty() && att % 3 != 0;
            const auto& from = refine ? accepted : initV;
            m.start (from, kBudget, (uint32_t) juce::Time::getMillisecondCounter() + (uint32_t) att * 7919u, refine ? 0.2f : 0.45f);
            std::vector<float> c;
            while (! j->abort.load() && m.next (c))
            {
                chain.setKnobs (gm::ToneKnobs::fromUnit (c.data()));
                Feat g;
                float d = measure (chain, searchClip, in.rate, emb, g) ? distOf (target, g, emb) : 1e3f;
                float dev = 0.0f;
                for (size_t k = 0; k < c.size(); ++k) dev += std::abs (c[k] - initV[k]);
                d += 0.1f * dev / (float) c.size();
                m.report (d);
                prog = ((float) att + m.progress()) / (float) kAttempts;
            }
            if (j->abort.load()) return;
            const auto best = m.best();
            if (best.size() != 4) break;
            chain.setKnobs (gm::ToneKnobs::fromUnit (best.data()));
            Feat v;
            if (! measure (chain, valClip, in.rate, emb, v)) break;
            const float sNew = simOf (distOf (target, v, emb), emb);
            if (sNew >= sOld + kAcceptGain && sNew > acceptedSim) { acceptedSim = sNew; accepted = best; }
            if (acceptedSim >= in.target) { ++att; break; }
        }
        if (j->abort.load()) return;
        juce::String msg = u ("Профиль «") + CaptureLibrary::niceName (path) + u ("»: похожесть ") + juce::String (juce::roundToInt (sOld));
        if (acceptedSim >= 0.0f)
        {
            res->choice.knobs = gm::ToneKnobs::fromUnit (accepted.data());
            res->bestS = acceptedSim;
            msg += u ("% → ") + juce::String (juce::roundToInt (acceptedSim)) + u ("% после доводки (") + juce::String (att) + u (" попыт.)");
            if (acceptedSim < in.target) msg += u ("; цель ") + juce::String (juce::roundToInt (in.target)) + u ("% не достигнута");
            msg += ".";
            const auto k = res->choice.knobs;
            res->tuned = "gain " + juce::String (k.inDb, 1) + " dB, bass " + juce::String (k.bass, 1) + ", mid " + juce::String (k.mid, 1) + ", treble " + juce::String (k.treble, 1);
        }
        else
        {
            res->bestS = sOld;
            msg += u ("%. Доводка не улучшила, оставил как есть.");
        }
        (void) rankSim;
        res->msg = msg;
        finish();
    });
}

void NamMatch::undo()
{
    if (! haveBefore) return;
    if (applyChoice) applyChoice (before);
    haveBefore = false;
    abBefore = false;
    statusText = u ("Вернул как было");
    if (onUpdate) onUpdate();
}

void NamMatch::toggleAB()
{
    if (! haveBefore) return;
    abBefore = ! abBefore;
    if (applyChoice) applyChoice (abBefore ? before : after);
    statusText = abBefore ? u ("Сейчас звучит: БЫЛО (до подбора)") : u ("Сейчас звучит: СТАЛО (после подбора)");
    if (onUpdate) onUpdate();
}
