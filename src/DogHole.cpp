// Dog Hole - a pitched dog-sample player for the MPC, by Acid-Island ("jingle dogs")
//
// SIGNAL FLOW
//   MIDI note -> pick a recording for (Breed, Voice): the one whose root note is closest to the key
//             -> cubic-interpolated playback, pitched to the key (root note from Content/dogs.txt),
//                pitch bend +/- 2 semitones
//             -> Play Mode: One-Shot (play once), Loop (forward loop with a short crossfade at the
//                join), Ping-Pong (back and forth between Loop Start and Loop End)
//             -> per-voice volume envelope (WALKIES: Attack, Decay, Sustain, Release), fixed 50 %
//                velocity sensitivity
//   Sum of voices -> "Size" body EQ (low shelf + moving formant peak + high shelf), Toy .. Kaiju
//                 -> "Volume"
//
// TALKING DOG
//   Parameter "Mouth" (last, not automatable, not on any Q-Link) is written by the plugin itself
//   every block: 0, 1/3, 2/3 or 1 = how wide the dog's mouth is (envelope level x how loud the
//   recording is right now x how much this kind of sound opens the mouth). The skin shows a
//   4-frame film strip of the current breed bound to it. The plugin never calls the host from
//   the audio thread for this; build with -DDOGHOLE_NOTIFY_MOUTH=1 to also send a host
//   automate message when the frame changes (hardware experiment only).
//   Parameter "Splat" works the same way for the graffiti sound word over the polaroid: each new
//   note picks one of three spots along the top (never the same twice in a row) and one of three
//   colours; the word shows while any note sounds and disappears when the dog is quiet.
//
// SAMPLES
//   Content/dogs.txt lists the recordings, one per line:
//       <Breed> <Voice> <playback root MIDI note> <file in Content/>
//   One recording per breed + sound (34 in all); the root is the key that plays it at its original
//   speed. Files are loaded once in the constructor (never in process()) and mixed to mono. Loop
//   Start and Loop End are percentages of the recording. Each breed offers only the sounds it has
//   (kAvail); if the Content folder is missing entirely, a built-in synthesized voice plays instead.
//
// PRESETS
//   32 built-in presets (kPresets). The Preset parameter (on screen at the top, Q-Link 16) loads one
//   when it changes; the MPC's own program list uses the same table.
//
// IDENTITY (permanent - see params.lock): uid "AHwr", parameter ids and order below.
// Only ever APPEND parameters. Parameter 0 is Volume because the MPC nudges it on load/STOP.

#include "mpc_plugin.h"
#include "dsp/wav.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <strings.h>
#include <vector>

#ifndef DOGHOLE_NOTIFY_MOUTH
#define DOGHOLE_NOTIFY_MOUTH 1   // hardware test 1 (2026-11-30): without it the MPC screen never redraws
#endif

