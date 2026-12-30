#include "PluginProcessor.h"

#include "PluginEditor.h"

juce::AudioProcessorValueTreeState::ParameterLayout BendLineProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "range", 1 }, "Bend Range", 1, 48, 2));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "source", 1 }, "Notes from", StringArray ("FL piano roll", "BendLine's own notes"), 0));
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
    inNotes.reserve (kMaxIn);
    formatManager.addDefaultFormats();
    publish();
    learnTimer.startTimerHz (15);
}

BendLineProcessor::~BendLineProcessor()
{
    *alive = false;
    learnTimer.stopTimer();
    unloadHosted();
}

void BendLineProcessor::prepareHosted (juce::AudioPluginInstance& inst)
{
    auto lay = inst.getBusesLayout();
    for (auto& b : lay.inputBuses) b = juce::AudioChannelSet::disabled();
    for (int i = 0; i < lay.outputBuses.size(); ++i)
        lay.outputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
    inst.setBusesLayout (lay); // if the synth refuses, it keeps its own layout and we copy what we can
    inst.setRateAndBufferSizeDetails (sampleRate, blockSize);
    inst.prepareToPlay (sampleRate, blockSize);
    scratch.setSize (std::max ({ 2, inst.getTotalNumOutputChannels(), inst.getTotalNumInputChannels() }), std::max (blockSize, 16) * 2, false, true, false);
}

void BendLineProcessor::loadHostedFile (const juce::File& file, const juce::MemoryBlock& state)
{
    const int token = ++loadToken;
    hostStatusStr = "Loading " + file.getFileNameWithoutExtension() + " ...";
    sendChangeMessage();

    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* fmt : formatManager.getFormats())
        if (fmt->getName() == "VST3") fmt->findAllTypesForFile (found, file.getFullPathName());
    if (found.isEmpty())
    {
        hostStatusStr = "Could not read " + file.getFileName() + " (only VST3 plugins can be loaded)";
        sendChangeMessage();
        return;
    }
    const juce::PluginDescription* pick = found[0];
    for (auto* d : found) if (d->isInstrument) { pick = d; break; }

    auto token2 = alive;
    formatManager.createPluginInstanceAsync (*pick, sampleRate, blockSize,
        [this, token, token2, file, name = pick->name, state] (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::String& err)
        {
            if (! *token2 || token != loadToken) return;
            if (inst == nullptr)
            {
                hostStatusStr = "Could not load " + name + ": " + err;
                sendChangeMessage();
                return;
            }
            unloadHosted();
            prepareHosted (*inst);
            if (state.getSize() > 0) inst->setStateInformation (state.getData(), (int) state.getSize());
            {
                const juce::SpinLock::ScopedLockType lock (hostLock);
                hosted = std::move (inst);
            }
            hostedNameStr = name;
            hostedPathStr = file.getFullPathName();
            hostStatusStr = {};
            sendChangeMessage();
        });
}

void BendLineProcessor::unloadHosted()
{
    if (hosted == nullptr) return;
    if (beforeHostedUnload) beforeHostedUnload();
    std::unique_ptr<juce::AudioPluginInstance> old;
    {
        const juce::SpinLock::ScopedLockType lock (hostLock);
        old = std::move (hosted);
    }
    old.reset();
    hostedNameStr = {};
    hostedPathStr = {};
    sendChangeMessage();
}

