#pragma once
#include "PluginProcessor.h"
#include "Theme.h"

// Дизайн «педалборд»: голова усилителя с Guitar Rig сверху, три цветные педали снизу.

// Осциллограмма на «ЖК-экране» педали; у референса — выделение мышью
class WaveView : public juce::Component
{
public:
    void setAudio (const std::vector<float>& x, double rate);
    void setSelection (double a, double b) { selA = a; selB = b; repaint(); }
    void setPlayhead (double sec) { if (std::abs (sec - play) > 1e-3) { play = sec; repaint(); } }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    bool selectable = true, dragHover = false;
    juce::String emptyText;
    std::function<void (double, double)> onSelect;
    std::function<void()> onClickEmpty;

private:
    std::vector<float> peaks;
    double length = 0.0, selA = 0.0, selB = 0.0, play = -1.0, downSec = 0.0;
    bool dragging = false;
    double xToSec (float x) const;
    float secToX (double s) const;
};

// Металлический футсвич педали
class Footswitch : public juce::Button
{
public:
    Footswitch() : juce::Button ({}) {}
    void paintButton (juce::Graphics&, bool over, bool down) override;
};

// Маленькая ручка на педали (чёрная, с белой риской и подписью)
class PedalKnob : public juce::Slider
{
public:
    PedalKnob() : juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox) {}
    void paint (juce::Graphics&) override;
    juce::String caption;
};

class GuitarMatchEditor : public juce::AudioProcessorEditor,
                          public juce::FileDragAndDropTarget,
                          private juce::Timer
{
public:
    explicit GuitarMatchEditor (GuitarMatchProcessor&);
    ~GuitarMatchEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { refView.dragHover = true; refView.repaint(); }
    void fileDragExit (const juce::StringArray&) override { refView.dragHover = false; refView.repaint(); }
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    GuitarMatchProcessor& proc;
    Theme::LookAndFeel laf;

    // голова усилителя: Guitar Rig
    juce::ComboBox rigBox;
    juce::TextButton scanBtn, openBtn;
    juce::Array<juce::PluginDescription> rigList;
    std::unique_ptr<FxWindow> rigWin;

    // педаль «референс»
    WaveView refView;
    juce::TextButton loadRefBtn, allBtn, stemBtn;
    Footswitch previewSw;
    juce::Label refInfo, hint;

    // педаль «гитара»
    WaveView diView;
    juce::TextButton loadDiBtn;
    Footswitch recSw;
    juce::Label diInfo;

    // педаль «подбор»
    juce::TextButton undoBtn, abBtn;
    PedalKnob targetKnob;
    bool wasSeparating = false;
    Footswitch matchSw;
    juce::Label tuned;

    juce::Label status, footer;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> ampRect, panelRect, refPedal, diPedal, matchPedal, matchLcd, meterKnob;
    juce::String error;
    int lastRefSize = -1, lastDiSize = -1;
    bool wasRecording = false;

    void refreshRigList();
    void openRig();
    void chooseFile (bool reference);
    void loadRef (const juce::File& f);
    void updateAll();
    void toggleMatch();
    void timerCallback() override;
    void styleLabel (juce::Label& l, float size, juce::Colour c);
};
