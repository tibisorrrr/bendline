#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include "BendEngine.h"
using namespace bl;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

struct Sink
{
    std::vector<std::pair<double, Ev>> all; // absolute sample, event
    void add (const Sequencer& s, double blockStart) { for (auto& e : s.events()) all.push_back ({ blockStart + e.sample, e }); }
};

static Pattern simpleBend()
{
    Pattern p;
    Note n; n.start = 1.0; n.length = 2.0; n.pitch = 60; n.velocity = 90;
    n.bend = { { 0.0, 0.f }, { 1.0, 0.f }, { 2.0, 2.f } };
    p.add (n);
    return p;
}

static void run (Sequencer& s, const Pattern* p, const Config& c, double bpm, double sr, int block, double ppqStart, double beats, Sink& sink, double* ppqEnd = nullptr)
{
    const double spb = sr * 60.0 / bpm;
    double ppq = ppqStart;
    double done = 0;
    long sampleBase = 0;
    while (done < beats * spb)
    {
        s.process (p, c, true, ppq, bpm, sr, block);
        sink.add (s, (double) sampleBase);
        sampleBase += block; done += block; ppq += block / spb;
    }
    if (ppqEnd) *ppqEnd = ppq;
}

static void testEval()
{
    Note n; n.length = 2; n.bend = { { 0, 0.f }, { 1, 0.f }, { 2, 2.f } };
    CHECK (interpBend (n.bend, -1, false) == 0.f);
    CHECK (std::fabs (interpBend (n.bend, 1.5, false) - 1.f) < 1e-6);
    CHECK (std::fabs (interpBend (n.bend, 5, false) - 2.f) < 1e-6);
    CHECK (std::fabs (interpBend (n.bend, 1.5, true) - 1.f) < 1e-6);
    CHECK (std::fabs (interpBend (n.bend, 1.25, true) - 2.f * (0.0625 * (3 - 0.5))) < 1e-5);
    CHECK (toBend14 (0.f, 2) == 8192);
    CHECK (toBend14 (2.f, 2) == 16383);
    CHECK (toBend14 (-2.f, 2) == 0);
    CHECK (toBend14 (99.f, 2) == 16383);
    CHECK (toBend14 (1.f, 2) == 12288);
    Note m; m.length = 1; m.bend = { { 0.2, 1.f }, { 3.0, 4.f } };
    m.normalizeBend();
    CHECK (m.bend.front().t == 0.0 && m.bend.back().t == 1.0 && m.bend.size() == 3);
    CHECK (std::fabs (m.bend.back().v - interpBend ({ { 0.2, 1.f }, { 3.0, 4.f } }, 1.0, false)) < 1e-5);
}

static void testSerialize()
{
    Pattern p = simpleBend();
    p.smooth = true;
    Note n2; n2.start = 0.25; n2.length = 0.5; n2.pitch = 72; p.add (n2);
    Pattern q;
    CHECK (Pattern::parse (p.serialize(), q));
    CHECK (q.notes.size() == 2 && q.smooth && q.nextId == p.nextId);
    CHECK (q.notes[0].bend.size() == 3 && std::fabs (q.notes[0].bend[2].v - 2.f) < 1e-6);
    CHECK (q.serialize() == p.serialize());
    Pattern bad;
    CHECK (! Pattern::parse ("garbage", bad));
    CHECK (! Pattern::parse ("BL1 0 1 1\n1 0 -4 60 100 0\n", bad));
    CHECK (! Pattern::parse ("", bad));
}

