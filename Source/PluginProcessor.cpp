#include "PluginProcessor.h"

#include "PluginEditor.h"

juce::AudioProcessorValueTreeState::ParameterLayout BendLineProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "range", 1 }, "Bend Range", 1, 48, 2));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "mode", 1 }, "Mode", StringArray ("One channel", "Channel per note"), 0));
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "channel", 1 }, "MIDI Channel", 1, 16, 1));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "bars", 1 }, "Length", StringArray ("1 bar", "2 bars", "4 bars", "8 bars", "16 bars"), 2));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "rpn", 1 }, "Send range to synth", false));
    return layout;
}

BendLineProcessor::BendLineProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    undoStack.reserve (64);
    redoStack.reserve (64);
    publish();
}

bool BendLineProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void BendLineProcessor::prepareToPlay (double sr, int)
{
    sampleRate = sr;
    seq.resetState();
}

void BendLineProcessor::publish()
{
    auto copy = std::make_shared<const bl::Pattern> (edit);
    {
        const juce::SpinLock::ScopedLockType lock (handOver);
        pending = std::move (copy); // the previous pending pattern is freed here, on this thread
    }
    hasPending.store (true);
}

void BendLineProcessor::pushUndo()
{
    undoStack.push_back (edit);
    if (undoStack.size() > 60) undoStack.erase (undoStack.begin());
    redoStack.clear();
}

bool BendLineProcessor::undo()
{
    if (undoStack.empty()) return false;
    redoStack.push_back (edit);
    edit = undoStack.back();
    undoStack.pop_back();
    publish();
    return true;
}

bool BendLineProcessor::redo()
{
    if (redoStack.empty()) return false;
    undoStack.push_back (edit);
    edit = redoStack.back();
    redoStack.pop_back();
    publish();
    return true;
}

void BendLineProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    midi.clear(); // BendLine plays its own drawn notes

    if (hasPending.load())
    {
        const juce::SpinLock::ScopedTryLockType lock (handOver);
        if (lock.isLocked())
        {
            std::swap (current, pending); // old pattern ends up in 'pending' and is freed by the editor thread
            hasPending.store (false);
        }
    }

    bool playing = false;
    double ppq = 0.0, bpm = 120.0;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto p = pos->getPpqPosition()) ppq = *p; else playing = false;
            if (auto b = pos->getBpm()) bpm = *b;
        }
    hostPpq.store (ppq);
    hostPlaying.store (playing);

    bl::Config cfg;
    cfg.bendRange = juce::roundToInt (raw ("range"));
    cfg.multi = juce::roundToInt (raw ("mode")) == 1;
    cfg.channel = juce::jlimit (1, 16, juce::roundToInt (raw ("channel"))) - 1;
    cfg.lengthBeats = lengthBeats();
    cfg.sendRpn = raw ("rpn") > 0.5f;

    seq.process (current.get(), cfg, playing, ppq, bpm, sampleRate, buffer.getNumSamples());

    for (auto& e : seq.events())
    {
        switch (e.kind)
        {
            case bl::kOn:   midi.addEvent (juce::MidiMessage::noteOn (e.ch + 1, e.d1, (juce::uint8) e.d2), e.sample); break;
            case bl::kOff:  midi.addEvent (juce::MidiMessage::noteOff (e.ch + 1, e.d1), e.sample); break;
            case bl::kBend: midi.addEvent (juce::MidiMessage::pitchWheel (e.ch + 1, e.d1), e.sample); break;
            case bl::kCC:   midi.addEvent (juce::MidiMessage::controllerEvent (e.ch + 1, e.d1, e.d2), e.sample); break;
            default: break;
        }
    }
}

void BendLineProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty ("pattern", juce::String (edit.serialize()), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void BendLineProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto vt = juce::ValueTree::fromXml (*xml);
            bl::Pattern p;
            if (bl::Pattern::parse (vt.getProperty ("pattern").toString().toStdString(), p))
                edit = std::move (p);
            apvts.replaceState (vt);
            undoStack.clear();
            redoStack.clear();
            publish();
        }
}

juce::AudioProcessorEditor* BendLineProcessor::createEditor() { return new BendLineEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new BendLineProcessor(); }
