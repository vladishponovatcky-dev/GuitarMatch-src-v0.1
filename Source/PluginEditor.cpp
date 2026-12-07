#include "PluginEditor.h"

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }

juce::String timeStr (double s)
{
    const int m = (int) (s / 60.0);
    return juce::String (m) + ":" + juce::String (s - m * 60.0, 1).paddedLeft ('0', 4);
}

const char* presetFor (int cls)
{
    return cls == 0 ? "GM Clean" : (cls == 1 ? "GM Crunch" : "GM High Gain");
}

const char* classRu (int cls)
{
    return cls == 0 ? "чистый" : (cls == 1 ? "кранч (лёгкий перегруз)" : "хай-гейн (сильный перегруз)");
}
}

// ================= WaveView =================
void WaveView::setAudio (const std::vector<float>& x, double rate)
{
    peaks.assign (1200, 0.0f);
    length = rate > 0.0 ? (double) x.size() / rate : 0.0;
    if (x.empty()) { repaint(); return; }
    const size_t per = juce::jmax<size_t> (1, x.size() / peaks.size());
    float mx = 1e-6f;
    for (size_t c = 0; c < peaks.size(); ++c)
    {
        float m = 0.0f;
        for (size_t i = c * per; i < juce::jmin (x.size(), (c + 1) * per); ++i) m = juce::jmax (m, std::abs (x[i]));
        peaks[c] = m;
        mx = juce::jmax (mx, m);
    }
    for (auto& p : peaks) p /= mx;
    repaint();
}

double WaveView::xToSec (float x) const { return juce::jlimit (0.0, length, (double) x / juce::jmax (1, getWidth()) * length); }
float WaveView::secToX (double s) const { return length > 0.0 ? (float) (s / length * getWidth()) : 0.0f; }

void WaveView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (Theme::panel);
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (dragHover ? Theme::accent : juce::Colours::black.withAlpha (0.5f));
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, dragHover ? 2.0f : 1.0f);
    if (length <= 0.0)
    {
        g.setColour (Theme::dim);
        g.setFont (Theme::font (13.0f));
        g.drawFittedText (emptyText, getLocalBounds().reduced (16, 4), juce::Justification::centred, 3);
        return;
    }
    if (selectable && selB > selA)
    {
        const float a = secToX (selA), b = secToX (selB);
        g.setColour (Theme::accent.withAlpha (0.12f));
        g.fillRect (a, r.getY(), b - a, r.getHeight());
        g.setColour (Theme::accent.withAlpha (0.8f));
        g.drawVerticalLine ((int) a, r.getY(), r.getBottom());
        g.drawVerticalLine ((int) b, r.getY(), r.getBottom());
    }
    const float mid = r.getCentreY(), h = r.getHeight() * 0.45f;
    const int w = getWidth();
    for (int px = 0; px < w; ++px)
    {
        const size_t c0 = (size_t) ((double) px / w * peaks.size()), c1 = juce::jmax (c0 + 1, (size_t) ((double) (px + 1) / w * peaks.size()));
        float m = 0.0f;
        for (size_t c = c0; c < juce::jmin (c1, peaks.size()); ++c) m = juce::jmax (m, peaks[c]);
        const double sec = (double) px / w * length;
        const bool in = ! selectable || (sec >= selA && sec <= selB);
        g.setColour (in ? Theme::accent.withAlpha (0.85f) : Theme::dim.withAlpha (0.45f));
        g.drawVerticalLine (px, mid - m * h, mid + m * h + 1.0f);
    }
    if (play >= 0.0)
    {
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.drawVerticalLine ((int) secToX (play), r.getY(), r.getBottom());
    }
}

void WaveView::mouseDown (const juce::MouseEvent& e)
{
    if (length <= 0.0) { if (onClickEmpty) onClickEmpty(); return; }
    if (! selectable) return;
    downSec = xToSec ((float) e.x);
    dragging = false;
}

