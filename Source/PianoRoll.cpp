#include "PianoRoll.h"

namespace
{
const juce::Colour kBg (0xff14161b), kRowWhite (0xff1d2026), kRowBlack (0xff171a1f), kLine (0xff2b3039), kBeat (0xff353b46), kBar (0xff4a5261),
    kNote (0xff3a8fd9), kNoteSel (0xff69b4f5), kBendDim (0xffb9a24a), kBend (0xffffc83d), kBad (0xffff5a5a), kPlay (0xffffffff), kDim (0xff8d95a5);
bool isBlackKey (int p) { const int m = p % 12; return m == 1 || m == 3 || m == 6 || m == 8 || m == 10; }
}

juce::Rectangle<float> PianoRoll::noteRect (const bl::Note& n) const
{
    const float x0 = beatToX (n.start), x1 = beatToX (n.end());
    const float y0 = (float) ((topPitch - n.pitch) * rowH);
    return { x0, y0, std::max (3.f, x1 - x0), (float) rowH };
}

float PianoRoll::valueAtY (const bl::Note& n, float y) const
{
    double s = yToPitch (y) - n.pitch;
    s = snapSemis ? std::round (s) : std::round (s * 20.0) / 20.0;
    const double r = proc.bendRange();
    return (float) std::clamp (s, -r, r);
}

void PianoRoll::clampView()
{
    const double rows = getHeight() / rowH;
    topPitch = std::clamp (topPitch, std::min (127.0, rows - 1.0), 127.0);
    const double visBeats = std::max (1.0, (getWidth() - keyW) / pxPerBeat);
    viewStart = std::clamp (viewStart, 0.0, std::max (0.0, L() - visBeats * 0.25));
}

int PianoRoll::hitNote (juce::Point<float> p) const
{
    auto& notes = proc.pattern().notes;
    for (int i = (int) notes.size() - 1; i >= 0; --i)
        if (noteRect (notes[(size_t) i]).contains (p)) return notes[(size_t) i].id;
    return 0;
}

bool PianoRoll::hitPoint (juce::Point<float> p, int& noteId, int& index) const
{
    auto& notes = proc.pattern().notes;
    auto test = [&] (const bl::Note& n)
    {
        for (int k = 0; k < (int) n.bend.size(); ++k)
        {
            const juce::Point<float> q (beatToX (n.start + n.bend[(size_t) k].t), pitchToY (n.pitch + n.bend[(size_t) k].v));
            if (q.getDistanceFrom (p) <= 8.f) { noteId = n.id; index = k; return true; }
        }
        return false;
    };
    if (auto* s = proc.pattern().find (selectedId)) if (test (*s)) return true;
    for (auto& n : notes) if (test (n)) return true;
    return false;
}

