#include "CaptureLibrary.h"
#include "Core/Tone.h"
#include "Embedder.h"
#include "Amp/NamChain.h"
#include <juce_events/juce_events.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
constexpr int kMagic = 0x474d4e32;   // GMN2
}

CaptureLibrary::~CaptureLibrary()
{
    cancel();
    for (auto& t : threads) if (t.second.joinable()) t.second.join();
}

void CaptureLibrary::cancel()
{
    if (job != nullptr) job->abort = true;
}

void CaptureLibrary::joinFinished()
{
    for (auto it = threads.begin(); it != threads.end();)
    {
        if (! it->first->running.load()) { if (it->second.joinable()) it->second.join(); it = threads.erase (it); }
        else ++it;
    }
}

juce::String CaptureLibrary::niceName (const juce::String& path)
{
    return juce::File (path).getFileNameWithoutExtension().replaceCharacters ("_", " ");
}

void CaptureLibrary::setFolder (const juce::File& d)
{
    cancel();
    dir = d;
    entries.clear();
    cacheKey.clear();
    rescan();
    loadCache();
}

void CaptureLibrary::rescan()
{
    files.clear();
    if (dir.isDirectory())
        files = dir.findChildFiles (juce::File::findFiles, true, "*.nam");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getFullPathName() < b.getFullPathName(); });
}

int CaptureLibrary::indexedCount() const
{
    int n = 0;
    for (auto& e : entries) if (! e.bad) ++n;
    return n;
}

juce::String CaptureLibrary::makeKey (const std::vector<float>& clip, double rate, const juce::String& cabKey, bool useEmb)
{
    juce::int64 h = (juce::int64) clip.size() * 1315423911LL + (juce::int64) rate;
    const size_t step = std::max<size_t> (1, clip.size() / 257);
    for (size_t i = 0; i < clip.size(); i += step) h = h * 31 + (juce::int64) std::lround (clip[i] * 100000.0f);
    return juce::String (h) + "|" + cabKey + (useEmb ? "|e" : "|f");
}

bool CaptureLibrary::upToDate (const juce::String& key) const
{
    if (key != cacheKey || (int) entries.size() != files.size() || entries.empty() || indexedCount() == 0) return false;
    for (int i = 0; i < files.size(); ++i)
        if (entries[(size_t) i].path != files[i].getFullPathName() || entries[(size_t) i].size != files[i].getSize()
            || entries[(size_t) i].mtime != files[i].getLastModificationTime().toMilliseconds()) return false;
    return true;
}

juce::File CaptureLibrary::cacheFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Guitar Match").getChildFile ("index")
        .getChildFile (juce::String::toHexString (dir.getFullPathName().hashCode64()) + ".bin");
}

static void writeVec (juce::MemoryOutputStream& o, const std::vector<float>& v)
{
    o.writeInt ((int) v.size());
    if (! v.empty()) o.write (v.data(), v.size() * sizeof (float));
}

static bool readVec (juce::MemoryInputStream& in, std::vector<float>& v)
{
    const int n = in.readInt();
    if (n < 0 || n > 100000) return false;
    v.assign ((size_t) n, 0.0f);
    return n == 0 || in.read (v.data(), n * (int) sizeof (float)) == n * (int) sizeof (float);
}

void CaptureLibrary::saveCache() const
{
    juce::MemoryOutputStream o;
    o.writeInt (kMagic);
    o.writeString (cacheKey);
    o.writeInt ((int) entries.size());
    for (auto& e : entries)
    {
        o.writeString (e.path); o.writeInt64 (e.size); o.writeInt64 (e.mtime); o.writeBool (e.bad);
        writeVec (o, e.emb); writeVec (o, e.fp);
    }
    auto f = cacheFile();
    f.getParentDirectory().createDirectory();
    f.replaceWithData (o.getData(), o.getDataSize());
}

