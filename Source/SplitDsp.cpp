#include "SplitDsp.h"

using namespace juce;
using split::maxBands;
using split::maxCuts;

namespace
{
    constexpr int controlStep = 16;   // Trennfrequenzen (minimalphasig) alle 16 Samples nachführen

    float coefficient (double seconds, double sampleRate)
    {
        return (float) std::exp (-1.0 / jmax (1.0, seconds * sampleRate));
    }
}

//==============================================================================
split::Cuts Splitter::sanitise (const split::Cuts& in, int numCuts, double sr)
{
    split::Cuts f = in;
    const float top = (float) jmin ((double) split::maxHz, sr * 0.45);
    const float minRatio = std::pow (2.0f, 1.0f / 6.0f);

    numCuts = jlimit (0, maxCuts, numCuts);
    std::sort (f.begin(), f.begin() + numCuts);
    for (int k = 0; k < numCuts; ++k)
    {
        const float lo = k == 0 ? split::minHz : f[(size_t) k - 1] * minRatio;
        f[(size_t) k] = jlimit (lo, top, f[(size_t) k]);
    }
    // von oben her nochmal, falls oben angestoßen
    for (int k = numCuts - 2; k >= 0; --k)
        f[(size_t) k] = jmin (f[(size_t) k], f[(size_t) k + 1] / minRatio);
    for (int k = numCuts; k < maxCuts; ++k)
        f[(size_t) k] = top;
    return f;
}

void Splitter::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    maxBlock = jmax (1, maxBlockSize);

    dsp::ProcessSpec spec { sampleRate, (uint32) maxBlock, 2 };
    for (auto& f : splitFilters)
    {
        f.prepare (spec);
        f.setType (dsp::LinkwitzRileyFilterType::lowpass);
    }
    for (auto& row : allpasses)
        for (auto& f : row)
        {
            f.prepare (spec);
            f.setType (dsp::LinkwitzRileyFilterType::allpass);
        }
    for (auto& s : freqSmooth)
        s.reset (sampleRate / controlStep, 0.05);

    linear.prepare();

    fastRel = coefficient (0.030, sampleRate);
    slowAtt = coefficient (0.030, sampleRate);
    holdSamples = (int) (0.02 * sampleRate);
    tAtt = coefficient (0.0005, sampleRate);
    tRel = coefficient (0.040, sampleRate);

    reset();
}

void Splitter::reset()
{
    for (auto& f : splitFilters) f.reset();
    for (auto& row : allpasses)
        for (auto& f : row) f.reset();
    linear.reset();
    envFast = envSlow = transient = 0.0f;
        holdCount = 0;
    first = true;
}

int Splitter::process (const float* const* in, int n, Bands& bands, const Settings& s)
{
    const int numBands = split::activeBands (s.mode, s.numBands);

    if (first || s.mode != lastMode || (s.mode == split::Mode::frequency && s.linearPhase != lastLinear))
    {
        // Moduswechsel: Zustände leeren, Frequenzen ohne Gleiten übernehmen
        for (auto& f : splitFilters) f.reset();
        for (auto& row : allpasses)
            for (auto& f : row) f.reset();
        linear.reset();
        envFast = envSlow = transient = 0.0f;
        holdCount = 0;
        const auto f = sanitise (s.crossover, numBands - 1, sampleRate);
        for (int k = 0; k < maxCuts; ++k)
            freqSmooth[(size_t) k].setCurrentAndTargetValue (f[(size_t) k]);
        setMinimumPhaseFrequencies (f);
        lastMinBands = numBands;
        lastMode = s.mode;
        lastLinear = s.linearPhase;
        first = false;
    }

    switch (s.mode)
    {
        case split::Mode::frequency:
        {
            const auto f = sanitise (s.crossover, numBands - 1, sampleRate);
            if (s.linearPhase)
                processLinear (in, n, bands, numBands, f);
            else
                processMinimumPhase (in, n, bands, numBands, f);
            break;
        }

        case split::Mode::midSide:
            for (int i = 0; i < n; ++i)
            {
                const float m = 0.5f * (in[0][i] + in[1][i]), sd = 0.5f * (in[0][i] - in[1][i]);
                bands[0].setSample (0, i, m);
                bands[0].setSample (1, i, m);
                bands[1].setSample (0, i, sd);
                bands[1].setSample (1, i, -sd);
            }
            break;

        case split::Mode::leftRight:
            bands[0].copyFrom (0, 0, in[0], n);
            bands[0].clear (1, 0, n);
            bands[1].clear (0, 0, n);
            bands[1].copyFrom (1, 0, in[1], n);
            break;

        case split::Mode::transient:
        {
            // Empfindlichkeit 0..1 -> Steilheit 0,25..8 (wie stark das Verhältnis schnell/langsam ausschlägt)
            const float k = 0.25f * std::pow (32.0f, jlimit (0.0f, 1.0f, s.sensitivity));
            for (int i = 0; i < n; ++i)
            {
                // Spitzenwert mit Halten (20 ms, länger als eine Halbwelle bei 50 Hz): ohne Welligkeit bei Dauertönen
                const float d = jmax (std::abs (in[0][i]), std::abs (in[1][i]));
                if (d >= envFast)
                {
                    envFast = d;
                    holdCount = holdSamples;
                }
                else if (holdCount > 0)
                    --holdCount;
                else
                    envFast = d + fastRel * (envFast - d);

                // langsame Hüllkurve: steigt träge, fällt sofort mit -> Verhältnis > 1 nur beim Einsatz
                envSlow = envFast > envSlow ? envFast + slowAtt * (envSlow - envFast) : envFast;
                const float target = jlimit (0.0f, 1.0f, (envFast / (envSlow + 1.0e-6f) - 1.0f) * k);
                transient = target + (target > transient ? tAtt : tRel) * (transient - target);

                for (int ch = 0; ch < 2; ++ch)
                {
                    const float x = in[ch][i];
                    const float t = transient * x;
                    bands[0].setSample (ch, i, t);
                    bands[1].setSample (ch, i, x - t);   // Summe exakt = x
                }
            }
            break;
        }
    }

    return numBands;
}