namespace {

// Content/dogs.txt (made by tools/curate.py) gives each breed + sound ONE recording and the key that plays it at
// its original speed. Those keys put the sound the user picked as most natural on MPC C4 (MIDI 72); there is no
// key switching between recordings and no borrowing between breeds (hardware test 7).

enum ParamIndex
{
    kVolume = 0,  // dB, master (param 0: harmless on purpose)
    kBreed,       // choice: which dog (14)
    kVoice,       // choice: which sound (10)
    kSize,        // -100..100: body EQ, Toy .. Kaiju
    kMode,        // choice: One-Shot / Loop / Ping-Pong
    kLoopStart,   // % of the recording
    kLoopEnd,     // % of the recording
    kAttack,      // ms
    kDecay,       // ms
    kSustain,     // %
    kRelease,     // ms
    kMouth,       // output only: 0..1 in 4 steps, drives the talking-dog film strip
    kSplat,       // output only: 0 = hidden, 1..9 = graffiti word spot (3) x colour (3), per note
    kPreset,      // choice: picking a preset loads its sound into parameters 0..10
    kNumParams
};

constexpr int kNumBreeds = 14;
constexpr int kNumVoiceTypes = 10;
const char* const kBreedNames[kNumBreeds] = {
    "Husky", "Beagle", "Hound", "Malamute", "Shepherd", "Malinois", "Collie",
    "Chihuahua", "Pomeranian", "Terrier", "Bulldog", "Puppy", "Kangal", "Mutt"};
const char* const kVoiceNames[kNumVoiceTypes] = {
    "Howl", "Bay", "Whine", "Bark", "Woof", "Yip", "Growl", "Snort", "Pant", "Squeal"};
// Which sounds each breed has (bit = voice index). Voice snaps to one of these; nothing is borrowed.
//   Howl 0, Bay 1, Whine 2, Bark 3, Woof 4, Yip 5, Growl 6, Snort 7, Pant 8, Squeal 9
#define DH_V(i) (1u << (i))
const unsigned kAvail[kNumBreeds] = {
    DH_V(0) | DH_V(6),                      // Husky: Howl, Growl
    DH_V(0),                                // Beagle: Howl
    DH_V(0) | DH_V(1) | DH_V(3),            // Hound: Howl, Bay, Bark
    DH_V(3),                                // Malamute: Bark
    DH_V(3) | DH_V(4),                      // Shepherd: Bark, Woof
    DH_V(2) | DH_V(3),                      // Malinois: Whine, Bark
    DH_V(0) | DH_V(3),                      // Collie: Howl, Bark
    DH_V(2) | DH_V(3) | DH_V(5) | DH_V(6),  // Chihuahua: Whine, Bark, Yip, Growl
    DH_V(3),                                // Pomeranian: Bark
    DH_V(2) | DH_V(3) | DH_V(5),            // Terrier: Whine, Bark, Yip
    DH_V(6) | DH_V(7),                      // Bulldog: Growl, Snort
    DH_V(2) | DH_V(3) | DH_V(4) | DH_V(5) | DH_V(9),  // Puppy: Whine, Bark, Woof, Yip, Squeal (v1.0.9)
    DH_V(3) | DH_V(6),                      // Kangal: Bark, Growl
    DH_V(2) | DH_V(3) | DH_V(4) | DH_V(8),  // Mutt: Whine, Bark, Woof, Pant
};
inline bool hasVoice(int b, int v) { return (kAvail[b] >> v) & 1u; }
// The available sound nearest to v (ties go to the lower one).
inline int nearestVoice(int b, int v)
{
    for (int d = 0; d < kNumVoiceTypes; ++d)
    {
        if (v - d >= 0 && hasVoice(b, v - d)) return v - d;
        if (v + d < kNumVoiceTypes && hasVoice(b, v + d)) return v + d;
    }
    return 0;
}
// Stepping from a sound onto one this breed lacks: keep going the same way; at the end, stay on the last one.
inline int stepVoice(int b, int v, int dir)
{
    for (int i = v; i >= 0 && i < kNumVoiceTypes; i += dir) if (hasVoice(b, i)) return i;
    for (int i = v; i >= 0 && i < kNumVoiceTypes; i -= dir) if (hasVoice(b, i)) return i;
    return nearestVoice(b, v);
}
// How wide each kind of sound opens the dog's mouth (matches the approved mockup).
const float kMouthOpen[kNumVoiceTypes] = {1.0f, 0.9f, 0.45f, 1.0f, 0.85f, 0.7f, 0.35f, 0.2f, 0.75f, 0.85f};

// Built-in presets: Volume dB, Breed, Voice, Size, Mode, Loop Start %, Loop End %, A ms, D ms, S %, R ms.
// Breeds: 0 Husky 1 Beagle 2 Hound 3 Malamute 4 Shepherd 5 Malinois 6 Collie 7 Chihuahua
//         8 Pomeranian 9 Terrier 10 Bulldog 11 Puppy 12 Kangal 13 Mutt
// Voices: 0 Howl 1 Bay 2 Whine 3 Bark 4 Woof 5 Yip 6 Growl 7 Snort 8 Pant 9 Squeal.  Modes: 0 One-Shot 1 Loop 2 Ping-Pong
struct PresetDef { const char* name; float v[11]; };
const PresetDef kPresets[] = {
    {"Husky Howl Pad",       {-6.5, 0, 0, 0, 2, 30, 80, 250, 800, 85, 1200}},
    {"Beagle Howl Lead",     {-10, 1, 0, 0, 1, 35, 75, 15, 400, 80, 400}},
    {"Hound Dog Drone",      {-4.5, 2, 1, 30, 2, 25, 90, 1500, 1000, 100, 3000}},
    {"Shepherd Bark Stab",   {0.5, 4, 3, 0, 0, 30, 80, 1, 250, 0, 150}},
    {"Shepherd Woof Bass",   {-3, 4, 4, 60, 0, 30, 80, 1, 400, 0, 250}},
    {"Chihuahua Yip Pluck",  {-1.5, 7, 5, -60, 0, 30, 80, 1, 180, 0, 120}},
    {"Malinois Whine Lead",  {-6.5, 5, 2, 0, 2, 40, 70, 30, 500, 85, 300}},
    {"Kangal Growl Bass",    {-6, 12, 6, 60, 1, 30, 70, 5, 300, 90, 200}},
    {"Bulldog Snort Beat",   {6, 10, 7, 40, 0, 30, 80, 1, 300, 0, 200}},
    {"Mutt Pant Groove",     {2, 13, 8, 0, 1, 10, 90, 5, 200, 100, 100}},
    {"Puppy Squeal Keys",    {-1.5, 11, 9, -40, 0, 30, 80, 2, 400, 0, 300}},
    {"Collie Call",          {-8, 6, 0, 0, 1, 30, 75, 60, 500, 85, 600}},
    {"Pom Pom Yaps",         {-1, 8, 3, -80, 0, 30, 80, 1, 200, 0, 150}},
    {"Terrier Tug of War",   {-7.5, 9, 2, -30, 2, 20, 60, 20, 300, 90, 300}},
    {"Kennel at 3AM",        {-5, 2, 1, 20, 2, 20, 85, 2500, 1000, 100, 4000}},
    {"Kaiju Kennel",         {-6, 0, 0, 100, 2, 25, 85, 800, 1000, 100, 2500}},
    {"Hound Bark Bounce",    {-2.5, 2, 3, 0, 0, 30, 80, 1, 250, 0, 150}},
    {"Hound Bay Choir",      {-3.5, 2, 1, 20, 2, 25, 85, 600, 900, 90, 1800}},
    {"Husky Moon Howl",      {-6.5, 0, 0, 40, 2, 30, 85, 400, 900, 90, 2000}},
    {"Bulldog Growl Guard",  {4.5, 10, 6, 30, 1, 30, 70, 20, 400, 85, 300}},
    {"Malinois Bark Drill",  {0, 5, 3, 0, 0, 30, 80, 1, 200, 0, 100}},
    {"Mutt Whine Wind",      {-9, 13, 2, 10, 2, 35, 75, 300, 800, 80, 1200}},
    {"Puppy Bark Bop",       {-1, 11, 3, -20, 0, 30, 80, 1, 220, 0, 140}},
    {"Mutt Pant Hats",       {4, 13, 8, -80, 0, 30, 80, 1, 120, 0, 80}},
    {"Terrier Yip Arp",      {0.5, 9, 5, -40, 0, 30, 80, 1, 150, 0, 90}},
    {"Mutt Woof Sub",        {-2.5, 13, 4, 80, 0, 30, 80, 1, 500, 0, 300}},
    {"Puppy Music Box",      {-8.5, 11, 2, -60, 2, 40, 70, 10, 600, 70, 800}},
    {"Kangal Growl Drone",   {-5.5, 12, 6, 90, 2, 20, 90, 1200, 1000, 100, 3000}},
    {"Bulldog Snort Kit",    {6, 10, 7, 0, 0, 30, 80, 1, 200, 0, 150}},
    {"Toy Box Yappers",      {0, 7, 3, -100, 0, 30, 80, 1, 200, 0, 120}},
    {"Big Dog Energy",       {-2, 12, 3, 100, 0, 30, 80, 1, 300, 0, 200}},
    {"Howl at the Loop",     {-11, 1, 0, 0, 1, 25, 60, 150, 800, 90, 900}},
};
constexpr int kNumPresets = (int)(sizeof(kPresets) / sizeof(kPresets[0]));

constexpr int kMaxVoices = 8;
constexpr float kPi = 3.14159265358979f;
constexpr size_t kMaxFramesPerFile = 44100 * 20;   // 20 s cap per file keeps memory bounded
constexpr float kVelSens = 0.5f;

enum Mode { kOneShot = 0, kLoop, kPingPong };

struct Sample
{
    std::vector<float> data;   // mono
    float rate = 44100.0f;
    float root = 60.0f;        // MIDI note of the recorded pitch
};

struct Rng
{
    uint32_t s = 0x9E3779B9u;
    float next01() { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (1.0f / 16777216.0f); }
    float bipolar() { return next01() * 2.0f - 1.0f; }
};

struct Biquad   // RBJ cookbook, transposed direct form II, one per channel
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] = {0, 0}, z2[2] = {0, 0};
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
    void set(float nb0, float nb1, float nb2, float a0, float na1, float na2)
    { b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0; }
    void peaking(float sr, float f, float q, float dB)
    {
        const float A = std::pow(10.0f, dB / 40.0f), w = 2 * kPi * f / sr, al = std::sin(w) / (2 * q), c = std::cos(w);
        set(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void shelf(float sr, float f, float dB, bool high)
    {
        const float A = std::pow(10.0f, dB / 40.0f), w = 2 * kPi * f / sr, c = std::cos(w);
        const float al = std::sin(w) / 2 * std::sqrt(2.0f), sA = 2 * std::sqrt(A) * al;
        if (!high) set(A * ((A + 1) - (A - 1) * c + sA), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sA),
                       (A + 1) + (A - 1) * c + sA, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sA);
        else       set(A * ((A + 1) + (A - 1) * c + sA), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sA),
                       (A + 1) - (A - 1) * c + sA, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sA);
    }
    float run(int ch, float x)
    {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        if (std::fabs(z1[ch]) < 1e-20f) z1[ch] = 0;   // keep the filter state out of denormal range
        if (std::fabs(z2[ch]) < 1e-20f) z2[ch] = 0;
        return y;
    }
};

