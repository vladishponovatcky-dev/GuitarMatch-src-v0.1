#include "PluginEditor.h"

namespace
{
juce::String u (const char* s) { return juce::String::fromUTF8 (s); }

// ---- палитра «педалборда» ----
const juce::Colour kBg (0xff1a1a1c), kBar (0xff141416), kLabel (0xffd8d8d8), kDim (0xff8a8a8e);
const juce::Colour kRefCol (0xff5d8a90), kDiCol (0xffc4c4c2), kMatchCol (0xffd5643c);
const juce::Colour kLcd (0xffa3b09f), kLcdInk (0xff1f2a24), kCream (0xffe6e0d2), kLed (0xffb27cff), kRed (0xffff3b30);

juce::String timeStr (double s)
{
    const int m = (int) (s / 60.0);
    return juce::String (m) + ":" + juce::String (s - m * 60.0, 1).paddedLeft ('0', 4);
}

const char* presetFor (int cls) { return cls == 0 ? "GM Clean" : (cls == 1 ? "GM Crunch" : "GM High Gain"); }
const char* classRu (int cls) { return cls == 0 ? "чистый" : (cls == 1 ? "кранч" : "хай-гейн"); }

juce::Font titleFont (float h) { return Theme::font (h).withExtraKerningFactor (0.06f); }

void drawLcd (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (juce::Colours::black.withAlpha (0.55f));
    g.fillRoundedRectangle (r.expanded (3.0f), 6.0f);
    g.setGradientFill (juce::ColourGradient (kLcd.brighter (0.08f), r.getX(), r.getY(), kLcd.darker (0.12f), r.getX(), r.getBottom(), false));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (juce::Colours::black.withAlpha (0.25f));
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
}

// Педаль: тень, «шлифованный» металл, нижняя плита, гнёзда по бокам, надпись, светодиод
void drawPedal (juce::Graphics& g, juce::Rectangle<int> ri, juce::Colour col, const char* title, bool darkText, bool led, juce::Colour ledCol)
{
    auto r = ri.toFloat();
    // гнёзда
    g.setColour (juce::Colour (0xff111113));
    const float jy = r.getY() + r.getHeight() * 0.58f;
    g.fillRoundedRectangle (r.getX() - 7.0f, jy - 14.0f, 9.0f, 28.0f, 2.0f);
    g.fillRoundedRectangle (r.getRight() - 2.0f, jy - 14.0f, 9.0f, 28.0f, 2.0f);
    juce::Path body;
    body.addRoundedRectangle (r, 14.0f);
    juce::DropShadow (juce::Colours::black.withAlpha (0.75f), 28, { 0, 14 }).drawForPath (g, body);
    // нижняя плита
    g.setColour (col.darker (0.9f));
    g.fillRoundedRectangle (r.withTrimmedTop (r.getHeight() - 30.0f).translated (0.0f, 8.0f), 12.0f);
    g.setGradientFill (juce::ColourGradient (col.brighter (0.1f), r.getX(), r.getY(), col.darker (0.12f), r.getX(), r.getBottom(), false));
    g.fillPath (body);
    // шлифовка: тонкие вертикальные штрихи
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (body);
        juce::Random rnd (ri.getX() * 31 + ri.getWidth());
        for (float x = r.getX(); x < r.getRight(); x += 1.0f)
        {
            const float a = rnd.nextFloat() * 0.06f;
            g.setColour ((rnd.nextBool() ? juce::Colours::white : juce::Colours::black).withAlpha (a));
            g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
        }
    }
    g.setColour (juce::Colours::white.withAlpha (0.25f));
    g.drawLine (r.getX() + 14.0f, r.getY() + 1.0f, r.getRight() - 14.0f, r.getY() + 1.0f, 1.0f);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.drawRoundedRectangle (r, 14.0f, 1.0f);
    // название
    g.setColour (darkText ? juce::Colour (0xff2a2a2a) : juce::Colours::white);
    g.setFont (titleFont (r.getWidth() > 300.0f ? 34.0f : 28.0f));
    g.drawText (u (title), r.withY (r.getY() + r.getHeight() - 118.0f).withHeight (40.0f), juce::Justification::centred);
    // светодиод
    const float lx = r.getCentreX(), ly = r.getY() + r.getHeight() - 128.0f;
    if (led)
    {
        g.setColour (ledCol.withAlpha (0.35f));
        g.fillEllipse (lx - 9.0f, ly - 9.0f, 18.0f, 18.0f);
    }
    g.setColour (led ? ledCol : juce::Colour (0xff3a3340));
    g.fillEllipse (lx - 4.5f, ly - 4.5f, 9.0f, 9.0f);
    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.drawEllipse (lx - 4.5f, ly - 4.5f, 9.0f, 9.0f, 1.0f);
}