static void testSingleNote()
{
    Sequencer s; Pattern p = simpleBend();
    Config c; c.bendRange = 2; c.lengthBeats = 8;
    Sink k;
    run (s, &p, c, 120.0, 48000.0, 512, 0.0, 4.0, k);
    int on = 0, off = 0; double onS = 0, offS = 0; std::vector<std::pair<double,int>> bends;
    for (auto& [t, e] : k.all)
    {
        if (e.kind == kOn) { ++on; onS = t; CHECK (e.d1 == 60 && e.d2 == 90 && e.ch == 0); }
        if (e.kind == kOff) { ++off; offS = t; CHECK (e.d1 == 60); }
        if (e.kind == kBend) bends.push_back ({ t, e.d1 });
    }
    const double spb = 24000.0;
    CHECK (on == 1 && off == 1);
    CHECK (std::fabs (onS - spb * 1.0) <= 1.0);
    CHECK (std::fabs (offS - spb * 3.0) <= 1.0);
    CHECK (! bends.empty() && bends.front().second == 8192);            // set to start value before the note
    CHECK (bends.front().first <= onS);
    int prev = 0; bool mono = true;
    for (size_t i = 1; i < bends.size(); ++i) { if (bends[i].second < prev) mono = false; prev = bends[i].second; if (bends[i].first < onS) mono = false; }
    CHECK (mono);
    CHECK (bends.back().second >= 16383 - 300);                          // reached about +2 by the note end
    CHECK (bends.back().first <= offS);
    // after halfway through the line the bend must be rising: value at start of slope (beat 2) ~ centre
    bool flatFirstBeat = true;
    for (auto& [t, v] : bends) if (t > onS && t < onS + spb * 0.95 && v != 8192) flatFirstBeat = false;
    CHECK (flatFirstBeat);
}

static void testLoopAndStop()
{
    Sequencer s; Pattern p = simpleBend();
    Config c; c.lengthBeats = 4; c.bendRange = 2;
    Sink k;
    double end = 0;
    run (s, &p, c, 120.0, 44100.0, 441, 0.0, 12.0, k, &end);   // three cycles
    int on = 0, off = 0;
    for (auto& [t, e] : k.all) { if (e.kind == kOn) ++on; if (e.kind == kOff) ++off; }
    CHECK (on == 3 && off == 3);
    // stop in the middle of a note
    Sequencer s2; Sink k2;
    run (s2, &p, c, 120.0, 44100.0, 441, 0.0, 1.5, k2);
    CHECK (s2.hasActiveNotes());
    s2.process (&p, c, false, 0, 120.0, 44100.0, 441);
    int o2 = 0, centre = 0;
    for (auto& e : s2.events()) { if (e.kind == kOff) ++o2; if (e.kind == kBend && e.d1 == 8192) ++centre; }
    CHECK (o2 == 1);
    CHECK (! s2.hasActiveNotes());
    // the note was only rising from the middle so the wheel was centred: nothing to reset is fine, a nonzero bend must reset
    Sequencer s3; Sink k3;
    run (s3, &p, c, 120.0, 44100.0, 441, 0.0, 2.9, k3);
    s3.process (&p, c, false, 0, 120.0, 44100.0, 441);
    int c3 = 0; for (auto& e : s3.events()) if (e.kind == kBend && e.d1 == 8192) ++c3;
    CHECK (c3 == 1);
    // locate (jump) flushes
    Sequencer s4; Sink k4;
    run (s4, &p, c, 120.0, 44100.0, 441, 0.0, 1.5, k4);
    s4.process (&p, c, true, 100.0, 120.0, 44100.0, 441);
    int o4 = 0; for (auto& e : s4.events()) if (e.kind == kOff) ++o4;
    CHECK (o4 == 1);
}

static void testDeleteWhilePlaying()
{
    Sequencer s; Pattern p = simpleBend(); Config c; c.lengthBeats = 8; Sink k;
    run (s, &p, c, 120.0, 48000.0, 480, 0.0, 1.5, k);
    Pattern empty;
    double ppq = 1.5;
    for (int i = 0; i < 300; ++i)
    {
        s.process (&empty, c, true, ppq, 120.0, 48000.0, 480);
        k.add (s, 1e6 + i * 480);
        ppq += 480.0 / 24000.0;
    }
    int on = 0, off = 0;
    for (auto& [t, e] : k.all) { if (e.kind == kOn) ++on; if (e.kind == kOff) ++off; }
    CHECK (on == 1 && off == 1);
    // pattern pointer null never crashes
    Sequencer s2; Sink k2; run (s2, nullptr, c, 120.0, 48000.0, 480, 0.0, 10, k2);
    CHECK (k2.all.empty());
}