//==============================================================================
// minimalphasig

void Splitter::setMinimumPhaseFrequencies (const split::Cuts& f)
{
    for (int k = 0; k < maxCuts; ++k)
    {
        splitFilters[(size_t) k].setCutoffFrequency (f[(size_t) k]);
        for (int b = 0; b < maxCuts; ++b)
            allpasses[(size_t) b][(size_t) k].setCutoffFrequency (f[(size_t) k]);
    }
}

void Splitter::processMinimumPhase (const float* const* in, int n, Bands& bands, int numBands, const split::Cuts& target)
{
    const int numCuts = numBands - 1;

    if (numBands != lastMinBands)
    {
        for (auto& f : splitFilters) f.reset();
        for (auto& row : allpasses)
            for (auto& f : row) f.reset();
        for (int k = 0; k < maxCuts; ++k)
            freqSmooth[(size_t) k].setCurrentAndTargetValue (target[(size_t) k]);
        setMinimumPhaseFrequencies (target);
        lastMinBands = numBands;
    }

    for (int k = 0; k < maxCuts; ++k)
        freqSmooth[(size_t) k].setTargetValue (target[(size_t) k]);

    for (int start = 0; start < n; start += controlStep)
    {
        const int len = jmin (controlStep, n - start);

        bool moving = false;
        for (auto& s : freqSmooth)
            moving = moving || s.isSmoothing();
        if (moving)
        {
            split::Cuts f;
            for (int k = 0; k < maxCuts; ++k)
                f[(size_t) k] = freqSmooth[(size_t) k].getNextValue();
            setMinimumPhaseFrequencies (f);
        }

        for (int ch = 0; ch < 2; ++ch)
        {
            const float* x = in[ch] + start;
            for (int i = 0; i < len; ++i)
            {
                float rest = x[i];
                for (int k = 0; k < numCuts; ++k)
                {
                    float lo = 0.0f, hi = 0.0f;
                    splitFilters[(size_t) k].processSample (ch, rest, lo, hi);
                    // Band k hat die Trennungen k+1.. nicht durchlaufen: deren Allpässe nachholen
                    for (int j = k + 1; j < numCuts; ++j)
                        lo = allpasses[(size_t) k][(size_t) j].processSample (ch, lo);
                    bands[(size_t) k].setSample (ch, start + i, lo);
                    rest = hi;
                }
                bands[(size_t) numCuts].setSample (ch, start + i, rest);
            }
        }
    }
}

//==============================================================================
// linearphasig

void Splitter::Linear::prepare()
{
    window.resize ((size_t) firTaps);
    for (int m = 0; m < firTaps; ++m)
    {
        const double a = MathConstants<double>::twoPi * m / (firTaps - 1);
        window[(size_t) m] = (float) (0.42 - 0.5 * std::cos (a) + 0.08 * std::cos (2.0 * a));   // Blackman
    }

    for (auto& set : kernels)
        for (auto& k : set)
            k.assign ((size_t) fftSize * 2, 0.0f);
    for (auto& h : history)
        h.assign ((size_t) fftSize, 0.0f);
    for (auto& ch : outFifo)
        for (auto& b : ch)
            b.assign ((size_t) hop, 0.0f);
    inSpectrum.assign ((size_t) fftSize * 2, 0.0f);
    work.assign ((size_t) fftSize * 2, 0.0f);
    for (auto& l : lowNew) l.assign ((size_t) hop, 0.0f);
    for (auto& l : lowOld) l.assign ((size_t) hop, 0.0f);
    designedCuts = -1;
}

void Splitter::Linear::reset()
{
    for (auto& h : history)
        std::fill (h.begin(), h.end(), 0.0f);
    for (auto& ch : outFifo)
        for (auto& b : ch)
            std::fill (b.begin(), b.end(), 0.0f);
    fifoPos = 0;
    designedCuts = -1;
}

