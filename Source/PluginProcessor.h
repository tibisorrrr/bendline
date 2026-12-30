#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>

#include "BendEngine.h"

class BendLineProcessor : public juce::AudioProcessor
{
public:
    BendLineProcessor();
    ~BendLineProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "BendLine"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- editing (message thread only) ----
    bl::Pattern& pattern() { return edit; }
    void publish();       // send the edited pattern to the audio thread
    void pushUndo();      // call BEFORE changing the pattern
    bool undo();
    bool redo();

    juce::AudioProcessorValueTreeState apvts;

    // ---- read by the editor ----
    std::atomic<double> hostPpq { 0.0 };
    std::atomic<bool> hostPlaying { false };
    int bendRange() const { return juce::roundToInt (raw ("range")); }
    double lengthBeats() const { return 4.0 * lengthBars(); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    float raw (const char* id) const { return apvts.getRawParameterValue (id)->load(); }
    int lengthBars() const { static const int v[] = { 1, 2, 4, 8, 16 }; return v[juce::jlimit (0, 4, juce::roundToInt (raw ("bars")))]; }

    bl::Pattern edit;
    std::vector<bl::Pattern> undoStack, redoStack;

    // hand-over to the audio thread without allocating or freeing there
    juce::SpinLock handOver;
    std::shared_ptr<const bl::Pattern> pending;
    std::atomic<bool> hasPending { false };
    std::shared_ptr<const bl::Pattern> current; // audio thread only

    bl::Sequencer seq;
    double sampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BendLineProcessor)
};
