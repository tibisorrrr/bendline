#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

#include "PluginProcessor.h"

// The drawing surface: piano grid, notes and the bend lines drawn on top of them.
class PianoRoll : public juce::Component
{
public:
    enum class Tool { Note, Bend };

    explicit PianoRoll (BendLineProcessor& p) : proc (p) { setWantsKeyboardFocus (true); }

    std::function<void (const bl::Note*)> onSelect;

    void setTool (Tool t) { tool = t; repaint(); }
    void setGrid (double beats) { grid = beats; repaint(); }
    void setSnapSemitones (bool b) { snapSemis = b; }
    void setDefaultVelocity (int v) { defaultVelocity = v; }

    const bl::Note* selected() const { return proc.pattern().find (selectedId); }
    bl::Note* selectedMutable() { return proc.pattern().find (selectedId); }
    void select (int id)
    {
        selectedId = id;
        if (onSelect) onSelect (selected());
        repaint();
    }
    void changed()
    {
        proc.publish();
        repaint();
    }

    void centerOnNotes()
    {
        const auto& ns = proc.pattern().notes;
        if (ns.empty()) return;
        double sum = 0;
        for (auto& n : ns) sum += n.pitch;
        topPitch = sum / (double) ns.size() + getHeight() / rowH * 0.5;
        viewStart = 0.0;
        clampView();
        repaint();
    }

    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    static constexpr float keyW = 58.f;
    static constexpr double rowH = 16.0;

    BendLineProcessor& proc;
    Tool tool = Tool::Note;
    double grid = 0.25;
    bool snapSemis = true;
    int defaultVelocity = 100;
    double lastLength = 1.0;

    int selectedId = 0;
    double viewStart = 0.0, pxPerBeat = 80.0, topPitch = 80.0;

    enum class Drag { None, Move, Resize, Point };
    Drag drag = Drag::None;
    bl::Note orig;
    double downBeat = 0.0;
    int downRow = 0, dragPoint = -1;
    bool gesturePushed = false;

    double L() const { return proc.lengthBeats(); }
    double xToBeat (float x) const { return viewStart + (x - keyW) / pxPerBeat; }
    float beatToX (double b) const { return (float) (keyW + (b - viewStart) * pxPerBeat); }
    float pitchToY (double p) const { return (float) ((topPitch - p + 0.5) * rowH); }  // centre of that pitch row
    double yToPitch (float y) const { return topPitch - y / rowH + 0.5; }
    int yToRow (float y) const { return (int) std::floor (topPitch - y / rowH); }
    double snapTime (double t) const { return grid > 0.0 ? std::round (t / grid) * grid : t; }
    float valueAtY (const bl::Note& n, float y) const;
    void clampView();
    void beginChange()
    {
        if (! gesturePushed) { proc.pushUndo(); gesturePushed = true; }
    }
    int hitNote (juce::Point<float> p) const;
    bool hitPoint (juce::Point<float> p, int& noteId, int& index) const;
    juce::Rectangle<float> noteRect (const bl::Note& n) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PianoRoll)
};