void PianoRoll::paint (juce::Graphics& g)
{
    clampView();
    const float w = (float) getWidth(), h = (float) getHeight();
    g.fillAll (kBg);
    const auto& pat = proc.pattern();

    // ---- rows
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion ((int) keyW, 0, getWidth() - (int) keyW, getHeight());
        const int top = std::min (127, (int) std::floor (topPitch));
        const int bottom = std::max (0, (int) std::floor (topPitch - h / rowH));
        for (int p = top; p >= bottom; --p)
        {
            const float y = (float) ((topPitch - p) * rowH);
            g.setColour (isBlackKey (p) ? kRowBlack : kRowWhite);
            g.fillRect (keyW, y, w - keyW, (float) rowH);
            g.setColour (p % 12 == 0 ? kBar : kLine);
            g.drawHorizontalLine ((int) (y + (float) rowH), keyW, w);
        }

        // ---- time lines
        const double sub = (grid > 0.0 && grid * pxPerBeat >= 9.0) ? grid : 1.0;
        for (double b = std::floor (viewStart / sub) * sub; beatToX (b) < w; b += sub)
        {
            if (b < 0.0) continue;
            const float x = beatToX (b);
            const bool bar = std::fmod (b, 4.0) < 1e-6, beat = std::fmod (b, 1.0) < 1e-6;
            g.setColour (bar ? kBar : beat ? kBeat : kLine);
            g.drawVerticalLine ((int) x, 0.f, h);
            if (bar)
            {
                g.setColour (kDim);
                g.setFont (11.f);
                g.drawText (juce::String ((int) (b / 4.0) + 1), (int) x + 3, 1, 30, 12, juce::Justification::left);
            }
        }
        // beyond the loop length
        const float xe = beatToX (L());
        if (xe < w)
        {
            g.setColour (juce::Colour (0xaa000000));
            g.fillRect (xe, 0.f, w - xe, h);
            g.setColour (kBad.withAlpha (0.7f));
            g.drawVerticalLine ((int) xe, 0.f, h);
        }

        // ---- notes
        for (auto& n : pat.notes)
        {
            auto r = noteRect (n);
            if (r.getRight() < keyW || r.getX() > w) continue;
            const bool sel = n.id == selectedId;
            g.setColour ((sel ? kNoteSel : kNote).withAlpha (tool == Tool::Bend ? 0.55f : 0.5f + 0.5f * (float) n.velocity / 127.f));
            g.fillRoundedRectangle (r.reduced (0.f, 1.f), 3.f);
            g.setColour (sel ? juce::Colours::white : kNote.brighter (0.4f));
            g.drawRoundedRectangle (r.reduced (0.f, 1.f), 3.f, sel ? 1.6f : 1.f);
        }

        // ---- bend lines (y follows the piano rows, so a line two rows up is +2 semitones)
        const double range = proc.bendRange();
        for (auto& n : pat.notes)
        {
            if (n.bend.empty()) continue;
            const bool sel = n.id == selectedId;
            juce::Path path;
            const int steps = pat.smooth ? 14 : 1;
            for (size_t k = 0; k + 1 < n.bend.size() || k == 0; ++k)
            {
                if (n.bend.size() < 2) break;
                for (int s = (k == 0 ? 0 : 1); s <= steps; ++s)
                {
                    const double t = n.bend[k].t + (n.bend[k + 1].t - n.bend[k].t) * s / steps;
                    const float v = bl::interpBend (n.bend, t, pat.smooth);
                    const juce::Point<float> q (beatToX (n.start + t), pitchToY (n.pitch + v));
                    if (k == 0 && s == 0) path.startNewSubPath (q); else path.lineTo (q);
                }
            }
            g.setColour (sel ? kBend : kBendDim.withAlpha (0.75f));
            g.strokePath (path, juce::PathStrokeType (sel ? 2.6f : 1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            if (sel && tool == Tool::Bend)
                for (auto& pt : n.bend)
                {
                    const juce::Point<float> q (beatToX (n.start + pt.t), pitchToY (n.pitch + pt.v));
                    const bool bad = std::abs (pt.v) > range + 1e-4;
                    g.setColour (juce::Colours::black);
                    g.fillEllipse (q.x - 6.f, q.y - 6.f, 12.f, 12.f);
                    g.setColour (bad ? kBad : kBend);
                    g.fillEllipse (q.x - 4.5f, q.y - 4.5f, 9.f, 9.f);
                }
        }

        if (pat.notes.empty() && proc.followMode())
        {
            g.setColour (kDim);
            g.setFont (15.f);
            g.drawFittedText ("Press play in FL Studio.\nThe notes of your piano roll appear here the first time they play.\nThen use the BEND tool to draw a line on each note.",
                              (int) keyW, 0, (int) (w - keyW), (int) h, juce::Justification::centred, 4);
        }

        // ---- playhead
        if (proc.hostPlaying.load())
        {
            const double pos = std::fmod (proc.hostPpq.load(), L());
            g.setColour (kPlay.withAlpha (0.85f));
            g.drawVerticalLine ((int) beatToX (pos), 0.f, h);
        }
    }

    // ---- keyboard strip
    {
        const int top = std::min (127, (int) std::floor (topPitch));
        const int bottom = std::max (0, (int) std::floor (topPitch - h / rowH));
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        for (int p = top; p >= bottom; --p)
        {
            const float y = (float) ((topPitch - p) * rowH);
            g.setColour (isBlackKey (p) ? juce::Colour (0xff22262d) : juce::Colour (0xffd9dde4));
            g.fillRect (0.f, y, keyW - 1.f, (float) rowH);
            g.setColour (juce::Colour (0xff555b66));
            g.drawHorizontalLine ((int) (y + (float) rowH), 0.f, keyW);
            if (p % 12 == 0 || ! isBlackKey (p))
            {
                g.setColour (isBlackKey (p) ? juce::Colours::white : juce::Colour (0xff333842));
                g.setFont (11.f);
                g.drawText (juce::String (names[p % 12]) + juce::String (p / 12 - 2), 4, (int) y, (int) keyW - 8, (int) rowH, juce::Justification::centredLeft);
            }
        }
    }
}

void PianoRoll::mouseMove (const juce::MouseEvent& e)
{
    auto cur = juce::MouseCursor::NormalCursor;
    if (tool == Tool::Note && e.position.x >= keyW)
        if (const int id = hitNote (e.position))
            if (auto* n = proc.pattern().find (id))
            {
                auto r = noteRect (*n);
                cur = (r.getRight() - e.position.x <= 6.f && r.getWidth() > 14.f) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::DraggingHandCursor;
            }
    if (tool == Tool::Bend)
    {
        int id, idx;
        if (hitPoint (e.position, id, idx)) cur = juce::MouseCursor::UpDownLeftRightResizeCursor;
        else if (hitNote (e.position)) cur = juce::MouseCursor::CrosshairCursor;
    }
    setMouseCursor (cur);
}

void PianoRoll::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    gesturePushed = false;
    drag = Drag::None;
    if (e.position.x < keyW) return;
    auto& pat = proc.pattern();

    if (e.mods.isPopupMenu()) // right click = delete
    {
        if (tool == Tool::Bend)
        {
            int id, idx;
            if (hitPoint (e.position, id, idx))
                if (auto* n = pat.find (id))
                    if (idx > 0 && idx + 1 < (int) n->bend.size())
                    {
                        beginChange();
                        n->bend.erase (n->bend.begin() + idx);
                        changed();
                    }
        }
        else if (const int id = hitNote (e.position))
        {
            beginChange();
            pat.remove (id);
            if (selectedId == id) select (0);
            changed();
        }
        return;
    }

    if (tool == Tool::Note)
    {
        const int id = hitNote (e.position);
        if (id == 0) { select (0); return; }
        select (id);
        if (proc.followMode()) return; // notes belong to FL's piano roll: only select them here
        orig = *pat.find (id);
        downBeat = xToBeat (e.position.x);
        downRow = yToRow (e.position.y);
        auto r = noteRect (orig);
        drag = (r.getRight() - e.position.x <= 6.f && r.getWidth() > 14.f) ? Drag::Resize : Drag::Move;
        return;
    }

    // Bend tool
    int id = 0, idx = -1;
    if (hitPoint (e.position, id, idx))
    {
        select (id);
        drag = Drag::Point;
        dragPoint = idx;
        return;
    }
    id = hitNote (e.position);
    if (id == 0)
        if (auto* s = selectedMutable())
        {
            const double b = xToBeat (e.position.x);
            if (b >= s->start && b <= s->end()) id = s->id;
        }
    if (id == 0) { select (0); return; }
    auto* n = pat.find (id);
    if (n == nullptr) return;
    select (id);
    beginChange();
    if (n->bend.empty()) n->bend = { { 0.0, 0.f }, { n->length, 0.f } };
    double t = snapTime (xToBeat (e.position.x)) - n->start;
    t = std::clamp (t, 0.02, std::max (0.03, n->length - 0.02));
    n->bend.push_back ({ t, valueAtY (*n, e.position.y) });
    n->normalizeBend();
    dragPoint = 0;
    for (int k = 0; k < (int) n->bend.size(); ++k)
        if (std::abs (n->bend[(size_t) k].t - t) < 1e-6) dragPoint = k;
    drag = Drag::Point;
    changed();
}