static void testMulti()
{
    Pattern p;
    for (int i = 0; i < 3; ++i)
    {
        Note n; n.start = 0.0; n.length = 2.0; n.pitch = 60 + i * 4; n.bend = { { 0, 0.f }, { 2, (float) (i + 1) } };
        p.add (n);
    }
    Config c; c.multi = true; c.bendRange = 12; c.lengthBeats = 4;
    Sequencer s; Sink k;
    run (s, &p, c, 120.0, 48000.0, 256, 0.0, 3.0, k);
    std::map<int,int> chOfPitch; std::map<int,int> lastBendOn;
    for (auto& [t, e] : k.all) { if (e.kind == kOn) chOfPitch[e.d1] = e.ch; if (e.kind == kBend) lastBendOn[e.ch] = e.d1; }
    CHECK (chOfPitch.size() == 3);
    CHECK (chOfPitch[60] != chOfPitch[64] && chOfPitch[64] != chOfPitch[68] && chOfPitch[60] != chOfPitch[68]);
    for (int i = 0; i < 3; ++i)
    {
        const int expect = toBend14 ((float) (i + 1), 12);
        CHECK (std::abs (lastBendOn[chOfPitch[60 + i * 4]] - expect) < 120); // reached roughly the end value
    }
    // single mode: all on one channel, latest note wins
    Config c1 = c; c1.multi = false; c1.channel = 5; Sequencer s1; Sink k1;
    run (s1, &p, c1, 120.0, 48000.0, 256, 0.0, 3.0, k1);
    for (auto& [t, e] : k1.all) if (e.kind == kOn || e.kind == kOff) CHECK (e.ch == 5);
}

static void testRpn()
{
    Pattern p = simpleBend(); Config c; c.sendRpn = true; c.bendRange = 12; c.channel = 3; Sequencer s;
    s.process (&p, c, true, 0.0, 120.0, 48000.0, 256);
    int cc = 0; bool has12 = false;
    for (auto& e : s.events()) if (e.kind == kCC) { ++cc; CHECK (e.ch == 3); if (e.d1 == 6 && e.d2 == 12) has12 = true; }
    CHECK (cc == 6 && has12);
}

static void testFuzz()
{
    std::mt19937 rng (7);
    for (int round = 0; round < 40; ++round)
    {
        Pattern p; p.smooth = rng() & 1;
        const int nn = 1 + (int) (rng() % 25);
        for (int i = 0; i < nn; ++i)
        {
            Note n; n.start = (rng() % 640) / 16.0; n.length = 0.0625 + (rng() % 80) / 16.0; n.pitch = 30 + rng() % 60;
            const int np = (int) (rng() % 5);
            for (int k = 0; k < np; ++k) n.bend.push_back ({ (rng() % 100) / 25.0, (float) ((int) (rng() % 25) - 12) });
            n.normalizeBend(); p.add (n);
        }
        Config c; c.multi = rng() & 1; c.bendRange = 1 + (int) (rng() % 24); c.lengthBeats = 4.0 * (1 + rng() % 6); c.channel = rng() % 16;
        const int blocks[] = { 1, 7, 64, 333, 1024, 4096 };
        const int block = blocks[rng() % 6];
        const double bpm = 40 + rng() % 260;
        Sequencer s; Sink k;
        run (s, &p, c, bpm, 44100.0, block, 0.0, 60.0, k);
        s.process (&p, c, false, 0, bpm, 44100.0, block); k.add (s, 1e12);
        std::map<std::pair<int,int>, int> held; // (ch,pitch) -> count
        bool ok = true;
        for (auto& [t, e] : k.all)
        {
            if (e.kind == kOn) held[{ e.ch, e.d1 }]++;
            if (e.kind == kOff) { if (--held[{ e.ch, e.d1 }] < 0) ok = false; }
            if (e.kind == kBend && (e.d1 < 0 || e.d1 > 16383)) ok = false;
            if (e.ch < 0 || e.ch > 15) ok = false;
        }
        for (auto& [key, v] : held) if (v != 0) ok = false;
        CHECK (ok);
    }
}

int main()
{
    testEval(); testSerialize(); testSingleNote(); testLoopAndStop(); testDeleteWhilePlaying(); testMulti(); testRpn(); testFuzz();
    std::printf ("EngineTests: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
