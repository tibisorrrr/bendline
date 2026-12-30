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

static void testFollow()
{
    // learned line: note C4 at beat 1 of a 4-beat loop, 2 beats long, rising to +2
    Pattern p; Note n; n.start = 1.0; n.length = 2.0; n.pitch = 60; n.bend = { { 0, 0.f }, { 2, 2.f } }; p.add (n);
    Config c; c.lengthBeats = 4; c.bendRange = 2;
    const double bpm = 120, sr = 48000, spb = 24000;
    auto go = [&] (Sequencer& s, const std::vector<std::vector<InNote>>& perBlock, double ppq0, int block, Sink& k, std::vector<Learned>* learn)
    {
        double ppq = ppq0;
        for (size_t b = 0; b < perBlock.size(); ++b)
        {
            s.processFollow (&p, c, perBlock[b].data(), (int) perBlock[b].size(), true, ppq, bpm, sr, block);
            k.add (s, (double) (b * block));
            if (learn) for (auto& l : s.learnedNotes()) learn->push_back (l);
            ppq += block / spb;
        }
    };
    const int block = 4800; // 0.2 beat
    std::vector<std::vector<InNote>> blocks (80);
    blocks[5].push_back ({ 0, true, 60, 100 });      // beat 1.0
    blocks[15].push_back ({ 0, false, 60, 0 });      // beat 3.0
    blocks[20].push_back ({ 100, true, 67, 80 });    // unknown note (no line)
    blocks[25].push_back ({ 100, false, 67, 0 });
    Sequencer s; Sink k; std::vector<Learned> learn;
    go (s, blocks, 0.0, block, k, &learn);
    int on60 = 0, off60 = 0, on67 = 0, off67 = 0, bendsAfter = 0, lastBendVal = 8192;
    double on60t = 0, off60t = 0;
    for (auto& [t, e] : k.all)
    {
        if (e.kind == kOn && e.d1 == 60) { ++on60; on60t = t; }
        if (e.kind == kOff && e.d1 == 60) { ++off60; off60t = t; }
        if (e.kind == kOn && e.d1 == 67) ++on67;
        if (e.kind == kOff && e.d1 == 67) ++off67;
        if (e.kind == kBend && t > on60t && on60 == 1 && off60 == 0) { ++bendsAfter; lastBendVal = e.d1; }
    }
    CHECK (on60 == 1 && off60 == 1 && on67 == 1 && off67 == 1);
    CHECK (bendsAfter > 10 && lastBendVal > 16383 - 300);       // the line was applied while the note was held
    CHECK (std::fabs (on60t - 24000 * 1.0) < 2 && std::fabs (off60t - 24000 * 3.0) < 2);
    CHECK (learn.size() == 2);
    CHECK (learn[0].pitch == 60 && std::fabs (learn[0].startLocal - 1.0) < 0.01 && std::fabs (learn[0].length - 2.0) < 0.01);
    // the unknown note got no bend of its own
    bool bendDuring67 = false;
    for (auto& [t, e] : k.all) if (e.kind == kBend && t > 24000 * 4.0 + 1000 && t < 24000 * 5.0 && e.d1 != 8192) bendDuring67 = true;
    CHECK (! bendDuring67);
    // second loop pass hits the same slot (start 5.0 = local 1.0)
    std::vector<std::vector<InNote>> b2 (80);
    b2[25].push_back ({ 0, true, 60, 100 });
    Sequencer s2; Sink k2; go (s2, b2, 0.0, block, k2, nullptr);
    int bends2 = 0; for (auto& [t, e] : k2.all) if (e.kind == kBend && e.d1 > 8192) ++bends2;
    CHECK (bends2 > 10);
    // stopped transport: notes pass straight through, no bend, no learning
    Sequencer s3;
    InNote on { 10, true, 60, 90 }, off { 20, false, 60, 0 };
    s3.processFollow (&p, c, &on, 1, false, 0.0, bpm, sr, 256);
    int o = 0; for (auto& e : s3.events()) if (e.kind == kOn) ++o;
    s3.processFollow (&p, c, &off, 1, false, 0.0, bpm, sr, 256);
    int f = 0; for (auto& e : s3.events()) if (e.kind == kOff) ++f;
    CHECK (o == 1 && f == 1 && s3.learnedNotes().empty());
    // transport stops while a note is held: it is closed
    Sequencer s4; InNote on2 { 0, true, 60, 90 };
    s4.processFollow (&p, c, &on2, 1, true, 4.0, bpm, sr, 256);
    s4.processFollow (&p, c, nullptr, 0, false, 4.0, bpm, sr, 256);
    int f4 = 0; for (auto& e : s4.events()) if (e.kind == kOff) ++f4;
    CHECK (f4 == 1);
    // channel per note: off goes to the channel the note-on used
    Config cm = c; cm.multi = true; Sequencer s5;
    InNote two[2] = { { 0, true, 60, 90 }, { 1, true, 64, 90 } };
    s5.processFollow (&p, cm, two, 2, true, 0.0, bpm, sr, 256);
    int ch60 = -1, ch64 = -1; for (auto& e : s5.events()) if (e.kind == kOn) (e.d1 == 60 ? ch60 : ch64) = e.ch;
    InNote offs[2] = { { 0, false, 64, 0 }, { 1, false, 60, 0 } };
    s5.processFollow (&p, cm, offs, 2, true, 256 / spb, bpm, sr, 256);
    bool okOff = true; for (auto& e : s5.events()) if (e.kind == kOff) okOff = okOff && e.ch == (e.d1 == 60 ? ch60 : ch64);
    CHECK (ch60 != ch64 && okOff);
}