struct Envelope
{
    enum Stage { Idle, Attack, Decay, Sustain, Release };
    Stage stage = Idle;
    float level = 0, attackRate = 0, decayRate = 0, releaseRate = 0, sustainLevel = 1;
    void setTimes(float aMs, float dMs, float sPct, float rMs, float sr)
    {
        attackRate = 1.0f / std::fmax(1.0f, aMs * 0.001f * sr);
        decayRate = 1.0f / std::fmax(1.0f, dMs * 0.001f * sr);
        releaseRate = 1.0f / std::fmax(1.0f, rMs * 0.001f * sr);
        sustainLevel = mpc::clamp(sPct * 0.01f, 0.0f, 1.0f);
    }
    void noteOn() { stage = Attack; }
    void noteOff() { if (stage != Idle) stage = Release; }
    bool active() const { return stage != Idle; }
    float next()
    {
        switch (stage)
        {
            case Attack: level += attackRate; if (level >= 1) { level = 1; stage = Decay; } break;
            case Decay: level -= decayRate * (level - sustainLevel + 0.02f); if (level <= sustainLevel + 0.001f) { level = sustainLevel; stage = Sustain; } break;
            case Sustain: level = sustainLevel; break;
            case Release: level -= releaseRate * (level + 0.02f); if (level <= 0.0005f) { level = 0; stage = Idle; } break;
            case Idle: level = 0; break;
        }
        return level;
    }
};

struct Voice
{
    int note = -1;
    int voiceType = 0;
    const Sample* s = nullptr;
    float amp = 0;
    double pos = 0;
    int dir = 1;               // Ping-Pong direction
    double turnAt = -1;        // Ping-Pong: where the last turnaround happened (-1 = none yet)
    double incPrev = 0;        // last segment's increment, for smooth ramps under pitch bend
    float follow = 0;          // loudness follower for the talking mouth
    double ls = 0, le = 0;     // loop points in frames (matched to each other), recomputed when the knobs move
    float lsKey = -1, leKey = -1;
    Envelope env;
    uint32_t order = 0;
    bool active() const { return env.active() && s != nullptr; }
};