// Тёмная ручка с белой риской и точечной шкалой; v — 0..1
void drawKnob (juce::Graphics& g, juce::Rectangle<float> r, float v, juce::Colour dots)
{
    const auto c = r.getCentre();
    const float rad = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
    const float a0 = juce::MathConstants<float>::pi * 1.25f, a1 = juce::MathConstants<float>::pi * 2.75f;
    g.setColour (dots);
    for (int i = 0; i <= 20; ++i)
    {
        const float a = a0 + (a1 - a0) * (float) i / 20.0f;
        const juce::Point<float> p (c.x + std::sin (a) * rad, c.y - std::cos (a) * rad);
        g.fillEllipse (p.x - 1.0f, p.y - 1.0f, 2.0f, 2.0f);
    }
    const float kr = rad * 0.78f;
    juce::Path k;
    k.addEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f);
    juce::DropShadow (juce::Colours::black.withAlpha (0.7f), 8, { 0, 3 }).drawForPath (g, k);
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff4a4a4e), c.x, c.y - kr, juce::Colour (0xff1c1c1f), c.x, c.y + kr, false));
    g.fillPath (k);
    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.drawEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f, 1.2f);
    const float a = a0 + (a1 - a0) * juce::jlimit (0.0f, 1.0f, v);
    g.setColour (juce::Colours::white);
    g.drawLine (c.x + std::sin (a) * kr * 0.35f, c.y - std::cos (a) * kr * 0.35f,
                c.x + std::sin (a) * kr * 0.85f, c.y - std::cos (a) * kr * 0.85f, 2.4f);
}
}

// ================= WaveView (ЖК-экран) =================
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
    g.setGradientFill (juce::ColourGradient (kLcd.brighter (0.08f), 0.0f, 0.0f, kLcd.darker (0.12f), 0.0f, r.getBottom(), false));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (dragHover ? kLed : juce::Colours::black.withAlpha (0.3f));
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, dragHover ? 2.0f : 1.0f);
    if (length <= 0.0)
    {
        g.setColour (kLcdInk.withAlpha (0.75f));
        g.setFont (Theme::fontMed (12.0f));
        g.drawFittedText (emptyText, getLocalBounds().reduced (12, 4), juce::Justification::centred, 4);
        return;
    }
    if (selectable && selB > selA)
    {
        const float a = secToX (selA), b = secToX (selB);
        g.setColour (kLcdInk.withAlpha (0.14f));
        g.fillRect (a, r.getY(), b - a, r.getHeight());
        g.setColour (kLcdInk);
        g.drawVerticalLine ((int) a, r.getY(), r.getBottom());
        g.drawVerticalLine ((int) b, r.getY(), r.getBottom());
    }
    const float mid = r.getCentreY(), h = r.getHeight() * 0.42f;
    const int w = getWidth();
    for (int px = 1; px < w - 1; ++px)
    {
        const size_t c0 = (size_t) ((double) px / w * peaks.size()), c1 = juce::jmax (c0 + 1, (size_t) ((double) (px + 1) / w * peaks.size()));
        float m = 0.0f;
        for (size_t c = c0; c < juce::jmin (c1, peaks.size()); ++c) m = juce::jmax (m, peaks[c]);
        const double sec = (double) px / w * length;
        const bool in = ! selectable || (sec >= selA && sec <= selB);
        g.setColour (kLcdInk.withAlpha (in ? 0.9f : 0.3f));
        g.drawVerticalLine (px, mid - m * h, mid + m * h + 1.0f);
    }
    if (play >= 0.0)
    {
        g.setColour (kLcdInk);
        g.fillRect (secToX (play) - 1.0f, r.getY(), 2.0f, r.getHeight());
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

// ================= Футсвич =================
void Footswitch::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    const auto c = r.getCentre();
    const float R = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
    juce::Path base;
    base.addEllipse (c.x - R, c.y - R, R * 2.0f, R * 2.0f);
    juce::DropShadow (juce::Colours::black.withAlpha (0.6f), 8, { 0, 4 }).drawForPath (g, base);
    // гайка (восьмигранник)
    juce::Path nut;
    for (int i = 0; i < 8; ++i)
    {
        const float a = juce::MathConstants<float>::twoPi * ((float) i + 0.5f) / 8.0f;
        const juce::Point<float> p (c.x + std::cos (a) * R, c.y + std::sin (a) * R);
        if (i == 0) nut.startNewSubPath (p); else nut.lineTo (p);
    }
    nut.closeSubPath();
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xffd9d9db), c.x - R, c.y - R, juce::Colour (0xff6c6c70), c.x + R, c.y + R, false));
    g.fillPath (nut);
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.strokePath (nut, juce::PathStrokeType (1.0f));
    // кнопка
    const float kr = R * (down ? 0.58f : 0.62f);
    juce::Colour top (0xfff2f2f4), bot (0xff8c8c92);
    if (over) { top = top.brighter (0.1f); bot = bot.brighter (0.1f); }
    if (down) std::swap (top, bot);
    g.setGradientFill (juce::ColourGradient (top, c.x, c.y - kr, bot, c.x, c.y + kr, false));
    g.fillEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f);
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.drawEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f, 1.0f);
    if (! isEnabled())
    {
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillEllipse (c.x - R, c.y - R, R * 2.0f, R * 2.0f);
    }
}