bool BendLineProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void BendLineProcessor::prepareToPlay (double sr, int block)
{
    sampleRate = sr;
    blockSize = block;
    seq.resetState();
    if (hosted != nullptr)
    {
        const juce::SpinLock::ScopedLockType lock (hostLock);
        prepareHosted (*hosted);
    }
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

    const bool follow = followMode();
    inNotes.clear();
    thru.clear();
    if (follow)
    {
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOn() || m.isNoteOff())
            {
                if (inNotes.size() < (size_t) kMaxIn)
                    inNotes.push_back ({ meta.samplePosition, m.isNoteOn(), m.getNoteNumber(), m.isNoteOn() ? (int) m.getVelocity() : 0 });
            }
            else if (! m.isPitchWheel() && ! m.isAllNotesOff() && ! m.isAllSoundOff())
                thru.addEvent (m, meta.samplePosition); // keep FL's own CCs etc., but not its pitch wheel
        }
    }
    midi.clear();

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

    if (follow)
    {
        seq.processFollow (current.get(), cfg, inNotes.data(), (int) inNotes.size(), playing, ppq, bpm, sampleRate, buffer.getNumSamples());
        for (auto& l : seq.learnedNotes())
        {
            int s1, n1, s2, n2;
            learnFifo.prepareToWrite (1, s1, n1, s2, n2);
            if (n1 > 0) { learnBuf[(size_t) s1] = l; learnFifo.finishedWrite (1); }
        }
        midi.addEvents (thru, 0, buffer.getNumSamples(), 0);
    }
    else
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

    // the synth inside BendLine plays what we just generated
    const int ns = buffer.getNumSamples();
    const juce::SpinLock::ScopedTryLockType lock (hostLock);
    if (lock.isLocked() && hosted != nullptr && ns <= scratch.getNumSamples())
    {
        hostMidi.clear();
        hostMidi.addEvents (midi, 0, ns, 0);
        scratch.clear (0, ns);
        hosted->setPlayHead (getPlayHead());
        juce::AudioBuffer<float> view (scratch.getArrayOfWritePointers(), scratch.getNumChannels(), ns);
        hosted->processBlock (view, hostMidi);
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom (ch, 0, scratch, std::min (ch, scratch.getNumChannels() - 1), 0, ns);
    }
}

void BendLineProcessor::drainLearned()
{
    bool changed = false;
    const double L = lengthBeats();
    for (;;)
    {
        int s1, n1, s2, n2;
        learnFifo.prepareToRead (1, s1, n1, s2, n2);
        if (n1 <= 0) break;
        const bl::Learned l = learnBuf[(size_t) s1];
        learnFifo.finishedRead (1);

        const double start = std::round (l.startLocal * bl::kTicksPerBeat) / bl::kTicksPerBeat;
        const double len = std::clamp (l.length, bl::kMinNoteLen, std::max (bl::kMinNoteLen, L - start));
        bl::Note* hit = nullptr;
        for (auto& n : edit.notes)
        {
            if (n.pitch != l.pitch) continue;
            double d = std::fabs (n.start - start);
            d = std::min (d, L - d);
            if (d < 0.03) { hit = &n; break; }
        }
        if (hit != nullptr)
        {
            if (std::fabs (hit->length - len) > 0.02)
            {
                hit->length = len;
                hit->normalizeBend();
                changed = true;
            }
        }
        else
        {
            bl::Note n;
            n.start = start;
            n.length = len;
            n.pitch = l.pitch;
            edit.add (n);
            changed = true;
        }
    }
    if (changed)
    {
        publish();
        learnSerial.fetch_add (1);
    }
}

void BendLineProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty ("pattern", juce::String (edit.serialize()), nullptr);
    if (hosted != nullptr)
    {
        juce::MemoryBlock mb;
        hosted->getStateInformation (mb);
        state.setProperty ("hostedPath", hostedPathStr, nullptr);
        state.setProperty ("hostedState", mb.toBase64Encoding(), nullptr);
    }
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
            const juce::String path = vt.getProperty ("hostedPath").toString();
            if (path.isNotEmpty() && path != hostedPathStr && juce::File (path).exists())
            {
                juce::MemoryBlock mb;
                mb.fromBase64Encoding (vt.getProperty ("hostedState").toString());
                loadHostedFile (juce::File (path), mb);
            }
            undoStack.clear();
            redoStack.clear();
            publish();
        }
}

juce::AudioProcessorEditor* BendLineProcessor::createEditor() { return new BendLineEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new BendLineProcessor(); }