void PianoRoll::mouseDrag (const juce::MouseEvent& e)
{
    if (drag == Drag::None) return;
    auto* n = proc.pattern().find (selectedId);
    if (n == nullptr) return;
    const double len = L();

    if (drag == Drag::Move)
    {
        double s = orig.start + (xToBeat (e.position.x) - downBeat);
        s = grid > 0.0 ? std::round (s / grid) * grid : s;
        s = std::clamp (s, 0.0, std::max (0.0, len - orig.length));
        const int p = std::clamp (orig.pitch + (yToRow (e.position.y) - downRow), 0, 127);
        if (s != n->start || p != n->pitch)
        {
            beginChange();
            n->start = s;
            n->pitch = p;
            changed();
        }
    }
    else if (drag == Drag::Resize)
    {
        const double minLen = grid > 0.0 ? grid : bl::kMinNoteLen;
        double e2 = snapTime (xToBeat (e.position.x));
        double l = std::max (minLen, e2 - orig.start);
        l = std::min (l, std::max (minLen, len - orig.start));
        if (l != n->length)
        {
            beginChange();
            bl::Note tmp = orig;
            tmp.length = l;
            tmp.normalizeBend();
            n->length = l;
            n->bend = tmp.bend;
            lastLength = l;
            changed();
        }
    }
    else if (drag == Drag::Point && dragPoint >= 0 && dragPoint < (int) n->bend.size())
    {
        beginChange();
        auto& pt = n->bend[(size_t) dragPoint];
        pt.v = valueAtY (*n, e.position.y);
        if (dragPoint > 0 && dragPoint + 1 < (int) n->bend.size())
        {
            double t = snapTime (xToBeat (e.position.x)) - n->start;
            t = std::clamp (t, n->bend[(size_t) dragPoint - 1].t + 0.01, n->bend[(size_t) dragPoint + 1].t - 0.01);
            pt.t = t;
        }
        changed();
    }
}