inline float hermite(const float* d, int n, double pos)
{
    if (pos < 0) pos = 0;
    const int i = (int)pos;
    const float t = (float)(pos - i);
    const float xm = d[i > 0 ? i - 1 : 0], x0 = d[i < n ? i : n - 1], x1 = d[i + 1 < n ? i + 1 : n - 1], x2 = d[i + 2 < n ? i + 2 : n - 1];
    const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2 * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

// ---- built-in dog voices (only used if the Content folder is missing) ---------------------

struct VowelFormants { float f[3]; float g[3]; };
const VowelFormants kOO = {{300, 870, 2240}, {1.0f, 0.5f, 0.15f}};
const VowelFormants kAH = {{700, 1220, 2600}, {1.0f, 0.7f, 0.3f}};
const VowelFormants kEE = {{300, 2290, 3010}, {1.0f, 0.6f, 0.4f}};
const VowelFormants kUH = {{520, 1000, 2400}, {1.0f, 0.5f, 0.2f}};

void buildTable(std::vector<float>& tab, float rootHz, const VowelFormants& v)
{
    const int N = 2048;
    tab.assign(N + 1, 0.0f);
    const int harmonics = std::max(1, std::min(120, (int)(9000.0f / rootHz)));
    float peak = 0;
    for (int h = 1; h <= harmonics; ++h)
    {
        const float f = rootHz * h;
        float w = 0;
        for (int k = 0; k < 3; ++k) { const float d = (f - v.f[k]) / (0.12f * v.f[k] + 60.0f); w += v.g[k] / (1 + d * d); }
        w = (w + 0.02f) / std::sqrt((float)h);
        for (int i = 0; i < N; ++i) tab[(size_t)i] += w * std::sin(2 * kPi * h * i / N);
    }
    for (int i = 0; i < N; ++i) peak = std::fmax(peak, std::fabs(tab[(size_t)i]));
    for (int i = 0; i < N; ++i) tab[(size_t)i] /= (peak > 0 ? peak : 1);
    tab[N] = tab[0];
}

struct SynthSpec
{
    float root, seconds, attack, decayTau;   // decayTau 0 = sustained
    const VowelFormants *a, *b;
    float morphRate;
    float bendStart, bendTime, bendEnd;
    float vibRate, vibDepth;
    float noise, rough, jitter;
    bool pantBursts;
};

void synthesizeVoice(Sample& out, const SynthSpec& sp, uint32_t seed)
{
    const float sr = 44100.0f;
    const int n = (int)(sp.seconds * sr);
    const float rootHz = mpc::noteToHz(sp.root);
    std::vector<float> ta, tb;
    buildTable(ta, rootHz, *sp.a);
    buildTable(tb, rootHz, *sp.b);
    out.data.assign((size_t)n, 0.0f);
    out.rate = sr;
    out.root = sp.root;
    Rng rng; rng.s = seed;
    float phase = 0, noiseLp = 0, noiseBp = 0, jit = 0, jitTarget = 0, peak = 0;
    for (int i = 0; i < n; ++i)
    {
        const float t = i / sr;
        const float bendT = sp.bendTime > 0 ? mpc::clamp(t / sp.bendTime, 0.0f, 1.0f) : 1.0f;
        if ((i & 2047) == 0) jitTarget = rng.bipolar() * sp.jitter;
        jit += 0.002f * (jitTarget - jit);
        const float vib = t > 0.3f ? sp.vibDepth * std::sin(2 * kPi * sp.vibRate * t) : 0.0f;
        const float semis = sp.bendStart + (sp.bendEnd - sp.bendStart) * (1 - (1 - bendT) * (1 - bendT)) + vib + jit;
        phase += rootHz * std::pow(2.0f, semis / 12.0f) / sr;
        phase -= std::floor(phase);
        const float idx = phase * 2048.0f;
        const int j = (int)idx;
        const float fr = idx - j;
        const float morph = 0.5f - 0.5f * std::cos(2 * kPi * sp.morphRate * t);
        const float va = ta[(size_t)j] + fr * (ta[(size_t)j + 1] - ta[(size_t)j]);
        const float vb = tb[(size_t)j] + fr * (tb[(size_t)j + 1] - tb[(size_t)j]);
        float tone = va + morph * (vb - va);
        const float wn = rng.bipolar();
        noiseLp += 0.25f * (wn - noiseLp);
        noiseBp += 0.08f * (noiseLp - noiseBp);
        const float noise = noiseLp - noiseBp;
        if (sp.rough > 0) tone *= 1.0f - sp.rough * (0.5f + 0.5f * std::sin(2 * kPi * 33.0f * t + 3 * jit));
        float env = sp.attack > 0 ? mpc::clamp(t / sp.attack, 0.0f, 1.0f) : 1.0f;
        if (sp.decayTau > 0) env *= std::exp(-t / sp.decayTau);
        env *= mpc::clamp((sp.seconds - t) / 0.08f, 0.0f, 1.0f);
        if (sp.pantBursts)
        {
            const float cyc = std::fmod(t * 4.2f, 1.0f);
            const float burst = cyc < 0.45f ? std::sin(cyc / 0.45f * kPi) : 0.6f * std::sin((cyc - 0.45f) / 0.55f * kPi);
            out.data[(size_t)i] = env * burst * (noise * 2.2f + 0.08f * tone);
        }
        else
            out.data[(size_t)i] = env * ((1 - sp.noise) * tone + sp.noise * noise * 2.0f);
        peak = std::fmax(peak, std::fabs(out.data[(size_t)i]));
    }
    for (float& x : out.data) x *= 0.8f / (peak > 0 ? peak : 1);
}

} // namespace