void Splitter::Linear::design (const split::Cuts& f, int numCuts, double sr, int set)
{
    constexpr int centre = (firTaps - 1) / 2;
    for (int c = 0; c < numCuts; ++c)
    {
        const double wc = f[(size_t) c] / sr;   // Grenzfrequenz relativ zur Abtastrate
        std::fill (work.begin(), work.end(), 0.0f);
        double sum = 0.0;
        for (int m = 0; m < firTaps; ++m)
        {
            const double x = m - centre;
            const double sinc = x == 0.0 ? 2.0 * wc : std::sin (MathConstants<double>::twoPi * wc * x) / (MathConstants<double>::pi * x);
            work[(size_t) m] = (float) (sinc * window[(size_t) m]);
            sum += work[(size_t) m];
        }
        for (int m = 0; m < firTaps; ++m)
            work[(size_t) m] = (float) (work[(size_t) m] / sum);   // Gleichanteil exakt 1

        fft.performRealOnlyForwardTransform (work.data(), true);
        std::copy (work.begin(), work.end(), kernels[(size_t) set][(size_t) c].begin());
    }
}

void Splitter::Linear::runHop (int numBands, bool crossfade)
{
    constexpr int centre = (firTaps - 1) / 2;
    const int numCuts = numBands - 1;
    constexpr int numBins = fftSize / 2 + 1;

    for (int ch = 0; ch < 2; ++ch)
    {
        auto& hist = history[(size_t) ch];
        std::fill (inSpectrum.begin(), inSpectrum.end(), 0.0f);
        std::copy (hist.begin(), hist.end(), inSpectrum.begin());
        fft.performRealOnlyForwardTransform (inSpectrum.data(), true);

        const auto filter = [&] (const std::vector<float>& kernel, std::vector<float>& out)
        {
            for (int k = 0; k < numBins; ++k)
            {
                const float ar = inSpectrum[(size_t) (2 * k)], ai = inSpectrum[(size_t) (2 * k + 1)];
                const float br = kernel[(size_t) (2 * k)], bi = kernel[(size_t) (2 * k + 1)];
                work[(size_t) (2 * k)] = ar * br - ai * bi;
                work[(size_t) (2 * k + 1)] = ar * bi + ai * br;
            }
            std::fill (work.begin() + 2 * numBins, work.end(), 0.0f);
            fft.performRealOnlyInverseTransform (work.data());
            std::copy (work.begin() + (fftSize - hop), work.begin() + fftSize, out.begin());   // gültiger Teil
        };

        for (int c = 0; c < numCuts; ++c)
        {
            filter (kernels[(size_t) activeSet][(size_t) c], lowNew[(size_t) c]);
            if (crossfade)
            {
                filter (kernels[(size_t) (1 - activeSet)][(size_t) c], lowOld[(size_t) c]);
                for (int i = 0; i < hop; ++i)
                {
                    const float a = ((float) i + 0.5f) / (float) hop;
                    lowNew[(size_t) c][(size_t) i] = lowOld[(size_t) c][(size_t) i] + a * (lowNew[(size_t) c][(size_t) i] - lowOld[(size_t) c][(size_t) i]);
                }
            }
        }

        auto& out = outFifo[(size_t) ch];
        for (int i = 0; i < hop; ++i)
        {
            const float delayed = hist[(size_t) (fftSize - hop + i - centre)];
            float below = 0.0f;
            for (int c = 0; c < numCuts; ++c)
            {
                const float low = lowNew[(size_t) c][(size_t) i];
                out[(size_t) c][(size_t) i] = low - below;
                below = low;
            }
            out[(size_t) numCuts][(size_t) i] = delayed - below;   // Summe aller Bänder = verzögertes Original
        }

        // Verlauf um einen Hop weiterschieben
        std::memmove (hist.data(), hist.data() + hop, sizeof (float) * (size_t) (fftSize - hop));
    }
}

void Splitter::processLinear (const float* const* in, int n, Bands& bands, int numBands, const split::Cuts& target)
{
    const int numCuts = numBands - 1;

    for (int i = 0; i < n; ++i)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            linear.history[(size_t) ch][(size_t) (fftSize - hop + linear.fifoPos)] = in[ch][i];
            for (int b = 0; b < numBands; ++b)
                bands[(size_t) b].setSample (ch, i, linear.outFifo[(size_t) ch][(size_t) b][(size_t) linear.fifoPos]);
        }

        if (++linear.fifoPos == hop)
        {
            linear.fifoPos = 0;

            bool crossfade = false;
            if (linear.designedCuts != numCuts)
            {
                linear.design (target, numCuts, sampleRate, linear.activeSet);
                linear.designedFor = target;
                linear.designedCuts = numCuts;
            }
            else
            {
                bool changed = false;
                for (int c = 0; c < numCuts; ++c)
                    changed = changed || std::abs (target[(size_t) c] / linear.designedFor[(size_t) c] - 1.0f) > 0.002f;
                if (changed)
                {
                    // neue Kerne in den anderen Satz, über einen Hop überblenden (keine Knackser beim Ziehen)
                    linear.activeSet = 1 - linear.activeSet;
                    linear.design (target, numCuts, sampleRate, linear.activeSet);
                    linear.designedFor = target;
                    crossfade = true;
                }
            }
            linear.runHop (numBands, crossfade);
        }
    }
}
