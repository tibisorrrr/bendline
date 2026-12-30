// BendLine engine: plain C++ (no JUCE). Notes with drawn pitch-bend lines -> MIDI events.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace bl
{
constexpr double kTicksPerBeat = 96.0; // how often a moving bend is sampled
constexpr double kMinNoteLen = 1.0 / 16.0;

struct BendPoint
{
    double t; // beats from the start of the note
    float v;  // semitones
};

inline float interpBend (const std::vector<BendPoint>& b, double rel, bool smooth)
{
    if (b.empty()) return 0.f;
    if (rel <= b.front().t) return b.front().v;
    if (rel >= b.back().t) return b.back().v;
    size_t i = 1;
    while (i < b.size() && b[i].t < rel) ++i;
    const auto& p0 = b[i - 1];
    const auto& p1 = b[i];
    const double d = p1.t - p0.t;
    if (d <= 1e-12) return p1.v;
    double u = (rel - p0.t) / d;
    if (smooth) u = u * u * (3.0 - 2.0 * u);
    return (float) (p0.v + (p1.v - p0.v) * u);
}

struct Note
{
    int id = 0;
    double start = 0.0, length = 1.0;
    int pitch = 60, velocity = 100;
    std::vector<BendPoint> bend; // empty = flat

    double end() const { return start + length; }

    // Keep a bend line inside the note: first point at 0, last point at length.
    void normalizeBend()
    {
        if (bend.empty()) return;
        std::sort (bend.begin(), bend.end(), [] (const BendPoint& a, const BendPoint& b) { return a.t < b.t; });
        const float vEnd = interpBend (bend, length, false);
        std::vector<BendPoint> out;
        for (auto& p : bend)
            if (p.t > -1e-9 && p.t < length - 1e-9) out.push_back ({ std::max (0.0, p.t), p.v });
        if (out.empty() || out.front().t > 1e-9) out.insert (out.begin(), { 0.0, bend.front().v });
        out.push_back ({ length, vEnd });
        bend = out;
    }
};

struct Pattern
{
    std::vector<Note> notes;
    int nextId = 1;
    bool smooth = false;

    Note* find (int id)
    {
        for (auto& n : notes) if (n.id == id) return &n;
        return nullptr;
    }
    const Note* find (int id) const
    {
        for (auto& n : notes) if (n.id == id) return &n;
        return nullptr;
    }
    int add (Note n)
    {
        n.id = nextId++;
        notes.push_back (n);
        return n.id;
    }
    void remove (int id)
    {
        notes.erase (std::remove_if (notes.begin(), notes.end(), [id] (const Note& n) { return n.id == id; }), notes.end());
    }

    std::string serialize() const
    {
        std::ostringstream o;
        o.imbue (std::locale::classic());
        o.precision (9);
        o << "BL1 " << (smooth ? 1 : 0) << " " << nextId << " " << notes.size() << "\n";
        for (auto& n : notes)
        {
            o << n.id << " " << n.start << " " << n.length << " " << n.pitch << " " << n.velocity << " " << n.bend.size();
            for (auto& p : n.bend) o << " " << p.t << " " << p.v;
            o << "\n";
        }
        return o.str();
    }

    static bool parse (const std::string& text, Pattern& out)
    {
        std::istringstream in (text);
        in.imbue (std::locale::classic());
        std::string magic;
        int sm = 0, nid = 1;
        size_t count = 0;
        if (! (in >> magic >> sm >> nid >> count) || magic != "BL1" || count > 100000) return false;
        Pattern p;
        p.smooth = sm != 0;
        p.nextId = std::max (1, nid);
        for (size_t i = 0; i < count; ++i)
        {
            Note n;
            size_t np = 0;
            if (! (in >> n.id >> n.start >> n.length >> n.pitch >> n.velocity >> np) || np > 100000) return false;
            n.pitch = std::clamp (n.pitch, 0, 127);
            n.velocity = std::clamp (n.velocity, 1, 127);
            if (! (n.length > 0.0) || ! (n.start >= 0.0)) return false;
            for (size_t k = 0; k < np; ++k)
            {
                BendPoint b {};
                if (! (in >> b.t >> b.v)) return false;
                n.bend.push_back (b);
            }
            n.normalizeBend();
            p.nextId = std::max (p.nextId, n.id + 1);
            p.notes.push_back (std::move (n));
        }
        out = std::move (p);
        return true;
    }
};

struct Config
{
    int bendRange = 2;        // semitones each way the synth is set to
    bool multi = false;       // false: everything on one channel, true: one channel per sounding note
    int channel = 0;          // 0..15 (single mode)
    double lengthBeats = 8.0; // pattern loop length
    bool sendRpn = false;     // send pitch-bend-range RPN when playback starts
};

enum EvKind { kCC = 0, kOff = 1, kBend = 2, kOn = 3 }; // sort order at equal time

struct Ev
{
    int sample = 0;
    int kind = 0;
    int ch = 0; // 0..15
    int d1 = 0; // note / cc / 14-bit bend
    int d2 = 0; // velocity / cc value
};

inline int toBend14 (float semis, int range)
{
    const double r = std::max (1, range);
    const long v = std::lround (8192.0 + (double) semis / r * 8192.0);
    return (int) std::clamp<long> (v, 0, 16383);
}

// FL piano-roll mode: notes arrive from the host, BendLine adds the bends.
struct InNote
{
    int sample = 0;
    bool on = true;
    int pitch = 60;
    int velocity = 100;
};

struct Learned // a note FL played: where it starts inside the loop and how long it was
{
    int pitch = 60;
    double startLocal = 0.0;
    double length = 1.0;
};

class Sequencer
{
public:
    static constexpr size_t kMaxEvents = 8192;

    Sequencer()
    {
        out.reserve (kMaxEvents + 64);
        active.reserve (256);
        learned.reserve (300);
        resetState();
    }

    void resetState()
    {
        active.clear();
        out.clear();
        learned.clear();
        wasPlaying = false;
        lastEnd = 0.0;
        for (auto& b : lastBend) b = -1;
        nextCh = 0;
    }

    const std::vector<Ev>& events() const { return out; }
    bool hasActiveNotes() const { return ! active.empty(); }

    void process (const Pattern* pat, const Config& cfg, bool playing, double ppq0, double bpm, double sr, int n)
    {
        out.clear();
        n_ = std::max (1, n);
        if (! playing || bpm <= 0.0 || sr <= 0.0)
        {
            if (wasPlaying) flushAll (0);
            wasPlaying = false;
            return;
        }
        const double spb = sr * 60.0 / bpm;
        const double L = std::max (0.25, cfg.lengthBeats);

        double start = ppq0;
        if (wasPlaying)
        {
            if (std::fabs (ppq0 - lastEnd) < 0.05) start = lastEnd; // contiguous: tile exactly
            else flushAll (0);                                       // jump / loop / locate
        }
        if (! wasPlaying)
        {
            for (auto& b : lastBend) b = -1;
            if (cfg.sendRpn) sendRpn (cfg);
        }
        wasPlaying = true;
        const double P1 = start + (double) n_ / spb;
        lastEnd = P1;

        double s = start;
        int guard = 0;
        while (s < P1 - 1e-12 && guard++ < 64)
        {
            const double k = std::floor (s / L + 1e-12);
            const double cs = k * L;
            const double e = std::min (P1, cs + L);
            const double a = std::max (0.0, s - cs);
            const double b = std::max (a, e - cs);
            segment (pat, cfg, a, b, (s - start) * spb, spb, a < 1e-9);
            s = e;
        }

        finish();
    }

    // Notes come from the host (FL piano roll). Bends come from the learned lines in 'pat'.
    void processFollow (const Pattern* pat, const Config& cfg, const InNote* in, int nIn, bool playing, double ppq0, double bpm, double sr, int n)
    {
        out.clear();
        learned.clear();
        n_ = std::max (1, n);
        const double spb = bpm > 0.0 && sr > 0.0 ? sr * 60.0 / bpm : 0.0;
        const bool timed = playing && spb > 0.0;
        const double L = std::max (0.25, cfg.lengthBeats);
        const bool smooth = pat != nullptr && pat->smooth;

        double start = ppq0;
        if (timed)
        {
            if (wasPlaying && std::fabs (ppq0 - lastEnd) < 0.05) start = lastEnd;
            else if (wasPlaying) flushAll (0);
            if (! wasPlaying)
            {
                for (auto& b : lastBend) b = -1;
                if (cfg.sendRpn) sendRpn (cfg);
            }
            lastEnd = start + (double) n_ / spb;
        }
        else if (wasPlaying)
            flushAll (0);
        wasPlaying = timed;

        auto at = [&] (int sample) { return timed ? start + (double) sample / spb : 0.0; };

        for (int i = 0; i < nIn; ++i)
        {
            const auto& e = in[i];
            const int sp = std::clamp (e.sample, 0, n_ - 1);
            if (e.on)
            {
                Active ac {};
                ac.pitch = std::clamp (e.pitch, 0, 127);
                ac.velocity = std::clamp (e.velocity, 1, 127);
                ac.startL = at (sp);
                ac.endL = 1e300;
                ac.live = timed;
                ac.keyLocal = timed ? std::fmod (ac.startL, L) : 0.0;
                ac.ch = pickChannel (cfg);
                ac.id = 0;
                ac.lastV = 0.f;
                ac.offSent = false;
                if (timed && pat != nullptr)
                    for (auto& nt : pat->notes)
                    {
                        if (nt.pitch != ac.pitch) continue;
                        double d = std::fabs (nt.start - ac.keyLocal);
                        d = std::min (d, L - d);
                        if (d < 0.03) { ac.id = nt.id; ac.lastV = interpBend (nt.bend, 0.0, smooth); break; }
                    }
                const int bv = toBend14 (ac.lastV, cfg.bendRange);
                if (lastBend[ac.ch] != bv)
                {
                    push (sp, kBend, ac.ch, bv, 0);
                    lastBend[ac.ch] = bv;
                }
                push (sp, kOn, ac.ch, ac.pitch, ac.velocity);
                active.push_back (ac);
            }
            else
            {
                for (auto& a : active)
                    if (! a.offSent && a.pitch == e.pitch)
                    {
                        push (sp, kOff, a.ch, a.pitch, 0);
                        a.offSent = true;
                        a.endL = at (sp);
                        if (a.live && learned.size() < 256)
                            learned.push_back ({ a.pitch, a.keyLocal, std::max (kMinNoteLen, a.endL - a.startL) });
                        break;
                    }
            }
        }

        if (timed && ! active.empty())
        {
            const double a0 = start, b0 = lastEnd;
            long k = (long) std::ceil (a0 * kTicksPerBeat - 1e-9);
            for (;; ++k)
            {
                const double t = (double) k / kTicksPerBeat;
                if (t >= b0 - 1e-12) break;
                int best[16];
                for (auto& v : best) v = -1;
                for (int i = 0; i < (int) active.size(); ++i)
                {
                    auto& x = active[(size_t) i];
                    if (x.live && x.startL <= t && t < x.endL)
                        if (best[x.ch] < 0 || x.startL >= active[(size_t) best[x.ch]].startL) best[x.ch] = i;
                }
                for (int c = 0; c < 16; ++c)
                {
                    if (best[c] < 0) continue;
                    auto& x = active[(size_t) best[c]];
                    if (x.id == 0) continue;
                    if (const Note* nt = pat != nullptr ? pat->find (x.id) : nullptr)
                        x.lastV = interpBend (nt->bend, t - x.startL, smooth);
                    const int bv = toBend14 (x.lastV, cfg.bendRange);
                    if (bv != lastBend[c])
                    {
                        const int sp = (int) std::clamp<long> (std::lround ((t - start) * spb), 0, n_ - 1);
                        push (sp, kBend, c, bv, 0);
                        lastBend[c] = bv;
                    }
                }
            }
        }

        size_t w = 0;
        for (size_t i = 0; i < active.size(); ++i)
            if (! active[i].offSent) active[w++] = active[i];
        active.resize (w);
        finish();
    }

    const std::vector<Learned>& learnedNotes() const { return learned; }

private:
    struct Active
    {
        int id, pitch, ch, velocity;
        double startL, endL;
        float lastV;
        bool offSent;
        bool live = true;
        double keyLocal = 0.0;
    };

    std::vector<Ev> out;
    std::vector<Active> active;
    std::vector<Learned> learned;
    bool wasPlaying = false;
    double lastEnd = 0.0;
    int lastBend[16];
    int nextCh = 0;
    int n_ = 1;

    void finish()
    {
        for (size_t i = 1; i < out.size(); ++i) // stable insertion sort
        {
            Ev x = out[i];
            size_t j = i;
            while (j > 0 && (out[j - 1].sample > x.sample || (out[j - 1].sample == x.sample && out[j - 1].kind > x.kind)))
            {
                out[j] = out[j - 1];
                --j;
            }
            out[j] = x;
        }
    }

    void push (int sample, int kind, int ch, int d1, int d2)
    {
        if (out.size() >= kMaxEvents) return;
        out.push_back ({ std::clamp (sample, 0, n_ - 1), kind, ch, d1, d2 });
    }

    void sendRpn (const Config& cfg)
    {
        const int lo = cfg.multi ? 0 : std::clamp (cfg.channel, 0, 15);
        const int hi = cfg.multi ? 15 : lo;
        for (int c = lo; c <= hi; ++c)
        {
            push (0, kCC, c, 101, 0);
            push (0, kCC, c, 100, 0);
            push (0, kCC, c, 6, std::clamp (cfg.bendRange, 1, 96));
            push (0, kCC, c, 38, 0);
            push (0, kCC, c, 101, 127);
            push (0, kCC, c, 100, 127);
        }
    }

    // Stop / locate: end every sounding note and put the bend wheel back to centre.
    void flushAll (int sample)
    {
        for (auto& a : active)
            if (! a.offSent) push (sample, kOff, a.ch, a.pitch, 0);
        active.clear();
        for (int c = 0; c < 16; ++c)
            if (lastBend[c] >= 0 && lastBend[c] != 8192)
            {
                push (sample, kBend, c, 8192, 0);
                lastBend[c] = 8192;
            }
    }

    int pickChannel (const Config& cfg)
    {
        if (! cfg.multi) return std::clamp (cfg.channel, 0, 15);
        for (int i = 0; i < 16; ++i)
        {
            const int c = (nextCh + i) & 15;
            bool used = false;
            for (auto& a : active) if (a.ch == c && ! a.offSent) { used = true; break; }
            if (! used) { nextCh = (c + 1) & 15; return c; }
        }
        const int c = nextCh;
        nextCh = (nextCh + 1) & 15;
        return c;
    }

    void segment (const Pattern* pat, const Config& cfg, double a, double b, double baseSample, double spb, bool cycleStart)
    {
        const double L = std::max (0.25, cfg.lengthBeats);
        auto smp = [&] (double t) { return (int) std::clamp<long> (std::lround (baseSample + (t - a) * spb), 0, n_ - 1); };
        const bool smooth = pat != nullptr && pat->smooth;

        if (cycleStart) // a new loop cycle: anything still sounding from the last one stops now
        {
            for (auto& x : active)
                if (! x.offSent) push (smp (a), kOff, x.ch, x.pitch, 0);
            active.clear();
        }

        // 1. note starts
        if (pat != nullptr)
            for (auto& nt : pat->notes)
            {
                if (nt.start < 0.0 || nt.start >= L) continue;
                if (! (nt.start >= a && nt.start < b)) continue;
                Active ac {};
                ac.id = nt.id;
                ac.pitch = std::clamp (nt.pitch, 0, 127);
                ac.velocity = std::clamp (nt.velocity, 1, 127);
                ac.startL = nt.start;
                ac.endL = std::min (nt.end(), L);
                if (ac.endL <= ac.startL) ac.endL = ac.startL + 1e-4;
                ac.ch = pickChannel (cfg);
                ac.lastV = interpBend (nt.bend, 0.0, smooth);
                ac.offSent = false;
                const int sp = smp (nt.start);
                const int bv = toBend14 (ac.lastV, cfg.bendRange);
                if (lastBend[ac.ch] != bv)
                {
                    push (sp, kBend, ac.ch, bv, 0);
                    lastBend[ac.ch] = bv;
                }
                push (sp, kOn, ac.ch, ac.pitch, ac.velocity);
                active.push_back (ac);
            }

        // 2. note ends (not at the very end of the loop: those are closed by the next cycle / stop)
        for (auto& x : active)
            if (! x.offSent && x.endL < b)
            {
                push (smp (x.endL), kOff, x.ch, x.pitch, 0);
                x.offSent = true;
            }

        // 3. moving bends
        if (! active.empty())
        {
            long k = (long) std::ceil (a * kTicksPerBeat - 1e-9);
            for (;; ++k)
            {
                const double t = (double) k / kTicksPerBeat;
                if (t >= b - 1e-12) break;
                int best[16];
                for (auto& v : best) v = -1;
                for (int i = 0; i < (int) active.size(); ++i)
                {
                    auto& x = active[(size_t) i];
                    if (x.startL <= t && t < x.endL)
                        if (best[x.ch] < 0 || x.startL >= active[(size_t) best[x.ch]].startL) best[x.ch] = i;
                }
                for (int c = 0; c < 16; ++c)
                {
                    if (best[c] < 0) continue;
                    auto& x = active[(size_t) best[c]];
                    const Note* nt = pat != nullptr ? pat->find (x.id) : nullptr;
                    if (nt != nullptr) x.lastV = interpBend (nt->bend, t - x.startL, smooth);
                    const int bv = toBend14 (x.lastV, cfg.bendRange);
                    if (bv != lastBend[c])
                    {
                        push (smp (t), kBend, c, bv, 0);
                        lastBend[c] = bv;
                    }
                }
            }
        }

        // 4. forget finished notes
        size_t w = 0;
        for (size_t i = 0; i < active.size(); ++i)
            if (! active[i].offSent) active[w++] = active[i];
        active.resize (w);
    }
};
} // namespace bl