class DogHole : public mpc::Plugin
{
public:
    DogHole() : mpc::Plugin(makeInfo())
    {
        // ids are permanent (saved in projects); names are what the MPC shows (<= 12 chars).
        std::vector<std::string> breeds(kBreedNames, kBreedNames + kNumBreeds);
        std::vector<std::string> voices(kVoiceNames, kVoiceNames + kNumVoiceTypes);
        addParam(mpc::floatParam("volume", "Volume", -40.0f, 6.0f, -6.0f, "", 1));
        addParam(mpc::choiceParam("breed", "Breed", breeds, 0));
        addParam(mpc::choiceParam("voice", "Voice", voices, 0));
        addParam(mpc::floatParam("size", "Size", -100.0f, 100.0f, 0.0f, "", 0));
        addParam(mpc::choiceParam("mode", "Play Mode", {"One-Shot", "Loop", "Ping-Pong"}, 2));
        addParam(mpc::floatParam("loopstart", "Loop Start", 0.0f, 100.0f, 30.0f, "", 0));
        addParam(mpc::floatParam("loopend", "Loop End", 0.0f, 100.0f, 80.0f, "", 0));
        addParam(mpc::logParam("attack", "Attack", 1.0f, 5000.0f, 250.0f, "", 0));
        addParam(mpc::logParam("decay", "Decay", 1.0f, 5000.0f, 800.0f, "", 0));
        addParam(mpc::floatParam("sustain", "Sustain", 0.0f, 100.0f, 85.0f, "", 0));
        addParam(mpc::logParam("release", "Release", 1.0f, 8000.0f, 1200.0f, "", 0));
        mpc::Param mouth = mpc::floatParam("mouth", "Mouth", 0.0f, 1.0f, 0.0f, "", 2);
        mouth.automatable = true;    // must be automatable or the MPC ignores the change message
        addParam(mouth);
        mpc::Param splat = mpc::intParam("splat", "Splat", 0, 9, 0, "");
        splat.automatable = true;
        addParam(splat);
        std::vector<std::string> presetNames;
        for (int i = 0; i < kNumPresets; ++i) presetNames.push_back(kPresets[i].name);
        addParam(mpc::choiceParam("preset", "Preset", presetNames, 0));

        // Built-in programs (the MPC's own preset list) mirror the Preset parameter: same table,
        // and each program also sets Preset to its own index so the name on screen follows.
        for (int i = 0; i < kNumPresets; ++i)
        {
            std::vector<float> v(kPresets[i].v, kPresets[i].v + 11);
            v.push_back(0); v.push_back(0); v.push_back((float)i);   // Mouth, Splat, Preset
            addProgram(kPresets[i].name, v);
        }

        buildSynthVoices();
        loadRecordings();
    }

    void prepare(double sampleRate, int) override
    {
        sampleRate_ = (float)sampleRate;
        reset();
    }