void WaveView::mouseDrag (const juce::MouseEvent& e)
{
    if (! selectable || length <= 0.0) return;
    dragging = true;
    selA = juce::jmin (downSec, xToSec ((float) e.x));
    selB = juce::jmax (downSec, xToSec ((float) e.x));
    repaint();
}

void WaveView::mouseUp (const juce::MouseEvent&)
{
    if (dragging && onSelect) onSelect (selA, selB);
    dragging = false;
}

void WaveView::mouseDoubleClick (const juce::MouseEvent&)
{
    if (! selectable || length <= 0.0) return;
    selA = 0.0; selB = length;
    if (onSelect) onSelect (selA, selB);
}

// ================= Окно =================
GuitarMatchEditor::GuitarMatchEditor (GuitarMatchProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    Theme::apply (true);
    laf.refresh();
    setLookAndFeel (&laf);

    // ---- Guitar Rig ----
    addAndMakeVisible (rigBox);
    rigBox.setTextWhenNothingSelected (u ("Выбери Guitar Rig 6..."));
    rigBox.onChange = [this]
    {
        const int i = rigBox.getSelectedId() - 1;
        if (i < 0 || i >= rigList.size()) return;
        if (proc.rig.isActive() && proc.rig.getDescription().fileOrIdentifier == rigList[i].fileOrIdentifier) return;
        error = u ("Загружаю ") + rigList[i].name + "...";
        updateAll();
        juce::Component::SafePointer<GuitarMatchEditor> safe (this);
        proc.loadRig (rigList[i], [safe] (const juce::String& err)
        {
            if (safe == nullptr) return;
            safe->error = err.isEmpty() ? juce::String() : u ("Ошибка: ") + err;
            safe->updateAll();
            if (err.isEmpty()) safe->openRig();
        });
    };
    addAndMakeVisible (openBtn);
    openBtn.setButtonText (u ("Открыть Guitar Rig"));
    Theme::setStyle (openBtn, "primary");
    openBtn.onClick = [this] { openRig(); };
    addAndMakeVisible (scanBtn);
    scanBtn.setButtonText (u ("Найти плагины"));
    scanBtn.setTooltip (u ("Заново найти установленные VST3 (если Guitar Rig нет в списке)"));
    scanBtn.onClick = [this]
    {
        juce::Component::SafePointer<GuitarMatchEditor> safe (this);
        FxLibrary::get().startScan ([safe] { if (safe != nullptr) safe->refreshRigList(); });
        updateAll();
    };
    proc.rig.beforeUnload = [this] { rigWin.reset(); };

    // ---- референс ----
    addAndMakeVisible (refView);
    refView.emptyText = u ("Перетащи сюда трек (wav, mp3, flac) или нажми «Загрузить трек».\nПотом мышью выдели кусок, где гитара звучит почти одна.");
    refView.onClickEmpty = [this] { chooseFile (true); };
    refView.onSelect = [this] (double a, double b) { proc.setSelection (a, b); };
    for (auto* b : { &loadRefBtn, &allBtn, &previewBtn, &recBtn, &loadDiBtn, &matchBtn, &stopBtn, &undoBtn })
        addAndMakeVisible (b);
    loadRefBtn.setButtonText (u ("Загрузить трек"));
    loadRefBtn.onClick = [this] { chooseFile (true); };
    allBtn.setButtonText (u ("Весь трек"));
    allBtn.onClick = [this] { proc.setSelection (0.0, 1e9); };
    previewBtn.onClick = [this] { proc.setPreview (! proc.isPreviewing()); updateAll(); };
    for (auto* l : { &refInfo, &hint, &diInfo, &status, &tuned, &footer }) addAndMakeVisible (l);
    styleLabel (refInfo, 13.0f, true);
    styleLabel (hint, 13.5f, false);
    hint.setColour (juce::Label::textColourId, Theme::accentText);

    // ---- гитара ----
    addAndMakeVisible (diView);
    diView.selectable = false;
    diView.emptyText = u ("Здесь будет запись твоей гитары");
    recBtn.onClick = [this]
    {
        if (proc.isRecording()) proc.stopRecording();
        else { proc.setPreview (false); proc.startRecording(); }
        updateAll();
    };
    loadDiBtn.setButtonText (u ("Из файла"));
    loadDiBtn.setTooltip (u ("Взять чистую запись гитары (DI) из файла"));
    loadDiBtn.onClick = [this] { chooseFile (false); };
    styleLabel (diInfo, 13.0f, true);

    // ---- подбор ----
    matchBtn.setButtonText (u ("Подобрать звук"));
    Theme::setStyle (matchBtn, "primary");
    Theme::setIcon (matchBtn, "play");
    matchBtn.onClick = [this]
    {
        proc.setPreview (false);
        if (proc.isRecording()) proc.stopRecording();
        juce::String err;
        error.clear();
        if (! proc.match.start (proc.rig, proc.guitarAudio(), proc.guitarRate(), proc.refPrint(), err)) error = err;
        updateAll();
    };
    stopBtn.setButtonText (u ("Стоп"));
    Theme::setIcon (stopBtn, "stop");
    stopBtn.onClick = [this] { proc.match.cancel(); };
    undoBtn.setButtonText (u ("Вернуть как было"));
    undoBtn.onClick = [this] { proc.match.undo (proc.rig); };
    styleLabel (status, 13.5f, false);
    styleLabel (tuned, 12.0f, true);
    tuned.setJustificationType (juce::Justification::topLeft);
    styleLabel (footer, 12.0f, true);
    footer.setText (u ("Сохранить звук: в окне Guitar Rig нажми Save. Это обычный пресет Guitar Rig, он откроется и без Guitar Match."),
                    juce::dontSendNotification);

    proc.onChanged = [this] { updateAll(); };
    setSize (900, 640);

    refreshRigList();
    if (FxLibrary::get().effects().isEmpty() && ! FxLibrary::get().isScanning())
    {
        juce::Component::SafePointer<GuitarMatchEditor> safe (this);
        FxLibrary::get().startScan ([safe] { if (safe != nullptr) safe->refreshRigList(); });
    }
    lastRefSize = lastDiSize = -1;
    updateAll();
    startTimerHz (30);
}