void CaptureLibrary::loadCache()
{
    juce::MemoryBlock mb;
    if (! cacheFile().loadFileAsData (mb)) return;
    juce::MemoryInputStream in (mb, false);
    if (in.readInt() != kMagic) return;
    const auto key = in.readString();
    const int n = in.readInt();
    if (n < 0 || n > 100000) return;
    std::vector<Entry> v;
    for (int i = 0; i < n; ++i)
    {
        Entry e;
        e.path = in.readString(); e.size = in.readInt64(); e.mtime = in.readInt64(); e.bad = in.readBool();
        if (! readVec (in, e.emb) || ! readVec (in, e.fp)) return;
        v.push_back (std::move (e));
    }
    entries = std::move (v);
    cacheKey = key;
}

void CaptureLibrary::build (const juce::String& key, std::vector<float> clip, double rate, std::vector<float> ir, double irRate,
                            bool useEmb, std::function<void (juce::String)> done)
{
    cancel();
    joinFinished();
    auto j = std::make_shared<Job>();
    job = j;
    const auto fl = files;
    const auto old = key == cacheKey ? entries : std::vector<Entry>();
    std::thread th ([j, fl, old, key, clip = std::move (clip), rate, ir = std::move (ir), irRate, useEmb, done, this]() mutable
    {
        auto res = std::make_shared<std::vector<Entry>> (fl.size());
        std::atomic<int> next { 0 }, finished { 0 };
        const int total = fl.size();
        auto work = [&]
        {
            for (int i = next++; i < total; i = next++)
            {
                if (j->abort.load()) break;
                const auto& f = fl[i];
                Entry e;
                e.path = f.getFullPathName();
                e.size = f.getSize();
                e.mtime = f.getLastModificationTime().toMilliseconds();
                bool reused = false;
                for (auto& o : old)
                    if (o.path == e.path && o.size == e.size && o.mtime == e.mtime) { e = o; reused = true; break; }
                if (! reused)
                {
                    gm::NamChain chain;
                    std::string err;
                    if (chain.load (e.path.toStdString(), err))
                    {
                        chain.setCab (ir, irRate);
                        const auto out = chain.render (clip, rate);
                        e.fp = gm::toneFingerprint (out.data(), (int) out.size(), rate);
                        if (useEmb && ! Embedder::get().embed (out.data(), (int) out.size(), rate, e.emb)) e.emb.clear();
                        e.bad = e.fp.empty() || (useEmb && e.emb.empty());
                    }
                    else { e.bad = true; std::fprintf (stderr, "NAM load failed: %s : %s\n", e.path.toRawUTF8(), err.c_str()); }
                }
                (*res)[(size_t) i] = std::move (e);
                j->prog.store ((float) ++finished / (float) juce::jmax (1, total));
            }
        };
        const int nt = juce::jlimit (1, 3, juce::SystemStats::getNumCpus() / 2);
        std::vector<std::thread> pool;
        for (int t = 0; t < nt; ++t) pool.emplace_back (work);
        for (auto& t : pool) t.join();
        const bool aborted = j->abort.load();
        j->running = false;
        juce::MessageManager::callAsync ([this, j, res, key, done, aborted]
        {
            if (aborted || j->abort.load() || job != j) return;
            entries = std::move (*res);
            cacheKey = key;
            if (indexedCount() > 0) saveCache();
            if (done) done (indexedCount() > 0 ? juce::String() : juce::String::fromUTF8 ("Ни один профиль не удалось прослушать (формат .nam не поддерживается?)"));
        });
    });
    threads.emplace_back (j, std::move (th));
}

std::vector<CaptureLibrary::Hit> CaptureLibrary::rank (const std::vector<float>& tEmb, const std::vector<float>& tFp, bool useEmb) const
{
    std::vector<Hit> hits;
    for (int i = 0; i < (int) entries.size(); ++i)
    {
        auto& e = entries[(size_t) i];
        if (e.bad) continue;
        float d;
        if (useEmb)
        {
            if (e.emb.size() != tEmb.size() || tEmb.empty()) continue;
            d = gm::kEmbScale * (1.0f - Embedder::cosine (e.emb, tEmb));
        }
        else
        {
            if (e.fp.size() != tFp.size() || tFp.empty()) continue;
            d = gm::toneDistance (e.fp, tFp);
        }
        hits.push_back ({ i, d });
    }
    std::sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b) { return a.dist < b.dist; });
    return hits;
}