void PianoRoll::mouseUp (const juce::MouseEvent&)
{
    drag = Drag::None;
    if (onSelect) onSelect (selected());
}

void PianoRoll::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (proc.followMode() || tool != Tool::Note || e.position.x < keyW || hitNote (e.position) != 0) return;
    double s = xToBeat (e.position.x);
    s = grid > 0.0 ? std::floor (s / grid + 1e-9) * grid : s;
    if (s < 0.0 || s >= L()) return;
    bl::Note n;
    n.start = s;
    n.length = std::min (lastLength, L() - s);
    n.pitch = std::clamp (yToRow (e.position.y), 0, 127);
    n.velocity = defaultVelocity;
    proc.pushUndo();
    const int id = proc.pattern().add (n);
    select (id);
    changed();
}

void PianoRoll::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wd)
{
    if (e.mods.isCtrlDown() || e.mods.isCommandDown())
    {
        const double anchor = xToBeat (e.position.x);
        pxPerBeat = std::clamp (pxPerBeat * (wd.deltaY > 0 ? 1.15 : 1.0 / 1.15), 16.0, 600.0);
        viewStart = anchor - (e.position.x - keyW) / pxPerBeat;
    }
    else if (e.mods.isShiftDown())
        viewStart -= wd.deltaY * 6.0;
    else
        topPitch += wd.deltaY * 6.0;
    repaint();
}

bool PianoRoll::keyPressed (const juce::KeyPress& k)
{
    const bool ctrl = k.getModifiers().isCtrlDown() || k.getModifiers().isCommandDown();
    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
    {
        if (selectedId != 0)
        {
            proc.pushUndo();
            proc.pattern().remove (selectedId);
            select (0);
            changed();
        }
        return true;
    }
    if (ctrl && k.getKeyCode() == 'Z')
    {
        if (k.getModifiers().isShiftDown() ? proc.redo() : proc.undo()) select (proc.pattern().find (selectedId) ? selectedId : 0);
        repaint();
        return true;
    }
    if (ctrl && k.getKeyCode() == 'Y')
    {
        if (proc.redo()) select (proc.pattern().find (selectedId) ? selectedId : 0);
        repaint();
        return true;
    }
    return false;
}