GuitarMatchEditor::~GuitarMatchEditor()
{
    stopTimer();
    proc.onChanged = nullptr;
    proc.rig.beforeUnload = nullptr;
    rigWin.reset();
    setLookAndFeel (nullptr);
}

void GuitarMatchEditor::styleLabel (juce::Label& l, float size, bool dimmed)
{
    l.setFont (Theme::font (size));
    l.setColour (juce::Label::textColourId, dimmed ? Theme::dim : Theme::text);
    l.setJustificationType (juce::Justification::centredLeft);
    l.setMinimumHorizontalScale (0.8f);
}

void GuitarMatchEditor::refreshRigList()
{
    rigList = FxLibrary::get().effects();
    rigBox.clear (juce::dontSendNotification);
    int sel = 0;
    for (int i = 0; i < rigList.size(); ++i)
    {
        rigBox.addItem (rigList[i].name + (rigList[i].manufacturerName.isNotEmpty() ? "  (" + rigList[i].manufacturerName + ")" : juce::String()), i + 1);
        if (proc.rig.isActive() && rigList[i].fileOrIdentifier == proc.rig.getDescription().fileOrIdentifier
            && rigList[i].name == proc.rig.getDescription().name) sel = i + 1;
    }
    if (sel > 0) rigBox.setSelectedId (sel, juce::dontSendNotification);
    else if (! proc.rig.isActive())
    {
        juce::PluginDescription gr;
        if (FxLibrary::get().findGuitarRig (gr))
            for (int i = 0; i < rigList.size(); ++i)
                if (rigList[i].fileOrIdentifier == gr.fileOrIdentifier && rigList[i].name == gr.name)
                {
                    rigBox.setSelectedId (i + 1, juce::sendNotificationAsync);   // сам загрузит Guitar Rig
                    break;
                }
    }
    updateAll();
}

