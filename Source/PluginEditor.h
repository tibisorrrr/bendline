#pragma once
#include "PianoRoll.h"
#include "PluginProcessor.h"

// Floating window that shows the synth's own screen
class HostWindow : public juce::DocumentWindow
{
public:
    HostWindow (const juce::String& name, juce::AudioProcessorEditor* content, std::function<void()> onClose)
        : juce::DocumentWindow (name, juce::Colours::darkgrey, juce::DocumentWindow::closeButton), closed (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content, true);
        setResizable (content->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override { if (closed) closed(); }

private:
    std::function<void()> closed;
};

class BendLineEditor : public juce::AudioProcessorEditor, private juce::Timer, private juce::ChangeListener
{
public:
public:
    explicit BendLineEditor (BendLineProcessor&);
    ~BendLineEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void chooseInstrument();
    void toggleSynthWindow();
    void refreshHostUi();
    void applyPreset (int kind);
    void setTool (bool bend);
    void updateHint();
    juce::Label* label (const juce::String& text);

    juce::LookAndFeel_V4 laf;
    BendLineProcessor& proc;
    PianoRoll roll;

    juce::TextButton noteBtn { "Note" }, bendBtn { "Bend" }, undoBtn { "Undo" }, redoBtn { "Redo" }, clearBtn { "Clear all" };
    juce::ComboBox gridBox, modeBox, lengthBox, sourceBox;
    juce::ToggleButton snapBtn { "Snap to semitones" }, smoothBtn { "Smooth curves" }, rpnBtn { "Send range to synth" };
    juce::Slider rangeSlider, channelSlider, velSlider, amountSlider;
    juce::TextButton presetBtns[6];
    juce::OwnedArray<juce::Label> labels;
    juce::Label hint;
    juce::TextButton instBtn { "Choose instrument..." }, showBtn { "Open synth window" }, unloadBtn { "Unload" };
    std::unique_ptr<HostWindow> synthWindow;
    std::unique_ptr<juce::FileChooser> chooser;

    std::unique_ptr<SA> rangeAtt, channelAtt;
    std::unique_ptr<CA> modeAtt, lengthAtt, sourceAtt;
    std::unique_ptr<BA> rpnAtt;

    bool wasPlaying = false;
    int lastSerial = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BendLineEditor)
};
