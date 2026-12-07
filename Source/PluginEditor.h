#pragma once
#include "PluginProcessor.h"
#include "Theme.h"

// Осциллограмма с выделением мышью (референс) или без (твоя гитара)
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
    std::vector<float> peaks;  // max |x| по столбцам
    double length = 0.0, selA = 0.0, selB = 0.0, play = -1.0, downSec = 0.0;
    bool dragging = false;
    double xToSec (float x) const;
    float secToX (double s) const;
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

    // Guitar Rig
    juce::ComboBox rigBox;
    juce::TextButton scanBtn, openBtn;
    juce::Array<juce::PluginDescription> rigList;
    std::unique_ptr<FxWindow> rigWin;

    // референс
    WaveView refView;
    juce::TextButton loadRefBtn, allBtn, previewBtn;
    juce::Label refInfo, hint;

    // гитара
    WaveView diView;
    juce::TextButton recBtn, loadDiBtn;
    juce::Label diInfo;

    // подбор
    juce::TextButton matchBtn, stopBtn, undoBtn;
    juce::Label status, tuned;

    juce::Label footer;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> rigCard, refCard, diCard, matchCard, barArea, meterArea;
    juce::String error;
    int lastRefSize = -1, lastDiSize = -1;

    void refreshRigList();
    void openRig();
    void chooseFile (bool reference);
    void loadRef (const juce::File& f);
    void updateAll();
    void timerCallback() override;
    void styleLabel (juce::Label& l, float size, bool dimmed);
    void sectionTitle (juce::Graphics& g, juce::Rectangle<int> card, const char* title);
};