void GuitarMatchEditor::openRig()
{
    auto* inst = proc.rig.getInstance();
    if (inst == nullptr) return;
    if (rigWin != nullptr)
    {
        if (rigWin->isMinimised()) rigWin->setMinimised (false);
        rigWin->toFront (true);
        return;
    }
    juce::Component::SafePointer<GuitarMatchEditor> safe (this);
    rigWin = std::make_unique<FxWindow> (*inst, [safe]
    {
        juce::MessageManager::callAsync ([safe] { if (safe != nullptr) { safe->rigWin.reset(); safe->updateAll(); } });
    });
}

void GuitarMatchEditor::chooseFile (bool reference)
{
    chooser = std::make_unique<juce::FileChooser> (reference ? u ("Трек с гитарой") : u ("Чистая запись гитары"),
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.wav;*.mp3;*.flac;*.aif;*.aiff;*.ogg");
    juce::Component::SafePointer<GuitarMatchEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe, reference] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || ! fc.getResult().existsAsFile()) return;
        if (reference) safe->loadRef (fc.getResult());
        else
        {
            juce::String err;
            safe->error = safe->proc.loadGuitar (fc.getResult(), err) ? juce::String() : err;
            safe->updateAll();
        }
    });
}

void GuitarMatchEditor::loadRef (const juce::File& f)
{
    juce::String err;
    error = proc.loadReference (f, err) ? juce::String() : err;
    updateAll();
}

bool GuitarMatchEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;mp3;flac;aif;aiff;ogg")) return true;
    return false;
}

void GuitarMatchEditor::filesDropped (const juce::StringArray& files, int, int)
{
    refView.dragHover = false;
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;mp3;flac;aif;aiff;ogg")) { loadRef (juce::File (f)); break; }
}

// ---------------- обновление ----------------
void GuitarMatchEditor::updateAll()
{
    const bool rigOn = proc.rig.isActive();
    const bool run = proc.match.isRunning();
    auto& lib = FxLibrary::get();

    openBtn.setEnabled (rigOn);
    scanBtn.setEnabled (! lib.isScanning());
    rigBox.setEnabled (! run);

    // референс
    if ((int) proc.refAudio().size() != lastRefSize)
    {
        lastRefSize = (int) proc.refAudio().size();
        refView.setAudio (proc.refAudio(), proc.refRate());
    }
    refView.setSelection (proc.selStart(), proc.selEnd());
    const bool hasRef = ! proc.refAudio().empty();
    allBtn.setEnabled (hasRef);
    previewBtn.setEnabled (hasRef && ! proc.isRecording());
    previewBtn.setButtonText (proc.isPreviewing() ? u ("Стоп") : u ("Слушать кусок"));
    Theme::setIcon (previewBtn, proc.isPreviewing() ? "stop" : "play");
    if (hasRef)
        refInfo.setText (proc.refFile().getFileName() + "   ·   " + timeStr (proc.selStart()) + " – " + timeStr (proc.selEnd())
                         + "  (" + juce::String (proc.selEnd() - proc.selStart(), 1) + u (" с)   ·   двойной клик = весь трек"),
                         juce::dontSendNotification);
    else refInfo.setText ({}, juce::dontSendNotification);
    if (proc.refGainClass() >= 0)
        hint.setText (u ("Звук похож на: ") + u (classRu (proc.refGainClass())) + u (". Загрузи в Guitar Rig базовый пресет «")
                      + presetFor (proc.refGainClass()) + u ("» (или свой похожий), потом жми «Подобрать звук»."), juce::dontSendNotification);
    else hint.setText (hasRef ? u ("В выделенном куске почти тишина: выдели место, где играет гитара.") : juce::String(), juce::dontSendNotification);

    // гитара
    if ((int) proc.guitarAudio().size() != lastDiSize && ! proc.isRecording())
    {
        lastDiSize = (int) proc.guitarAudio().size();
        diView.setAudio (proc.guitarAudio(), proc.guitarRate());
    }
    recBtn.setButtonText (proc.isRecording() ? u ("Стоп записи") : u ("Записать гитару"));
    Theme::setIcon (recBtn, proc.isRecording() ? "stop" : "plus");
    Theme::setStyle (recBtn, proc.isRecording() ? "primary" : "");
    recBtn.setEnabled (! run);
    loadDiBtn.setEnabled (! run && ! proc.isRecording());
    if (proc.isRecording())
        diInfo.setText (u ("Идёт запись: ") + juce::String (proc.recordedSeconds(), 1) + u (" с из 30. Играй чисто, без перегруза в FL."), juce::dontSendNotification);
    else if (! proc.guitarAudio().empty())
    {
        juce::String t = u ("Записано ") + juce::String ((double) proc.guitarAudio().size() / proc.guitarRate(), 1) + u (" с");
        if (proc.guitarPrint().empty()) t << u (". Слишком тихо, запиши громче");
        else if (gm::gainClass (proc.guitarPrint()) == 2) t << u (". Похоже, запись уже с перегрузом: для подбора лучше чистая гитара");
        diInfo.setText (t, juce::dontSendNotification);
    }
    else diInfo.setText (u ("Нажми «Записать гитару» и сыграй 10–20 секунд. Звук берётся с этого канала до Guitar Rig."), juce::dontSendNotification);

    // подбор
    matchBtn.setEnabled (rigOn && ! run && ! proc.isRecording());
    stopBtn.setVisible (run);
    undoBtn.setVisible (! run && proc.match.canUndo());
    juce::String st;
    if (error.isNotEmpty()) st = error;
    else if (lib.isScanning()) st = u ("Ищу плагины: ") + juce::String (juce::roundToInt (lib.progress() * 100.0f)) + "%  " + lib.currentFile();
    else if (! rigOn) st = rigList.isEmpty() ? u ("Guitar Rig не найден: нажми «Найти плагины»") : u ("Выбери Guitar Rig 6 в списке сверху");
    else if (proc.match.status().isNotEmpty()) st = proc.match.status();
    else st = u ("Готов к подбору");
    status.setText (st, juce::dontSendNotification);
    status.setColour (juce::Label::textColourId, error.isNotEmpty() ? Theme::removeCol : Theme::text);
    const auto names = proc.match.tunedNames();
    tuned.setText (names.isEmpty() ? juce::String() : u ("Ручки: ") + names.joinIntoString (", "), juce::dontSendNotification);
    repaint();
}