// ================= Окно =================
GuitarMatchEditor::GuitarMatchEditor (GuitarMatchProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    Theme::apply (true);
    laf.refresh();
    setLookAndFeel (&laf);

    // ---- голова усилителя ----
    addAndMakeVisible (rigBox);
    rigBox.setTextWhenNothingSelected (u ("Выбери Guitar Rig 6 или Archetype..."));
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
    openBtn.setButtonText (u ("ОТКРЫТЬ"));
    openBtn.setTooltip (u ("Открыть окно усилителя"));
    Theme::setStyle (openBtn, "primary");
    openBtn.onClick = [this] { openRig(); };
    addAndMakeVisible (scanBtn);
    scanBtn.setButtonText (u ("НАЙТИ ПЛАГИНЫ"));
    scanBtn.setTooltip (u ("Заново найти установленные VST3 (если усилителя нет в списке)"));
    scanBtn.onClick = [this]
    {
        juce::Component::SafePointer<GuitarMatchEditor> safe (this);
        FxLibrary::get().startScan ([safe] { if (safe != nullptr) safe->refreshRigList(); });
        updateAll();
    };
    proc.rig.beforeUnload = [this] { rigWin.reset(); };

    // ---- педаль «референс» ----
    addAndMakeVisible (refView);
    refView.emptyText = u ("Перетащи сюда трек (wav, mp3, flac)\nили нажми «Загрузить».\nПотом выдели кусок, где гитара звучит почти одна.");
    refView.onClickEmpty = [this] { chooseFile (true); };
    refView.onSelect = [this] (double a, double b) { proc.setSelection (a, b); };
    for (auto* b : { &loadRefBtn, &allBtn, &stemBtn, &loadDiBtn, &undoBtn, &abBtn }) addAndMakeVisible (b);
    stemBtn.setButtonText (u ("ТОЛЬКО ГИТАРА"));
    stemBtn.setTooltip (u ("Выделить гитару из трека нейросетью Demucs и сравнивать только с ней (до 30 с выделения)"));
    stemBtn.onClick = [this] { proc.setStemWanted (! proc.stemWanted()); updateAll(); };
    for (auto* f : { &previewSw, &recSw, &matchSw }) addAndMakeVisible (f);
    loadRefBtn.setButtonText (u ("ЗАГРУЗИТЬ"));
    loadRefBtn.onClick = [this] { chooseFile (true); };
    allBtn.setButtonText (u ("ВЕСЬ ТРЕК"));
    allBtn.onClick = [this] { proc.setSelection (0.0, 1e9); };
    previewSw.setTooltip (u ("Слушать выделенный кусок (по кругу)"));
    previewSw.onClick = [this] { proc.setPreview (! proc.isPreviewing()); updateAll(); };
    for (auto* l : { &refInfo, &hint, &diInfo, &tuned, &status, &footer }) addAndMakeVisible (l);
    styleLabel (refInfo, 12.0f, juce::Colours::white.withAlpha (0.85f));
    styleLabel (hint, 12.5f, juce::Colours::white);
    hint.setJustificationType (juce::Justification::centredTop);
    refInfo.setJustificationType (juce::Justification::centred);

    // ---- педаль «гитара» ----
    addAndMakeVisible (diView);
    diView.selectable = false;
    diView.emptyText = u ("Нет записи");
    recSw.setTooltip (u ("Записать свою гитару с этого канала (до Guitar Rig)"));
    recSw.onClick = [this]
    {
        if (proc.isRecording()) { proc.stopRecording(); wasRecording = false; }
        else { proc.setPreview (false); proc.startRecording(); }
        updateAll();
    };
    loadDiBtn.setButtonText (u ("ИЗ ФАЙЛА"));
    loadDiBtn.setTooltip (u ("Взять чистую запись гитары (DI) из файла"));
    loadDiBtn.onClick = [this] { chooseFile (false); };
    styleLabel (diInfo, 11.5f, juce::Colour (0xff2a2a2a));
    diInfo.setJustificationType (juce::Justification::centredTop);

    // ---- педаль «подбор» ----
    matchSw.setTooltip (u ("Подобрать звук усилителя под референс (ещё раз — стоп)"));
    matchSw.onClick = [this] { toggleMatch(); };
    undoBtn.setButtonText (u ("ОТМЕНА"));
    undoBtn.setTooltip (u ("Вернуть как было до подбора"));
    undoBtn.onClick = [this] { proc.match.undo (proc.rig); };
    abBtn.setTooltip (u ("Сравнить: переключить звук до / после подбора"));
    abBtn.onClick = [this] { proc.match.toggleAB (proc.rig); };
    styleLabel (tuned, 11.0f, juce::Colours::white.withAlpha (0.9f));
    tuned.setJustificationType (juce::Justification::centredTop);
    addAndMakeVisible (targetKnob);
    targetKnob.caption = u ("ЦЕЛЬ");
    targetKnob.setRange (60.0, 95.0, 1.0);
    targetKnob.setValue (proc.matchTarget, juce::dontSendNotification);
    targetKnob.setDoubleClickReturnValue (true, 85.0);
    targetKnob.setTooltip (u ("Цель похожести: подбор делает до 6 попыток, пока не дойдёт до неё (выше — дольше)"));
    targetKnob.onValueChange = [this] { proc.matchTarget = (float) targetKnob.getValue(); };

    styleLabel (status, 12.0f, kLabel);
    styleLabel (footer, 11.0f, kDim);
    footer.setJustificationType (juce::Justification::centredRight);
    footer.setText (u ("СОХРАНИТЬ ЗВУК: SAVE В ОКНЕ УСИЛИТЕЛЯ"), juce::dontSendNotification);

    proc.onChanged = [this] { updateAll(); };
    setSize (1000, 700);

    refreshRigList();
    if (FxLibrary::get().effects().isEmpty() && ! FxLibrary::get().isScanning())
    {
        juce::Component::SafePointer<GuitarMatchEditor> safe (this);
        FxLibrary::get().startScan ([safe] { if (safe != nullptr) safe->refreshRigList(); });
    }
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

void GuitarMatchEditor::styleLabel (juce::Label& l, float size, juce::Colour c)
{
    l.setFont (Theme::fontMed (size));
    l.setColour (juce::Label::textColourId, c);
    l.setJustificationType (juce::Justification::centredLeft);
    l.setMinimumHorizontalScale (0.75f);
    l.setInterceptsMouseClicks (false, false);
}

void GuitarMatchEditor::toggleMatch()
{
    if (proc.match.isRunning()) { proc.match.cancel(); return; }
    proc.setPreview (false);
    if (proc.isRecording()) { proc.stopRecording(); wasRecording = false; }
    juce::String err;
    error.clear();
    if (proc.separating()) { error = u ("Подожди: ещё выделяю гитару из трека"); updateAll(); return; }
    proc.match.setTarget (proc.matchTarget);
    if (! proc.match.start (proc.rig, proc.guitarAudio(), proc.guitarRate(), proc.refSelection(), proc.refRate(), proc.refPrint(), err)) error = err;
    updateAll();
}

void GuitarMatchEditor::refreshRigList()
{
    rigList = FxLibrary::get().effects();
    rigBox.clear (juce::dontSendNotification);
    int sel = 0;
    bool ampHead = false, otherHead = false;
    for (int i = 0; i < rigList.size(); ++i)
    {
        const bool amp = FxLibrary::ampScore (rigList[i]) > 0;
        if (amp && ! ampHead) { rigBox.addSectionHeading (u ("Усилители")); ampHead = true; }
        if (! amp && ! otherHead) { rigBox.addSectionHeading (u ("Другие эффекты")); otherHead = true; }
        rigBox.addItem (rigList[i].name + (rigList[i].manufacturerName.isNotEmpty() ? "  (" + rigList[i].manufacturerName + ")" : juce::String()), i + 1);
        if (proc.rig.isActive() && rigList[i].fileOrIdentifier == proc.rig.getDescription().fileOrIdentifier
            && rigList[i].name == proc.rig.getDescription().name) sel = i + 1;
    }
    if (sel > 0) rigBox.setSelectedId (sel, juce::dontSendNotification);
    else if (! proc.rig.isActive())
    {
        juce::PluginDescription gr;
        if (FxLibrary::get().findAmp (gr))
            for (int i = 0; i < rigList.size(); ++i)
                if (rigList[i].fileOrIdentifier == gr.fileOrIdentifier && rigList[i].name == gr.name)
                {
                    rigBox.setSelectedId (i + 1, juce::sendNotificationAsync);   // сам загрузит усилитель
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
    previewSw.setEnabled (hasRef && ! proc.isRecording());
    stemBtn.setEnabled (hasRef);
    stemBtn.setToggleState (proc.stemWanted(), juce::dontSendNotification);
    Theme::setStyle (stemBtn, proc.stemWanted() ? "primary" : "");
    if (hasRef)
    {
        juce::String t = proc.refFile().getFileNameWithoutExtension().substring (0, 22) + "  " + timeStr (proc.selStart()) + " - " + timeStr (proc.selEnd());
        if (proc.stemWanted())
        {
            if (proc.separating()) t << u ("  · выделяю гитару ") << juce::roundToInt (proc.sep.progress() * 100.0f) << "%";
            else if (proc.stemReady()) t << u ("  · гитара выделена") << (proc.selEnd() - proc.selStart() > Separator::kMaxSec + 0.1 ? u (" (30 с)") : juce::String());
            else if (proc.stemError().isNotEmpty()) t << "  · " << proc.stemError();
        }
        refInfo.setText (t, juce::dontSendNotification);
    }
    else refInfo.setText ({}, juce::dontSendNotification);
    if (proc.refGainClass() >= 0)
    {
        const bool gr = proc.rig.getName().containsIgnoreCase ("Guitar Rig");
        hint.setText (u ("Звук: ") + u (classRu (proc.refGainClass()))
                      + (gr ? u (". Загрузи в Guitar Rig пресет «") + presetFor (proc.refGainClass()) + u ("» и жми педаль MATCH")
                            : u (". Выбери в плагине такой усилитель и жми педаль MATCH")), juce::dontSendNotification);
    }
    else hint.setText (hasRef ? u ("В выделенном куске почти тишина: выдели место, где играет гитара") : juce::String(), juce::dontSendNotification);

    // гитара
    if ((int) proc.guitarAudio().size() != lastDiSize && ! proc.isRecording())
    {
        lastDiSize = (int) proc.guitarAudio().size();
        diView.setAudio (proc.guitarAudio(), proc.guitarRate());
    }
    recSw.setEnabled (! run);
    loadDiBtn.setEnabled (! run && ! proc.isRecording());
    if (proc.isRecording())
        diInfo.setText (u ("ЗАПИСЬ ") + juce::String (proc.recordedSeconds(), 1) + u (" / 30 с\nиграй чисто, без перегруза"), juce::dontSendNotification);
    else if (! proc.guitarAudio().empty())
    {
        juce::String t = u ("записано ") + juce::String ((double) proc.guitarAudio().size() / proc.guitarRate(), 1) + u (" с");
        if (proc.guitarPrint().empty()) t << u ("\nслишком тихо, запиши громче");
        else if (gm::gainClass (proc.guitarPrint()) == 2) t << u ("\nуже с перегрузом: лучше чистая гитара");
        diInfo.setText (t, juce::dontSendNotification);
    }
    else diInfo.setText (u ("жми педаль и сыграй\n10-20 секунд"), juce::dontSendNotification);

    // подбор
    matchSw.setEnabled (rigOn && ! proc.isRecording());
    targetKnob.setEnabled (! run);
    undoBtn.setVisible (! run && proc.match.canUndo());
    abBtn.setVisible (! run && proc.match.canUndo());
    abBtn.setButtonText (proc.match.showingBefore() ? u ("БЫЛО") : u ("СТАЛО"));
    Theme::setStyle (abBtn, proc.match.showingBefore() ? "" : "primary");
    const auto names = proc.match.tunedNames();
    tuned.setText (names.isEmpty() ? proc.match.notice() : names.joinIntoString (", "), juce::dontSendNotification);

    juce::String st;
    if (error.isNotEmpty()) st = error;
    else if (lib.isScanning()) st = u ("Ищу плагины: ") + juce::String (juce::roundToInt (lib.progress() * 100.0f)) + "%  " + lib.currentFile();
    else if (! rigOn) st = rigList.isEmpty() ? u ("Усилитель не найден: нажми «Найти плагины»") : u ("Выбери Guitar Rig 6 или Archetype в списке");
    else if (proc.match.status().isNotEmpty()) st = proc.match.status();
    else st = u ("Готов к подбору");
    status.setText (st, juce::dontSendNotification);
    status.setColour (juce::Label::textColourId, error.isNotEmpty() ? kRed : kLabel);
    repaint();
}

void GuitarMatchEditor::timerCallback()
{
    // запись закончилась сама (30 с) — сохранить
    if (wasRecording && ! proc.isRecording()) proc.stopRecording();
    wasRecording = proc.isRecording();
    const bool sepNow = proc.separating();
    if (proc.isRecording() || FxLibrary::get().isScanning() || sepNow || wasSeparating) updateAll();
    wasSeparating = sepNow;
    refView.setPlayhead (proc.isPreviewing() ? proc.previewSeconds() : -1.0);
    repaint (meterKnob.expanded (6));
    if (proc.match.isRunning()) repaint (matchLcd.expanded (4));
}

// ---------------- ручка «ЦЕЛЬ» ----------------
void PedalKnob::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    const auto txt = b.removeFromBottom (14.0f);
    const float d = juce::jmin (b.getWidth(), b.getHeight()) - 4.0f;
    const auto c = b.getCentre();
    const auto r = juce::Rectangle<float> (d, d).withCentre (c);
    juce::Path body;
    body.addEllipse (r);
    juce::DropShadow (juce::Colours::black.withAlpha (0.6f), 6, { 0, 3 }).drawForPath (g, body);
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3a3e), c.x, r.getY(), juce::Colour (0xff111113), c.x, r.getBottom(), false));
    g.fillPath (body);
    g.setColour (juce::Colours::white.withAlpha (0.15f));
    g.drawEllipse (r.reduced (1.0f), 1.0f);
    const double pos = (getValue() - getMinimum()) / juce::jmax (1e-9, getMaximum() - getMinimum());
    const float ang = juce::MathConstants<float>::pi * (-0.75f + 1.5f * (float) pos);
    const float rr = d * 0.5f - 4.0f;
    g.setColour (isEnabled() ? juce::Colours::white : juce::Colours::grey);
    g.drawLine (c.x + 0.2f * rr * std::sin (ang), c.y - 0.2f * rr * std::cos (ang),
                c.x + rr * std::sin (ang), c.y - rr * std::cos (ang), 2.5f);
    g.setColour (juce::Colours::white.withAlpha (0.9f));
    g.setFont (Theme::font (10.5f));
    g.drawText (caption + " " + juce::String (juce::roundToInt (getValue())) + "%", txt, juce::Justification::centred);
}

