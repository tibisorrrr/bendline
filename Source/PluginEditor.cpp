#include "PluginEditor.h"

namespace
{
const juce::Colour kBg (0xff101216), kText (0xffe6e9ef), kDim (0xff8d95a5), kAccent (0xffffc83d);
const char* kPresetNames[6] = { "Flat", "Rise", "Fall", "Scoop", "Dip", "Vibrato" };
}

juce::Label* BendLineEditor::label (const juce::String& text)
{
    auto* l = labels.add (new juce::Label ({}, text));
    l->setColour (juce::Label::textColourId, kDim);
    l->setFont (juce::Font (juce::FontOptions (13.f)));
    addAndMakeVisible (l);
    return l;
}

BendLineEditor::BendLineEditor (BendLineProcessor& p) : juce::AudioProcessorEditor (&p), proc (p), roll (p)
{
    laf.setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());
    setLookAndFeel (&laf);

    addAndMakeVisible (roll);

    for (auto* b : { &noteBtn, &bendBtn })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (101);
        b->setColour (juce::TextButton::buttonOnColourId, kAccent.darker (0.3f));
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        addAndMakeVisible (*b);
    }
    noteBtn.setToggleState (true, juce::dontSendNotification);
    noteBtn.onClick = [this] { setTool (false); };
    bendBtn.onClick = [this] { setTool (true); };

    for (auto* b : { &undoBtn, &redoBtn, &clearBtn }) addAndMakeVisible (*b);
    auto afterUndo = [this] { roll.select (roll.selected() != nullptr ? roll.selected()->id : 0); smoothBtn.setToggleState (proc.pattern().smooth, juce::dontSendNotification); };
    undoBtn.onClick = [this, afterUndo] { proc.undo(); afterUndo(); };
    redoBtn.onClick = [this, afterUndo] { proc.redo(); afterUndo(); };
    clearBtn.onClick = [this]
    {
        proc.pushUndo();
        proc.pattern().notes.clear();
        roll.select (0);
        roll.changed();
    };

    label ("Instrument");
    for (auto* b : { &instBtn, &showBtn, &unloadBtn }) addAndMakeVisible (*b);
    instBtn.onClick = [this] { chooseInstrument(); };
    showBtn.onClick = [this] { toggleSynthWindow(); };
    unloadBtn.onClick = [this] { proc.unloadHosted(); };
    proc.beforeHostedUnload = [this] { synthWindow.reset(); };
    proc.addChangeListener (this);
    refreshHostUi();

    label ("Grid");
    gridBox.addItemList ({ "1/4", "1/8", "1/16", "1/32", "Off" }, 1);
    gridBox.setSelectedId (3, juce::dontSendNotification);
    gridBox.onChange = [this]
    {
        static const double v[] = { 1.0, 0.5, 0.25, 0.125, 0.0 };
        roll.setGrid (v[juce::jlimit (0, 4, gridBox.getSelectedId() - 1)]);
    };
    addAndMakeVisible (gridBox);

    snapBtn.setToggleState (true, juce::dontSendNotification);
    snapBtn.onClick = [this] { roll.setSnapSemitones (snapBtn.getToggleState()); };
    addAndMakeVisible (snapBtn);

    smoothBtn.setToggleState (proc.pattern().smooth, juce::dontSendNotification);
    smoothBtn.onClick = [this]
    {
        proc.pushUndo();
        proc.pattern().smooth = smoothBtn.getToggleState();
        roll.changed();
    };
    addAndMakeVisible (smoothBtn);

    label ("Notes from");
    sourceBox.addItemList ({ "FL piano roll", "BendLine's own notes" }, 1);
    addAndMakeVisible (sourceBox);
    sourceAtt = std::make_unique<CA> (proc.apvts, "source", sourceBox);
    sourceBox.onChange = [this]
    {
        if (proc.followMode()) { bendBtn.setToggleState (true, juce::dontSendNotification); setTool (true); }
        updateHint();
        roll.repaint();
    };

    label ("Synth bend range (+/- semitones)");
    rangeSlider.setSliderStyle (juce::Slider::IncDecButtons);
    rangeSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 36, 24);
    addAndMakeVisible (rangeSlider);
    rangeAtt = std::make_unique<SA> (proc.apvts, "range", rangeSlider);

    modeBox.addItemList ({ "One channel", "Channel per note" }, 1);
    addAndMakeVisible (modeBox);
    modeAtt = std::make_unique<CA> (proc.apvts, "mode", modeBox);

    label ("MIDI channel");
    channelSlider.setSliderStyle (juce::Slider::IncDecButtons);
    channelSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 30, 24);
    addAndMakeVisible (channelSlider);
    channelAtt = std::make_unique<SA> (proc.apvts, "channel", channelSlider);

    label ("Loop");
    lengthBox.addItemList ({ "1 bar", "2 bars", "4 bars", "8 bars", "16 bars" }, 1);
    addAndMakeVisible (lengthBox);
    lengthAtt = std::make_unique<CA> (proc.apvts, "bars", lengthBox);

    addAndMakeVisible (rpnBtn);
    rpnAtt = std::make_unique<BA> (proc.apvts, "rpn", rpnBtn);

    label ("Velocity");
    velSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    velSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 36, 24);
    velSlider.setRange (1, 127, 1);
    velSlider.setValue (100, juce::dontSendNotification);
    velSlider.onValueChange = [this]
    {
        roll.setDefaultVelocity ((int) velSlider.getValue());
        if (auto* n = roll.selectedMutable())
        {
            if (n->velocity != (int) velSlider.getValue())
            {
                if (! velSlider.isMouseButtonDown()) proc.pushUndo();
                n->velocity = (int) velSlider.getValue();
                roll.changed();
            }
        }
    };
    addAndMakeVisible (velSlider);

    for (int i = 0; i < 6; ++i)
    {
        presetBtns[i].setButtonText (kPresetNames[i]);
        presetBtns[i].onClick = [this, i] { applyPreset (i); };
        addAndMakeVisible (presetBtns[i]);
    }
    label ("Preset size (semitones)");
    amountSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    amountSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 36, 24);
    amountSlider.setRange (0.5, 12.0, 0.5);
    amountSlider.setValue (2.0, juce::dontSendNotification);
    addAndMakeVisible (amountSlider);

    hint.setColour (juce::Label::textColourId, kDim);
    hint.setFont (juce::Font (juce::FontOptions (13.f)));
    addAndMakeVisible (hint);
    updateHint();

    roll.onSelect = [this] (const bl::Note* n)
    {
        if (n != nullptr) velSlider.setValue (n->velocity, juce::dontSendNotification);
    };

    if (proc.followMode()) { bendBtn.setToggleState (true, juce::dontSendNotification); setTool (true); }
    roll.centerOnNotes();
    setResizable (true, true);
    setResizeLimits (980, 560, 2000, 1200);
    setSize (1040, 700);
    startTimerHz (30);
}