void GuitarMatchEditor::timerCallback()
{
    // запись закончилась сама (30 с) — сохранить
    if (! proc.isRecording() && recBtn.getButtonText() == u ("Стоп записи")) proc.stopRecording();
    if (proc.isRecording() || FxLibrary::get().isScanning()) updateAll();
    refView.setPlayhead (proc.isPreviewing() ? proc.previewSeconds() : -1.0);
    repaint (meterArea);
    if (proc.match.isRunning()) repaint (barArea);
}

// ---------------- рисование ----------------
void GuitarMatchEditor::sectionTitle (juce::Graphics& g, juce::Rectangle<int> card, const char* title)
{
    g.setColour (Theme::dim);
    g.setFont (Theme::spaced (11.0f));
    g.drawText (u (title), card.getX() + 18, card.getY() + 10, card.getWidth() - 36, 18, juce::Justification::centredLeft);
}

void GuitarMatchEditor::paint (juce::Graphics& g)
{
    g.fillAll (Theme::bg);
    g.setColour (Theme::text);
    g.setFont (Theme::spaced (18.0f));
    g.drawText ("GUITAR MATCH", 24, 14, 300, 28, juce::Justification::centredLeft);
    g.setColour (Theme::dim);
    g.setFont (Theme::font (12.0f));
    g.drawText (u ("v0.1 · подбор звука Guitar Rig по референсу"), 210, 14, 400, 28, juce::Justification::centredLeft);

    for (auto c : { rigCard, refCard, diCard, matchCard })
    {
        Theme::drawCard (g, c.toFloat());
        for (auto pt : { c.getTopLeft().translated (9, 9), c.getTopRight().translated (-9, 9),
                         c.getBottomLeft().translated (9, -9), c.getBottomRight().translated (-9, -9) })
            Theme::drawScrew (g, (float) pt.x, (float) pt.y, 3.5f);
    }
    sectionTitle (g, rigCard, "GUITAR RIG");
    sectionTitle (g, refCard, "РЕФЕРЕНС");
    sectionTitle (g, diCard, "ТВОЯ ГИТАРА");
    sectionTitle (g, matchCard, "ПОДБОР");

    // уровень входа
    {
        auto m = meterArea.toFloat();
        g.setColour (Theme::panel);
        g.fillRoundedRectangle (m, 3.0f);
        const float lv = juce::jlimit (0.0f, 1.0f, 1.0f + juce::Decibels::gainToDecibels (proc.inputLevel(), -60.0f) / 60.0f);
        g.setColour (proc.inputLevel() > 0.98f ? Theme::removeCol : (proc.isRecording() ? Theme::removeCol.withAlpha (0.8f) : Theme::addCol));
        g.fillRoundedRectangle (m.withWidth (m.getWidth() * lv), 3.0f);
    }
    // прогресс и похожесть
    {
        auto b = barArea.toFloat();
        g.setColour (Theme::panel);
        g.fillRoundedRectangle (b, 4.0f);
        const float pr = proc.match.isRunning() ? proc.match.progress() : (proc.match.canUndo() ? 1.0f : 0.0f);
        if (pr > 0.0f)
        {
            g.setColour (Theme::accent.withAlpha (0.85f));
            g.fillRoundedRectangle (b.withWidth (b.getWidth() * pr), 4.0f);
        }
    }
}