// ---------------- рисование ----------------
void GuitarMatchEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);

    // верхняя полоса
    g.setColour (juce::Colours::white);
    g.setFont (Theme::spaced (15.0f));
    g.drawText ("GUITAR MATCH", 28, 14, 260, 24, juce::Justification::centredLeft);
    g.setColour (kDim);
    g.setFont (Theme::fontMed (11.0f));
    g.drawText ("v0.5", 192, 14, 60, 24, juce::Justification::centredLeft);

    // ---- голова усилителя ----
    {
        auto a = ampRect.toFloat();
        // ручка для переноски
        g.setColour (juce::Colour (0xff111111));
        g.fillRoundedRectangle (a.getCentreX() - 90.0f, a.getY() - 14.0f, 180.0f, 20.0f, 8.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawRoundedRectangle (a.getCentreX() - 90.0f, a.getY() - 14.0f, 180.0f, 20.0f, 8.0f, 1.0f);
        juce::Path box;
        box.addRoundedRectangle (a, 10.0f);
        juce::DropShadow (juce::Colours::black.withAlpha (0.8f), 24, { 0, 10 }).drawForPath (g, box);
        g.setColour (juce::Colour (0xff1e1e20));
        g.fillPath (box);
        // «тольекс»: мелкая зернистость
        {
            juce::Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (box);
            juce::Random rnd (7);
            for (int i = 0; i < 5000; ++i)
            {
                g.setColour ((rnd.nextBool() ? juce::Colours::white : juce::Colours::black).withAlpha (0.05f + rnd.nextFloat() * 0.05f));
                g.fillRect (a.getX() + rnd.nextFloat() * a.getWidth(), a.getY() + rnd.nextFloat() * a.getHeight(), 1.5f, 1.5f);
            }
        }
        g.setColour (juce::Colours::black);
        g.drawRoundedRectangle (a, 10.0f, 2.0f);
        // металлические уголки
        g.setColour (juce::Colour (0xff3a3a3e));
        for (auto pt : { a.getTopLeft(), a.getTopRight().translated (-16.0f, 0.0f), a.getBottomLeft().translated (0.0f, -16.0f), a.getBottomRight().translated (-16.0f, -16.0f) })
            g.fillRoundedRectangle (pt.x, pt.y, 16.0f, 16.0f, 4.0f);
        // решётка: волны (свой рисунок)
        auto grill = a.reduced (22.0f, 0.0f).withTrimmedTop (16.0f).withHeight (panelRect.toFloat().getY() - a.getY() - 26.0f);
        g.setColour (juce::Colour (0xff0c0c0d));
        g.fillRect (grill);
        {
            juce::Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (grill.toNearestInt());
            // тёплое свечение «ламп» (под решёткой)
            for (int i = 0; i < 4; ++i)
            {
                const float cx = grill.getX() + grill.getWidth() * (0.32f + 0.12f * (float) i), cy = grill.getCentreY();
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffff9a3c).withAlpha (proc.rig.isActive() ? 0.45f : 0.08f), cx, cy,
                                                         juce::Colours::transparentBlack, cx + 44.0f, cy, true));
                g.fillEllipse (cx - 44.0f, cy - 34.0f, 88.0f, 68.0f);
            }
            g.setColour (juce::Colour (0xff3b3b40));
            for (float y = grill.getY() - 6.0f; y < grill.getBottom() + 6.0f; y += 9.0f)
            {
                juce::Path w;
                w.startNewSubPath (grill.getX(), y);
                for (float x = grill.getX(); x <= grill.getRight(); x += 6.0f)
                    w.lineTo (x, y + 3.0f * std::sin ((x - grill.getX()) * 0.11f + y * 0.2f));
                g.strokePath (w, juce::PathStrokeType (2.2f));
            }
        }
        g.setColour (juce::Colours::black);
        g.drawRect (grill, 2.0f);
        // кремовая панель
        auto p = panelRect.toFloat();
        g.setGradientFill (juce::ColourGradient (kCream.brighter (0.05f), p.getX(), p.getY(), kCream.darker (0.08f), p.getX(), p.getBottom(), false));
        g.fillRect (p);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.drawRect (p, 1.0f);
        g.setColour (juce::Colour (0xff1d1d1d));
        g.setFont (Theme::spaced (10.0f));
        g.drawText (u ("УСИЛИТЕЛЬ: GUITAR RIG / ARCHETYPE"), (int) p.getX() + 22, (int) p.getY() + 4, 400, 14, juce::Justification::centredLeft);
        // красный тумблер-индикатор
        auto sw = juce::Rectangle<float> (p.getRight() - 50.0f, p.getCentreY() - 16.0f, 24.0f, 32.0f);
        g.setColour (juce::Colour (0xff111111));
        g.fillRoundedRectangle (sw.expanded (3.0f), 3.0f);
        const bool on = proc.rig.isActive();
        if (on)
        {
            juce::Path gp; gp.addRectangle (sw);
            juce::DropShadow (kRed.withAlpha (0.7f), 14, {}).drawForPath (g, gp);
        }
        const auto rc = on ? kRed : juce::Colour (0xff5a1a17);
        g.setGradientFill (juce::ColourGradient (rc.brighter (0.3f), sw.getX(), sw.getY(), rc.darker (0.5f), sw.getX(), sw.getBottom(), false));
        g.fillRect (sw);
    }

    // ---- педали ----
    drawPedal (g, refPedal, kRefCol, "REFERENCE", false, proc.isPreviewing(), kLed);
    drawPedal (g, diPedal, kDiCol, "GUITAR", true, proc.isRecording(), kRed);
    drawPedal (g, matchPedal, kMatchCol, "MATCH", false, proc.match.isRunning(), kLed);

    auto smallLabel = [&g] (juce::Rectangle<int> r, const char* t, juce::Colour c)
    {
        g.setColour (c);
        g.setFont (Theme::spaced (10.0f));
        g.drawText (u (t), r, juce::Justification::centred);
    };
    smallLabel (previewSw.getBounds().translated (-70, 0).withWidth (70), "PLAY", juce::Colours::white.withAlpha (0.9f));
    smallLabel (recSw.getBounds().translated (-62, 0).withWidth (62), "REC", juce::Colour (0xff2a2a2a));
    smallLabel (matchSw.getBounds().translated (-70, 0).withWidth (70), "START", juce::Colours::white.withAlpha (0.9f));

    // ручка-индикатор входа на педали гитары
    {
        const float lv = juce::jlimit (0.0f, 1.0f, 1.0f + juce::Decibels::gainToDecibels (proc.inputLevel(), -60.0f) / 60.0f);
        drawKnob (g, meterKnob.toFloat(), lv, juce::Colour (0xff3a3a3a));
        smallLabel (meterKnob.withY (meterKnob.getY() - 18).withHeight (14), "INPUT", juce::Colour (0xff2a2a2a));
    }

    // экран подбора: похожесть
    {
        auto l = matchLcd.toFloat();
        drawLcd (g, l);
        const bool run = proc.match.isRunning();
        const float sim = proc.match.bestSimilarity();
        g.setColour (kLcdInk);
        g.setFont (Theme::fontBold (40.0f));
        g.drawText (sim > 0.0f ? juce::String (juce::roundToInt (sim)) + "%" : juce::String ("--"), l.withHeight (l.getHeight() * 0.62f), juce::Justification::centred);
        g.setFont (Theme::spaced (9.0f));
        juce::String sub = run ? (proc.match.progress() < 0.3f ? u ("ИЗУЧАЮ РУЧКИ") : u ("ПОДБИРАЮ"))
                                   + (proc.match.usingNeural() ? u (" · НЕЙРОСЕТЬ") : juce::String())
                               : (proc.match.canUndo() ? u ("БЫЛО ") + juce::String (juce::roundToInt (proc.match.startSimilarity())) + "%" : u ("ПОХОЖЕСТЬ"));
        g.drawText (sub, l.withTrimmedTop (l.getHeight() * 0.56f).withHeight (14.0f), juce::Justification::centred);
        auto bar = l.reduced (14.0f, 0.0f).withTrimmedTop (l.getHeight() - 18.0f).withHeight (6.0f);
        g.setColour (kLcdInk.withAlpha (0.18f));
        g.fillRoundedRectangle (bar, 2.0f);
        const float pr = run ? proc.match.progress() : (proc.match.canUndo() ? 1.0f : 0.0f);
        g.setColour (kLcdInk);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * pr), 2.0f);
    }

    // нижняя полоса
    g.setColour (kBar);
    g.fillRect (0, getHeight() - 30, getWidth(), 30);
}