BendLineEditor::~BendLineEditor()
{
    stopTimer();
    proc.removeChangeListener (this);
    proc.beforeHostedUnload = nullptr;
    synthWindow.reset();
    setLookAndFeel (nullptr);
}

void BendLineEditor::changeListenerCallback (juce::ChangeBroadcaster*) { refreshHostUi(); }

void BendLineEditor::refreshHostUi()
{
    const bool has = proc.hostedInstance() != nullptr;
    const auto status = proc.hostStatus();
    instBtn.setButtonText (status.isNotEmpty() ? status : has ? proc.hostedName() + "  (click to change)" : "Choose instrument...");
    showBtn.setEnabled (has);
    unloadBtn.setEnabled (has);
    showBtn.setButtonText (synthWindow != nullptr ? "Close synth window" : "Open synth window");
}

void BendLineEditor::toggleSynthWindow()
{
    if (synthWindow != nullptr) { synthWindow.reset(); refreshHostUi(); return; }
    if (auto* inst = proc.hostedInstance())
        if (inst->hasEditor())
            if (auto* ed = inst->createEditorIfNeeded())
            {
                synthWindow = std::make_unique<HostWindow> (proc.hostedName(), ed, [this] { synthWindow.reset(); refreshHostUi(); });
                refreshHostUi();
            }
}