    void reset() override
    {
        for (Voice& v : voices_) v = Voice();
        lowShelf_.reset(); peak_.reset(); highShelf_.reset();
        lastSize_ = 1e9f;
        bend_ = 0;
        mouthFrame_ = -1;
        splatFrame_ = -1;
        outputsLive_ = false;   // don't touch Mouth/Splat after a load until a note plays
        lastPreset_ = getInt(kPreset);   // a load restores every value itself; don't re-apply the preset
        lastBreed_ = getInt(kBreed); lastVoice_ = getInt(kVoice);   // and don't snap a loaded sound either
        gain_ = std::pow(10.0f, get(kVolume) / 20.0f);
        // Mouth and Splat are display-only: leave their stored values alone here (a state load
        // must round-trip them); the next audio block rewrites both.
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int numFrames = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const float sr = sampleRate_;

        // ---- Preset picked on screen or by Q-Link: load its sound into parameters 0..10 ----
        const int preset = mpc::clamp(getInt(kPreset), 0, kNumPresets - 1);
        if (preset != lastPreset_)
        {
            lastPreset_ = preset;
            for (int i = 0; i < 11; ++i) { set(i, kPresets[preset].v[i]); notifyHostParameterChanged(i); }
        }

        // ---- Voice only ever lands on a sound this breed really has ----
        {
            const int b = mpc::clamp(getInt(kBreed), 0, kNumBreeds - 1);
            const int v = mpc::clamp(getInt(kVoice), 0, kNumVoiceTypes - 1);
            if (b != lastBreed_ || v != lastVoice_)
            {
                int nv = v;
                if (!hasVoice(b, v))
                    nv = (b == lastBreed_) ? stepVoice(b, v, v > lastVoice_ ? 1 : -1) : nearestVoice(b, v);
                if (nv != v) { set(kVoice, (float)nv); notifyHostParameterChanged(kVoice); }
                lastBreed_ = b; lastVoice_ = nv;
            }
        }

        // ---- per-block parameter reads and coefficient updates ----
        const int mode = mpc::clamp(getInt(kMode), 0, 2);
        float ls01 = get(kLoopStart) * 0.01f, le01 = get(kLoopEnd) * 0.01f;
        if (le01 < ls01) std::swap(ls01, le01);
        const float targetGain = std::pow(10.0f, get(kVolume) / 20.0f);
        const float bendSemis = bend_ * 2.0f;
        for (Voice& v : voices_) v.env.setTimes(get(kAttack), get(kDecay), get(kSustain), get(kRelease), sr);

        const float size = mpc::clamp(get(kSize) * 0.01f, -1.0f, 1.0f);
        if (std::fabs(size - lastSize_) > 0.002f)
        {
            lowShelf_.shelf(sr, 220.0f, 9.0f * size, false);
            peak_.peaking(sr, mpc::clamp(900.0f * std::pow(2.0f, -1.3f * size), 150.0f, 5000.0f), 1.3f, 4.0f);
            highShelf_.shelf(sr, 3500.0f, -6.0f * size, true);
            lastSize_ = size;
        }
        const float followRelease = std::exp(-1.0f / (0.06f * sr));   // 60 ms

        // ---- render, splitting the block at MIDI events ----
        int frame = 0, mi = 0;
        while (frame < numFrames)
        {
            while (mi < ctx.numMidiEvents && ctx.midi[mi].sampleOffset <= frame) handleMidi(ctx.midi[mi++]);
            int end = numFrames;
            if (mi < ctx.numMidiEvents) end = mpc::clamp(ctx.midi[mi].sampleOffset, frame + 1, numFrames);
            const int len = end - frame;

            for (Voice& v : voices_)
            {
                if (!v.active()) continue;
                const Sample& s = *v.s;
                const float* d = s.data.data();
                const int n = (int)s.data.size();

                if (v.lsKey != ls01 || v.leKey != le01) computeLoop(v, ls01, le01);
                const double ls = v.ls, le = v.le;
                const int vm = mode;
                const double loopLen = le - ls;
                const double xf = std::min(0.04 * s.rate, loopLen * 0.3);   // Loop-mode crossfade, up to 40 ms
                const double pxf = std::min(0.012 * s.rate, loopLen * 0.25); // Ping-Pong turnaround blend, up to 12 ms

                const double incEnd = std::pow(2.0, ((float)v.note - s.root + bendSemis) / 12.0) * s.rate / sr;
                const double incStart = v.incPrev > 0 ? v.incPrev : incEnd;
                v.incPrev = incEnd;

                for (int i = 0; i < len; ++i)
                {
                    const double inc = incStart + (incEnd - incStart) * (double)i / len;
                    const float e = v.env.next() * v.amp;
                    float x;
                    if (vm == kLoop && v.pos >= le - xf && v.pos < le && xf > 1)
                    {
                        const float t = (float)((v.pos - (le - xf)) / xf);   // 0..1 across the crossfade
                        x = hermite(d, n, v.pos) * std::cos(t * kPi * 0.5f) + hermite(d, n, v.pos - loopLen) * std::sin(t * kPi * 0.5f);
                    }
                    else if (vm == kPingPong && v.turnAt >= 0 && pxf > 1 && std::fabs(v.pos - v.turnAt) < pxf)
                    {
                        // Just after a turnaround: blend from the recording carrying on the way it was going
                        // (mirror of the new position) into the reflected reading, so the direction change
                        // has no kink and no click (hardware test 8).
                        const double cont = 2.0 * v.turnAt - v.pos;
                        const float w = 0.5f - 0.5f * std::cos((float)(std::fabs(v.pos - v.turnAt) / pxf) * kPi);
                        x = hermite(d, n, v.pos);
                        if (cont >= 0 && cont < n - 2) x = hermite(d, n, cont) * (1.0f - w) + x * w;
                    }
                    else
                        x = hermite(d, n, v.pos);
                    const float ax = std::fabs(x);
                    v.follow = ax > v.follow ? ax : v.follow * followRelease;
                    x *= e;
                    outL[frame + i] += x;
                    if (outR) outR[frame + i] += x;

                    if (vm == kPingPong && v.pos >= ls)   // once inside the loop, bounce between its ends
                    {
                        v.pos += inc * v.dir;
                        if (v.pos >= le) { v.pos = le - (v.pos - le); v.dir = -1; v.turnAt = le; }
                        if (v.pos <= ls) { v.pos = ls + (ls - v.pos); v.dir = 1; v.turnAt = ls; }
                    }
                    else
                    {
                        v.pos += inc;
                        if (vm == kLoop && v.pos >= le) v.pos -= loopLen;
                        if (vm == kOneShot && v.pos >= n - 1) { v.env.stage = Envelope::Idle; v.env.level = 0; break; }
                    }
                    if (!v.env.active()) break;
                }
            }
            frame = end;
        }

        // ---- bus: Size EQ -> volume ----
        for (int i = 0; i < numFrames; ++i)
        {
            gain_ += 0.002f * (targetGain - gain_);
            for (int ch = 0; ch < (outR ? 2 : 1); ++ch)
            {
                float* o = ch == 0 ? outL : outR;
                float x = o[i] * 0.5f;
                x = highShelf_.run(ch, peak_.run(ch, lowShelf_.run(ch, x)));
                o[i] = x * gain_;
            }
        }

        if (outputsLive_) updateMouth();
    }