static void testFollowFuzz()
{
    std::mt19937 rng (11);
    for (int round = 0; round < 30; ++round)
    {
        Pattern p; Note n; n.start = 0.5; n.length = 1.5; n.pitch = 60; n.bend = { { 0, 0.f }, { 1.5, 3.f } }; p.add (n);
        Config c; c.multi = rng() & 1; c.lengthBeats = 4; c.bendRange = 4; c.channel = rng() % 16;
        Sequencer s; double ppq = 0; const int block = 1 + (int) (rng() % 2000);
        std::map<std::pair<int,int>, int> held; std::vector<InNote> in; bool ok = true; int ons = 0, offs = 0;
        for (int b = 0; b < 400; ++b)
        {
            in.clear();
            if (rng() % 4 == 0 && block > 4) { InNote e; e.sample = (int) (rng() % (unsigned) block); e.on = true; e.pitch = 58 + (int) (rng() % 4); in.push_back (e); }
            if (rng() % 4 == 0 && block > 8) { InNote e; e.sample = (int) (rng() % (unsigned) block); e.on = false; e.pitch = 58 + (int) (rng() % 4); in.push_back (e); }
            std::sort (in.begin(), in.end(), [] (const InNote& a, const InNote& b2) { return a.sample < b2.sample; });
            const bool playing = (b % 97) < 90;
            s.processFollow (&p, c, in.data(), (int) in.size(), playing, ppq, 120, 44100, block);
            if (playing) ppq += block / 22050.0;
            for (auto& e : s.events())
            {
                if (e.kind == kOn) { held[{ e.ch, e.d1 }]++; ++ons; }
                if (e.kind == kOff) { held[{ e.ch, e.d1 }]--; ++offs; }
                if (e.kind == kBend && (e.d1 < 0 || e.d1 > 16383)) ok = false;
            }
        }
        // finish: stop transport, and release anything still held by the host
        s.processFollow (&p, c, nullptr, 0, false, ppq, 120, 44100, block);
        for (auto& e : s.events()) { if (e.kind == kOff) held[{ e.ch, e.d1 }]--; }
        for (auto& [key, v] : held) if (v > 0) ok = false; // a note-on must never be left without an off
        CHECK (ok);
    }
}

int main()
{
    testEval(); testSerialize(); testSingleNote(); testLoopAndStop(); testDeleteWhilePlaying(); testMulti(); testRpn(); testFuzz(); testFollow(); testFollowFuzz();
    std::printf ("EngineTests: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