void BendLineEditor::chooseInstrument()
{
    juce::Array<juce::File> files;
    juce::Array<juce::File> roots;
    roots.add (juce::File ("C:\\Program Files\\Common Files\\VST3"));
    roots.add (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("AppData/Local/Programs/Common/VST3"));
    for (auto& root : roots)
    {
        if (! root.isDirectory()) continue;
        root.findChildFiles (files, juce::File::findFilesAndDirectories, false, "*.vst3");
        juce::Array<juce::File> subs;
        root.findChildFiles (subs, juce::File::findDirectories, false, "*");
        for (auto& d : subs)
            if (! d.hasFileExtension ("vst3")) d.findChildFiles (files, juce::File::findFilesAndDirectories, false, "*.vst3");
    }
    juce::PopupMenu menu;
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
    auto list = std::make_shared<juce::Array<juce::File>> ();
    for (auto& f : files)
    {
        const auto n = f.getFileNameWithoutExtension();
        if (n.containsIgnoreCase ("BendLine")) continue;
        list->add (f);
        menu.addItem (list->size(), n);
    }
    menu.addSeparator();
    menu.addItem (100000, "Browse for a .vst3 file...");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&instBtn),
                        [this, list, safe = juce::Component::SafePointer<BendLineEditor> (this)] (int r)
                        {
                            if (safe == nullptr || r == 0) return;
                            if (r == 100000)
                            {
                                chooser = std::make_unique<juce::FileChooser> ("Pick a VST3 plugin", juce::File ("C:\\Program Files\\Common Files\\VST3"), "*.vst3", false);
                                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                                                      [safe] (const juce::FileChooser& fc)
                                                      {
                                                          if (safe != nullptr && fc.getResult().exists()) safe->proc.loadHostedFile (fc.getResult());
                                                      });
                                return;
                            }
                            proc.loadHostedFile ((*list)[r - 1]);
                        });
}

void BendLineEditor::setTool (bool bend)
{
    roll.setTool (bend ? PianoRoll::Tool::Bend : PianoRoll::Tool::Note);
    updateHint();
}

void BendLineEditor::updateHint()
{
    if (proc.followMode())
    {
        hint.setText ("FL piano roll mode: write your notes in FL. Here, use the BEND tool: click a note to add a point, drag to bend, right-click a point to delete it. Set Loop = your pattern length.",
                      juce::dontSendNotification);
        return;
    }
    hint.setText (bendBtn.getToggleState()
                      ? "BEND tool: click a note to add a point, drag points to shape the bend, right-click a point to delete it.  Mouse wheel scrolls, Shift+wheel moves in time, Ctrl+wheel zooms."
                      : "NOTE tool: double-click to add a note, drag to move, drag the right edge to resize, right-click to delete.  Then switch to BEND and draw the line.",
                  juce::dontSendNotification);
}

void BendLineEditor::applyPreset (int kind)
{
    auto* n = roll.selectedMutable();
    if (n == nullptr) return;
    proc.pushUndo();
    const double len = n->length;
    const double A = std::min ((double) amountSlider.getValue(), (double) proc.bendRange());
    std::vector<bl::BendPoint> pts;
    switch (kind)
    {
        case 0: break; // flat
        case 1: pts = { { 0.0, 0.f }, { len, (float) A } }; break;
        case 2: pts = { { 0.0, 0.f }, { len, (float) -A } }; break;
        case 3: pts = { { 0.0, (float) -A }, { std::min (len * 0.5, 0.5), 0.f }, { len, 0.f } }; break;
        case 4: pts = { { 0.0, 0.f }, { len * 0.5, (float) -A }, { len, 0.f } }; break;
        default:
        {
            const float d = (float) std::min ((double) proc.bendRange(), std::max (0.1, A * 0.25));
            const float shape[4] = { 0.f, d, 0.f, -d };
            int i = 0;
            for (double t = 0.0; t < len - 1e-9; t += 0.125, ++i) pts.push_back ({ t, shape[i & 3] });
            break;
        }
    }
    n->bend = pts;
    n->normalizeBend();
    roll.changed();
}