    bool formatValue(int index, float v, std::string& out) override
    {
        char buf[32];
        if (index == kSize)
        {
            const char* label = v < -70 ? "Toy" : v < -30 ? "Small" : v < 30 ? "Medium" : v < 70 ? "Large" : v < 95 ? "Giant" : "Kaiju";
            std::snprintf(buf, sizeof(buf), "%s %+d", label, (int)std::lround(v));
        }
        else if (index == kSplat)
        {
            static const char* const spot[4] = {"Quiet", "Left", "Middle", "Right"};
            const int f = mpc::clamp((int)std::lround(v), 0, 9);
            std::snprintf(buf, sizeof(buf), "%s", spot[f == 0 ? 0 : 1 + (f - 1) / 3]);
        }
        else if (index == kMouth)
        {
            static const char* const shut[4] = {"Shut", "Open", "Wide", "AWOO"};
            std::snprintf(buf, sizeof(buf), "%s", shut[mpc::clamp((int)std::lround(v * 3.0f), 0, 3)]);
        }
        // Units live in the display text itself: the skin's WithSuffix modifier did not draw on the MPC One.
        else if (index == kVolume)
        {
            const float db = std::fabs(v) < 0.05f ? 0.0f : v;
            std::snprintf(buf, sizeof(buf), "%.1f dB", (double)db);
        }
        else if (index == kLoopStart || index == kLoopEnd || index == kSustain)
            std::snprintf(buf, sizeof(buf), "%d %%", (int)std::lround(v));
        else if (index == kAttack || index == kDecay || index == kRelease)
        {
            if (v >= 1000.0f) std::snprintf(buf, sizeof(buf), "%.1f s", (double)(v / 1000.0f));
            else std::snprintf(buf, sizeof(buf), "%d ms", (int)std::lround(v));
        }
        else
            return false;
        out = buf;
        return true;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Dog Hole";
        info.vendor = "Acid-Island";
        info.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version = 1009;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        info.tailSamples = 0;
        return info;
    }
    static constexpr char kUid[5] = "AHwr";

    // Loop points for one voice: Loop Start / Loop End as % of the recording, widened to at least
    // 250 ms of playback at this pitch, then the end nudged (within ~10 ms) to the spot whose
    // waveform best matches the start, so the join is as seamless as possible.
    void computeLoop(Voice& v, float ls01, float le01)
    {
        v.lsKey = ls01; v.leKey = le01;
        const Sample& s = *v.s;
        const float* d = s.data.data();
        const int n = (int)s.data.size();
        const double minLen = 0.25 * s.rate * std::pow(2.0, ((float)v.note - s.root) / 12.0);
        double ls = ls01 * (n - 2), le = le01 * (n - 2);
        if (le - ls < minLen)
        {
            const double mid = 0.5 * (ls + le);
            ls = std::max(0.0, mid - 0.5 * minLen);
            le = std::min((double)(n - 2), ls + minLen);
            ls = std::max(0.0, le - minLen);
        }
        const int W = 24;
        const int a = (int)ls;
        const int reach = (int)std::min(0.01 * s.rate, (le - ls) * 0.1);
        int best = (int)le;
        float bestErr = 1e30f;
        for (int c = (int)le - reach; c <= (int)le + reach; ++c)
        {
            if (c - W < a + W + 1 || c + W >= n - 2 || a - W < 0) continue;
            float err = 0;
            for (int k = -W; k < W; ++k) { const float diff = d[c + k] - d[a + k]; err += diff * diff; }
            if (err < bestErr) { bestErr = err; best = c; }
        }
        v.ls = ls;
        v.le = std::min((double)(n - 2), (double)best + (ls - a));   // keep the fractional part of ls
    }

    void setMouth(int frame)
    {
        if (frame == mouthFrame_) return;
        mouthFrame_ = frame;
        setNormalised(kMouth, (float)frame / 3.0f);
#if DOGHOLE_NOTIFY_MOUTH
        notifyHostParameterChanged(kMouth);
#endif
    }

    void setSplat(int frame)
    {
        if (frame == splatFrame_) return;
        splatFrame_ = frame;
        set(kSplat, (float)frame);
#if DOGHOLE_NOTIFY_MOUTH
        notifyHostParameterChanged(kSplat);
#endif
    }

    void updateMouth()
    {
        // Loudest active voice decides: envelope level x how loud the recording is right now
        // (so barks in a loop open and shut) x how wide this kind of sound opens the mouth.
        float open = 0;
        for (const Voice& v : voices_)
        {
            if (!v.active()) continue;
            const float loud = mpc::clamp(v.follow * 3.0f, 0.0f, 1.0f);
            open = std::fmax(open, v.env.level * loud * kMouthOpen[v.voiceType]);
        }
        const int frame = open < 0.12f ? 0 : open < 0.4f ? 1 : open < 0.7f ? 2 : 3;
        setMouth(frame);
        bool sounding = false;
        for (const Voice& v : voices_) if (v.active() && v.env.level > 0.01f) sounding = true;
        setSplat(sounding ? 1 + splatSpot_ * 3 + splatColour_ : 0);
    }

