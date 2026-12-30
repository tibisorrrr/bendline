#pragma once
#include "PianoRoll.h"
#include "PluginProcessor.h"

class BendLineEditor : public juce::AudioProcessorEditor, private juce::Timer
{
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
    void applyPreset (int kind);
    void setTool (bool bend);
    void updateHint();
    juce::Label* label (const juce::String& text);

    juce::LookAndFeel_V4 laf;
    BendLineProcessor& proc;
    PianoRoll roll;

    juce::TextButton noteBtn { "Note" }, bendBtn { "Bend" }, undoBtn { "Undo" }, redoBtn { "Redo" }, clearBtn { "Clear all" };
    juce::ComboBox gridBox, modeBox, lengthBox;
    juce::ToggleButton snapBtn { "Snap to semitones" }, smoothBtn { "Smooth curves" }, rpnBtn { "Send range to synth" };
    juce::Slider rangeSlider, channelSlider, velSlider, amountSlider;
    juce::TextButton presetBtns[6];
    juce::OwnedArray<juce::Label> labels;
    juce::Label hint;

    std::unique_ptr<SA> rangeAtt, channelAtt;
    std::unique_ptr<CA> modeAtt, lengthAtt;
    std::unique_ptr<BA> rpnAtt;

    bool wasPlaying = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BendLineEditor)
};
