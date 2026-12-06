#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

/** Aufteilung von FH Split - ohne JUCE-Processor, damit der Test sie direkt messen kann.

    Teilt ein Stereosignal in 2 bis 4 Stereo-Bänder, deren Summe ohne Bearbeitung wieder das Original ergibt:

      Frequenz, minimalphasig  Linkwitz-Riley 4. Ordnung als Baum. Jedes Band läuft zusätzlich durch die Allpässe
                               der Trennfrequenzen, die es nicht selbst durchlaufen hat. Damit ist die Summe ein
                               reiner Allpass: Betrag exakt flach, Latenz 0.
      Frequenz, linearphasig   FIR-Tiefpässe (gefensterter Sinc, 4095 Taps) per FFT; Band k = TP(k) - TP(k-1),
                               oberstes Band = verzögertes Original - TP(letzter). Summe = Original, phasentreu,
                               Latenz linearLatency Samples.
      Mitte/Seite              Band 0 = (M, M), Band 1 = (S, -S). Summe = (L, R).
      Links/Rechts             Band 0 = (L, 0), Band 1 = (0, R).
      Transient/Sustain        Hüllkurven-Verhältnis schnell/langsam ergibt t in 0..1; Band 0 = t·x, Band 1 = (1-t)·x. */
namespace split
{
    enum class Mode { frequency = 0, midSide, leftRight, transient };
    constexpr int maxBands = 4, maxCuts = maxBands - 1;
    constexpr float minHz = 20.0f, maxHz = 20000.0f;
    using Cuts = std::array<float, maxCuts>;

    /** Bänder, die im Modus wirklich benutzt werden. */
    inline int activeBands (Mode m, int frequencyBands) { return m == Mode::frequency ? juce::jlimit (2, maxBands, frequencyBands) : 2; }
}

class Splitter
{
public:
    struct Settings
    {
        split::Mode mode = split::Mode::frequency;
        int numBands = 3;                                   // nur im Frequenz-Modus (2..4)
        bool linearPhase = false;
        split::Cuts crossover { 150.0f, 2500.0f, 8000.0f }; // Hz, aufsteigend
        float sensitivity = 0.5f;                           // Transient/Sustain, 0..1
    };

    // Linearphase: FIR-Länge, FFT-Größe, Blockgröße (Hop). Latenz = Hop + (Taps-1)/2.
    static constexpr int firTaps = 4095, fftOrder = 13, fftSize = 1 << fftOrder, hop = 1024;
    static constexpr int linearLatency = hop + (firTaps - 1) / 2;
    static_assert (hop + firTaps - 1 <= fftSize, "overlap-save needs hop + taps - 1 <= fftSize");

    void prepare (double sampleRate, int maxBlockSize);
    void reset();

    /** Latenz der Aufteilung (nur linearphasig > 0). */
    static int latencyFor (const Settings& s) { return s.mode == split::Mode::frequency && s.linearPhase ? linearLatency : 0; }

    /** Teilt 'numSamples' Stereo-Samples (in[0], in[1]) auf. bands[b] muss >= 2 Kanäle und >= numSamples haben.
        Gibt die Zahl der aktiven Bänder zurück; nur diese werden beschrieben. */
    int process (const float* const* in, int numSamples, std::array<juce::AudioBuffer<float>, split::maxBands>& bands,
                 const Settings&);

    /** Sortierte, gültige Trennfrequenzen (jede mindestens 1/6 Oktave über der vorigen, unter Nyquist). */
    static split::Cuts sanitise (const split::Cuts&, int numCuts, double sampleRate);

private:
    using Bands = std::array<juce::AudioBuffer<float>, split::maxBands>;

    //--- minimalphasig ---------------------------------------------------------------
    void processMinimumPhase (const float* const* in, int n, Bands&, int numBands, const split::Cuts& target);
    void setMinimumPhaseFrequencies (const split::Cuts&);

    using LR = juce::dsp::LinkwitzRileyFilter<float>;
    std::array<LR, split::maxCuts> splitFilters;                                // Trennung bei f[k]
    std::array<std::array<LR, split::maxCuts>, split::maxCuts> allpasses;       // allpasses[band][k]
    std::array<juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative>, split::maxCuts> freqSmooth;
    int lastMinBands = 0;

    //--- linearphasig ----------------------------------------------------------------
    struct Linear
    {
        void prepare();
        void reset();
        void design (const split::Cuts& f, int numCuts, double sampleRate, int set);
        void runHop (int numBands, bool crossfade);

        juce::dsp::FFT fft { fftOrder };
        std::vector<float> window;                                         // Blackman, firTaps
        std::array<std::array<std::vector<float>, split::maxCuts>, 2> kernels;   // [set][cut] Spektren (2*fftSize)
        int activeSet = 0;
        split::Cuts designedFor { 0, 0, 0 };
        int designedCuts = -1;

        std::array<std::vector<float>, 2> history;                         // je Kanal die letzten fftSize Eingangssamples
        std::array<std::array<std::vector<float>, split::maxBands>, 2> outFifo;   // [ch][band] hop Samples
        std::vector<float> inSpectrum, work;
        std::array<std::vector<float>, split::maxCuts> lowNew, lowOld;    // Tiefpass-Ausgänge des Hops
        int fifoPos = 0;
    };
    Linear linear;
    void processLinear (const float* const* in, int n, Bands&, int numBands, const split::Cuts& target);

    //--- Transient/Sustain -------------------------------------------------------------
    float envFast = 0.0f, envSlow = 0.0f, transient = 0.0f;
    float fastRel = 0, slowAtt = 0, tAtt = 0, tRel = 0;
    int holdSamples = 0, holdCount = 0;

    double sampleRate = 44100.0;
    int maxBlock = 512;
    split::Mode lastMode = split::Mode::frequency;
    bool lastLinear = false;
    bool first = true;
};