void BendLineEditor::timerCallback()
{
    const bool playing = proc.hostPlaying.load();
    if (playing || wasPlaying) roll.repaint();
    wasPlaying = playing;
    const int serial = proc.learnSerial.load();
    if (serial != lastSerial)
    {
        if (lastSerial == 0 || roll.selected() == nullptr) roll.centerOnNotes();
        lastSerial = serial;
        roll.repaint();
    }
}

void BendLineEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);
    g.setColour (kText);
    g.setFont (juce::Font (juce::FontOptions (24.f, juce::Font::bold)));
    g.drawText ("Bend", 14, 8, 70, 34, juce::Justification::centredLeft);
    g.setColour (kAccent);
    g.drawText ("Line", 70, 8, 70, 34, juce::Justification::centredLeft);
}

void BendLineEditor::resized()
{
    auto area = getLocalBounds().reduced (10);

    auto r1 = area.removeFromTop (32);
    r1.removeFromLeft (130);
    noteBtn.setBounds (r1.removeFromLeft (64));
    bendBtn.setBounds (r1.removeFromLeft (64));
    r1.removeFromLeft (16);
    undoBtn.setBounds (r1.removeFromLeft (60));
    redoBtn.setBounds (r1.removeFromLeft (60));
    clearBtn.setBounds (r1.removeFromLeft (80));
    r1.removeFromLeft (16);
    labels[1]->setBounds (r1.removeFromLeft (36));
    gridBox.setBounds (r1.removeFromLeft (70));
    r1.removeFromLeft (12);
    snapBtn.setBounds (r1.removeFromLeft (150));
    smoothBtn.setBounds (r1.removeFromLeft (130));

    area.removeFromTop (6);
    auto rI = area.removeFromTop (30);
    labels[0]->setBounds (rI.removeFromLeft (80));
    instBtn.setBounds (rI.removeFromLeft (360));
    rI.removeFromLeft (10);
    showBtn.setBounds (rI.removeFromLeft (170));
    rI.removeFromLeft (6);
    unloadBtn.setBounds (rI.removeFromLeft (80));

    area.removeFromTop (6);
    auto r2 = area.removeFromTop (30);
    labels[2]->setBounds (r2.removeFromLeft (72));
    sourceBox.setBounds (r2.removeFromLeft (150));
    r2.removeFromLeft (14);
    labels[3]->setBounds (r2.removeFromLeft (190));
    rangeSlider.setBounds (r2.removeFromLeft (90));
    r2.removeFromLeft (14);
    modeBox.setBounds (r2.removeFromLeft (150));
    r2.removeFromLeft (14);
    labels[4]->setBounds (r2.removeFromLeft (84));
    channelSlider.setBounds (r2.removeFromLeft (80));

    area.removeFromTop (6);
    auto r3 = area.removeFromTop (30);
    labels[5]->setBounds (r3.removeFromLeft (36));
    lengthBox.setBounds (r3.removeFromLeft (84));
    r3.removeFromLeft (14);
    rpnBtn.setBounds (r3.removeFromLeft (170));
    r3.removeFromLeft (14);
    labels[6]->setBounds (r3.removeFromLeft (56));
    velSlider.setBounds (r3.removeFromLeft (190));

    area.removeFromTop (6);
    auto r4 = area.removeFromTop (30);
    for (auto& b : presetBtns)
    {
        b.setBounds (r4.removeFromLeft (68));
        r4.removeFromLeft (4);
    }
    r4.removeFromLeft (14);
    labels[7]->setBounds (r4.removeFromLeft (150));
    amountSlider.setBounds (r4.removeFromLeft (190));

    hint.setBounds (area.removeFromBottom (22));
    area.removeFromTop (6);
    roll.setBounds (area);
}