    void buildSynthVoices()
    {
        //                 root  sec  att   decay  vowelA vowelB morph  bend s/t/e        vib     noise rough jitter pant
        const SynthSpec howl   {64, 2.2f, 0.15f, 0,     &kOO, &kAH, 0.4f, -3, 0.25f, 0,  5.0f, 0.20f, 0.03f, 0.0f, 0.10f, false};
        const SynthSpec whine  {76, 1.6f, 0.05f, 0,     &kEE, &kEE, 0.7f, -1, 0.6f,  1,  7.0f, 0.30f, 0.05f, 0.0f, 0.15f, false};
        const SynthSpec bark   {55, 0.35f, 0.004f, 0.09f, &kAH, &kUH, 2.5f, 5, 0.2f, -4,  0.0f, 0.0f, 0.35f, 0.3f, 0.30f, false};
        const SynthSpec growl  {40, 2.0f, 0.10f, 0,     &kUH, &kOO, 0.5f, 0, 0,      0,  0.0f, 0.0f, 0.25f, 0.8f, 0.50f, false};
        const SynthSpec pant   {60, 1.5f, 0.02f, 0,     &kAH, &kAH, 0.0f, 0, 0,      0,  0.0f, 0.0f, 0.9f,  0.0f, 0.0f,  true};
        const SynthSpec squeal {79, 0.9f, 0.02f, 0.5f,  &kEE, &kAH, 1.2f, 0, 0.12f,  3,  9.0f, 0.25f, 0.04f, 0.0f, 0.1f,  false};
        // Howl Bay Whine Bark Woof Yip Growl Snort Pant Squeal
        const SynthSpec* specs[kNumVoiceTypes] = {&howl, &howl, &whine, &bark, &bark, &squeal, &growl, &growl, &pant, &squeal};
        for (int i = 0; i < kNumVoiceTypes; ++i) synthesizeVoice(synth_[i], *specs[i], 1234u + 77u * (uint32_t)i);
    }

    static int findName(const char* s, const char* const* names, int count)
    {
        for (int i = 0; i < count; ++i) if (strcasecmp(s, names[i]) == 0) return i;
        return -1;
    }

    void loadRecordings()
    {
        std::string text;
        if (!mpc::readTextFile(mpc::contentPath("dogs.txt"), text)) return;
        size_t p = 0;
        while (p < text.size())
        {
            size_t e = text.find('\n', p);
            if (e == std::string::npos) e = text.size();
            const std::string line = text.substr(p, e - p);
            p = e + 1;
            if (line.empty() || line[0] == '#') continue;
            char breedS[64] = {0}, voiceS[64] = {0}, file[512] = {0};
            float root = 60;
            const int got = std::sscanf(line.c_str(), "%63s %63s %f %511s", breedS, voiceS, &root, file);
            if (got < 4) continue;
            const int b = findName(breedS, kBreedNames, kNumBreeds), v = findName(voiceS, kVoiceNames, kNumVoiceTypes);
            if (b < 0 || v < 0) continue;
            dsp::WavData w;
            if (!dsp::loadWav(mpc::contentPath(file), w) || w.numFrames() < 64) continue;
            Sample s;
            const size_t frames = std::min(w.numFrames(), kMaxFramesPerFile);
            s.data.assign(frames, 0.0f);
            for (int c = 0; c < w.numChannels(); ++c)
                for (size_t i = 0; i < frames; ++i) s.data[i] += w.channels[(size_t)c][i] / (float)w.numChannels();
            s.rate = (float)w.sampleRate;
            s.root = root;   // the key that plays this recording at its original speed
            recordings_.push_back(std::move(s));
            slots_[b][v].push_back((int)recordings_.size() - 1);
        }
    }

    const Sample* pickSample(int breed, int voice) const
    {
        // One recording per breed + sound. A sound this breed lacks (an old project) plays its nearest real one.
        int v = voice;
        if (slots_[breed][v].empty()) v = nearestVoice(breed, voice);
        if (slots_[breed][v].empty()) return &synth_[voice];   // Content folder missing: built-in voice
        return &recordings_[(size_t)slots_[breed][v][0]];
    }

    void handleMidi(const mpc::MidiEvent& e)
    {
        if (e.isNoteOn()) noteOn(e.note(), e.velocity() / 127.0f);
        else if (e.isNoteOff()) { for (Voice& v : voices_) if (v.note == e.note() && v.active()) v.env.noteOff(); }
        else if (e.isAllNotesOff()) { for (Voice& v : voices_) v.env.noteOff(); }
        else if (e.isPitchBend()) bend_ = e.pitchBend() / 8192.0f;
    }

    void noteOn(int note, float vel)
    {
        Voice* v = &voices_[0];
        for (Voice& c : voices_)
        {
            if (!c.active()) { v = &c; break; }
            if (c.order < v->order) v = &c;   // steal the oldest
        }
        const int breed = mpc::clamp(getInt(kBreed), 0, kNumBreeds - 1);
        const int voice = mpc::clamp(getInt(kVoice), 0, kNumVoiceTypes - 1);
        *v = Voice();
        v->s = pickSample(breed, voice);
        v->voiceType = voice;
        v->note = note;
        v->order = ++counter_;
        v->amp = 1.0f - kVelSens + kVelSens * vel;
        v->pos = 0;
        v->dir = 1;
        v->env.noteOn();
        outputsLive_ = true;
        // New graffiti word position (never the same spot twice in a row) and colour.
        splatSpot_ = (splatSpot_ + 1 + (int)(rng_.next01() * 1.999f)) % 3;
        splatColour_ = (int)(rng_.next01() * 2.999f);
    }

    Sample synth_[kNumVoiceTypes];
    std::vector<Sample> recordings_;
    std::vector<int> slots_[kNumBreeds][kNumVoiceTypes];
    Voice voices_[kMaxVoices];
    Biquad lowShelf_, peak_, highShelf_;
    float sampleRate_ = 44100.0f, gain_ = 0.5f, lastSize_ = 1e9f, bend_ = 0;
    bool outputsLive_ = false;
    int lastPreset_ = 0, lastBreed_ = 0, lastVoice_ = 0;
    int mouthFrame_ = -1, splatFrame_ = -1, splatSpot_ = 0, splatColour_ = 0;
    Rng rng_;
    uint32_t counter_ = 0;
};

MPC_PLUGIN_ENTRY(DogHole)