void GuitarMatchEditor::resized()
{
    const int W = getWidth();
    status.setBounds (24, getHeight() - 30, W / 2 + 120, 30);
    footer.setBounds (W / 2 + 150, getHeight() - 30, W / 2 - 174, 30);

    // голова усилителя
    ampRect = { 30, 70, W - 60, 172 };
    panelRect = { ampRect.getX() + 22, ampRect.getBottom() - 74, ampRect.getWidth() - 44, 56 };
    {
        auto r = panelRect.reduced (22, 0).withTrimmedTop (18).withTrimmedBottom (4);
        r.removeFromRight (70);
        rigBox.setBounds (r.removeFromLeft (380).withSizeKeepingCentre (380, 30));
        r.removeFromLeft (12);
        openBtn.setBounds (r.removeFromLeft (130).withSizeKeepingCentre (130, 32));
        r.removeFromLeft (8);
        scanBtn.setBounds (r.removeFromLeft (170).withSizeKeepingCentre (170, 32));
    }

    // педали
    const int top = 276, h = 360;
    refPedal = { 34, top, 452, h };
    diPedal = { 512, top, 214, h };
    matchPedal = { 752, top, 214, h };
    auto foot = [h] (juce::Rectangle<int> p) { return juce::Rectangle<int> (p.getCentreX() - 26, p.getY() + h - 72, 52, 52); };

    {
        auto p = refPedal;
        refView.setBounds (p.getX() + 24, p.getY() + 26, p.getWidth() - 48, 112);
        loadRefBtn.setBounds (p.getX() + 24, p.getY() + 150, 130, 28);
        allBtn.setBounds (p.getX() + 162, p.getY() + 150, 110, 28);
        stemBtn.setBounds (p.getX() + 280, p.getY() + 150, p.getWidth() - 304, 28);
        refInfo.setBounds (p.getX() + 24, p.getY() + 182, p.getWidth() - 48, 18);
        hint.setBounds (p.getX() + 24, p.getY() + 202, p.getWidth() - 48, 18);
        previewSw.setBounds (foot (p));
    }
    {
        auto p = diPedal;
        meterKnob = { p.getCentreX() - 30, p.getY() + 36, 60, 60 };
        diView.setBounds (p.getX() + 20, p.getY() + 108, p.getWidth() - 40, 44);
        loadDiBtn.setBounds (p.getCentreX() - 50, p.getY() + 160, 100, 26);
        diInfo.setBounds (p.getX() + 14, p.getY() + 188, p.getWidth() - 28, 30);
        recSw.setBounds (foot (p));
    }
    {
        auto p = matchPedal;
        matchLcd = { p.getX() + 20, p.getY() + 26, p.getWidth() - 40, 100 };
        abBtn.setBounds (p.getX() + 16, p.getY() + 136, 86, 26);
        undoBtn.setBounds (p.getRight() - 102, p.getY() + 136, 86, 26);
        targetKnob.setBounds (p.getX() + 12, p.getY() + 166, 52, 62);
        tuned.setBounds (p.getX() + 68, p.getY() + 168, p.getWidth() - 80, 52);
        matchSw.setBounds (foot (p));
    }
}