void GuitarMatchEditor::resized()
{
    auto area = getLocalBounds().reduced (16);
    area.removeFromTop (40);
    footer.setBounds (area.removeFromBottom (22).reduced (6, 0));
    area.removeFromBottom (6);

    rigCard = area.removeFromTop (88);
    area.removeFromTop (12);
    {
        auto r = rigCard.reduced (18).withTrimmedTop (22);
        rigBox.setBounds (r.removeFromLeft (360).withSizeKeepingCentre (360, 34));
        r.removeFromLeft (12);
        openBtn.setBounds (r.removeFromLeft (190).withSizeKeepingCentre (190, 36));
        r.removeFromLeft (8);
        scanBtn.setBounds (r.removeFromLeft (150).withSizeKeepingCentre (150, 36));
    }

    refCard = area.removeFromTop (228);
    area.removeFromTop (12);
    {
        auto r = refCard.reduced (18).withTrimmedTop (22);
        refView.setBounds (r.removeFromTop (100));
        r.removeFromTop (10);
        auto row = r.removeFromTop (34);
        loadRefBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (8);
        allBtn.setBounds (row.removeFromLeft (110));
        row.removeFromLeft (8);
        previewBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (12);
        refInfo.setBounds (row);
        r.removeFromTop (6);
        hint.setBounds (r);
    }

    diCard = area.removeFromLeft (area.getWidth() / 2 - 6);
    area.removeFromLeft (12);
    matchCard = area;
    {
        auto r = diCard.reduced (18).withTrimmedTop (22);
        diView.setBounds (r.removeFromTop (52));
        r.removeFromTop (6);
        meterArea = r.removeFromTop (6);
        r.removeFromTop (10);
        auto row = r.removeFromTop (34);
        recBtn.setBounds (row.removeFromLeft (170));
        row.removeFromLeft (8);
        loadDiBtn.setBounds (row.removeFromLeft (110));
        r.removeFromTop (4);
        diInfo.setBounds (r);
    }
    {
        auto r = matchCard.reduced (18).withTrimmedTop (22);
        auto row = r.removeFromTop (38);
        matchBtn.setBounds (row.removeFromLeft (190));
        row.removeFromLeft (8);
        stopBtn.setBounds (row.removeFromLeft (100));
        undoBtn.setBounds (stopBtn.getBounds().withWidth (170));
        r.removeFromTop (10);
        barArea = r.removeFromTop (8);
        r.removeFromTop (6);
        status.setBounds (r.removeFromTop (22));
        tuned.setBounds (r);
    }
}
