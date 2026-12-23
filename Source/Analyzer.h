#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "FhSmooth.h"
#include <array>
#include <vector>

/** Spektrum-Analyzer für die Anzeige: der Audio-Thread schiebt Mono-Samples in eine sperrfreie Warteschlange,
    die GUI holt sie ab und rechnet die FFT (4096 Punkte, Hann-Fenster). Zwei Ströme: Eingang und Ausgang.
    Ein Vollaussteuerungs-Sinus liest 0 dBFS. Der Audio-Thread rechnet nichts außer dem Kopieren. */
class Analyzer
{
public:
    enum Stream { input = 0, output = 1 };
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder, numBins = fftSize / 2 + 1;

    Analyzer()
    {
        for (int s = 0; s < 2; ++s)
        {
            ring[(size_t) s].assign ((size_t) fftSize, 0.0f);
            smoothed[(size_t) s].assign ((size_t) numBins, -150.0f);
            target[(size_t) s].assign ((size_t) numBins, -150.0f);
            sums[(size_t) s].assign ((size_t) numBins + 1, 0.0);
        }
        window.resize ((size_t) fftSize);
        double sum = 0.0;
        for (int i = 0; i < fftSize; ++i)
        {
            window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (fftSize - 1));
            sum += window[(size_t) i];
        }
        normalise = (float) (2.0 / sum);
        fftData.resize ((size_t) fftSize * 2);
    }

    //--- Audio-Thread ---------------------------------------------------------------------
    /** Mono-Summe der Kanäle anhängen; ist die Warteschlange voll (Editor zu), wird verworfen. */
    void push (Stream s, const juce::AudioBuffer<float>& buffer) noexcept
    {
        auto& f = fifo[(size_t) s];
        const int n = juce::jmin (buffer.getNumSamples(), f.getFreeSpace());
        if (n <= 0)
            return;

        int start1, size1, start2, size2;
        f.prepareToWrite (n, start1, size1, start2, size2);
        const int channels = juce::jmin (2, buffer.getNumChannels());
        const float g = 1.0f / (float) channels;
        auto* dest = queue[(size_t) s].data();

        const auto copy = [&] (int from, int destStart, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                float sum = 0.0f;
                for (int ch = 0; ch < channels; ++ch)
                    sum += buffer.getSample (ch, from + i);
                dest[destStart + i] = sum * g;
            }
        };
        copy (0, start1, size1);
        copy (size1, start2, size2);
        f.finishedWrite (size1 + size2);
    }

    //--- GUI-Thread -----------------------------------------------------------------------
    /** Neue Samples abholen und Spektren aktualisieren (je Bild aufrufen, dt = Sekunden seit dem letzten Aufruf). */
    void update (double dt = 1.0 / 30.0)
    {
        const float up = pb::smooth::approach (dt, 35.0f), down = pb::smooth::approach (dt, 170.0f);
        for (int s = 0; s < 2; ++s)
        {
            auto& f = fifo[(size_t) s];
            auto& r = ring[(size_t) s];
            const int available = f.getNumReady();
            int start1, size1, start2, size2;
            f.prepareToRead (available, start1, size1, start2, size2);
            const auto* src = queue[(size_t) s].data();
            for (int i = 0; i < size1; ++i) { r[(size_t) ringPos[(size_t) s]] = src[start1 + i]; ringPos[(size_t) s] = (ringPos[(size_t) s] + 1) % fftSize; }
            for (int i = 0; i < size2; ++i) { r[(size_t) ringPos[(size_t) s]] = src[start2 + i]; ringPos[(size_t) s] = (ringPos[(size_t) s] + 1) % fftSize; }
            f.finishedRead (size1 + size2);

            auto& sm = smoothed[(size_t) s];
            auto& goal = target[(size_t) s];
            if (size1 + size2 > 0)
            {
                idle[(size_t) s] = 0.0;
                for (int i = 0; i < fftSize; ++i)
                    fftData[(size_t) i] = r[(size_t) ((ringPos[(size_t) s] + i) % fftSize)] * window[(size_t) i];
                std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);
                fft.performFrequencyOnlyForwardTransform (fftData.data(), true);
                for (int k = 0; k < numBins; ++k)
                    goal[(size_t) k] = juce::Decibels::gainToDecibels (fftData[(size_t) k] * normalise, -150.0f);
            }
            else if ((idle[(size_t) s] += dt) > 0.2)   // kürzere Lücken sind nur große Host-Puffer
            {
                for (auto& v : sm)
                    v = juce::jmax (-150.0f, v - 120.0f * (float) dt);   // nichts kommt: langsam ausblenden
                updateSums (s);
                continue;
            }

            for (int k = 0; k < numBins; ++k)
            {
                auto& v = sm[(size_t) k];
                v += (goal[(size_t) k] - v) * (goal[(size_t) k] > v ? up : down);   // schnell hoch, langsam runter
            }
            updateSums (s);
        }
    }

    /** Kommt gerade etwas an (Ausgang über -110 dBFS)? */
    bool hasSignal() const
    {
        for (auto v : smoothed[(size_t) output])
            if (v > -110.0f)
                return true;
        return false;
    }

    /** Pegel in dBFS um 'hz' (Breite 'widthHz'): Mittel der Leistung über die Breite mit anteiligen Rand-Bins; wo die
        Breite kleiner als die Bins ist (Tiefen), eine weiche Kurve durch die Bins. Der Übergang ist fließend. */
    float levelDb (Stream s, double hz, double widthHz, double sampleRate) const
    {
        const auto& sm = smoothed[(size_t) s];
        const double binHz = sampleRate / fftSize;
        const double centre = hz / binHz, half = 0.5 * widthHz / binHz;

        const float mix = (float) juce::jlimit (0.0, 1.0, half - 0.75);
        const float curve = mix < 1.0f ? pb::smooth::cubicAt (sm.data(), numBins, (float) centre) : 0.0f;
        if (mix <= 0.0f)
            return curve;

        const double a = sumAt (s, centre - half), b = sumAt (s, centre + half);
        const float mean = (float) (10.0 * std::log10 (juce::jmax (1.0e-15, (b - a) / (2.0 * half))));
        return curve + mix * (mean - curve);
    }

private:
    /** Präfixsummen der Leistung, damit das Mittel über jede Breite ein Handgriff ist. */
    void updateSums (int s)
    {
        auto& p = sums[(size_t) s];
        for (int k = 0; k < numBins; ++k)
            p[(size_t) k + 1] = p[(size_t) k] + std::pow (10.0, 0.1 * (double) smoothed[(size_t) s][(size_t) k]);
    }

    /** Leistung bis zur gebrochenen Bin-Position (Bin k reicht von k - 0,5 bis k + 0,5). */
    double sumAt (int s, double bin) const
    {
        const auto& p = sums[(size_t) s];
        const double x = juce::jlimit (0.0, (double) numBins, bin + 0.5);
        const int k = juce::jmin (numBins - 1, (int) x);
        return p[(size_t) k] + (x - k) * (p[(size_t) k + 1] - p[(size_t) k]);
    }

    std::array<juce::AbstractFifo, 2> fifo { juce::AbstractFifo (1 << 15), juce::AbstractFifo (1 << 15) };
    std::array<std::array<float, 1 << 15>, 2> queue {};

    juce::dsp::FFT fft { fftOrder };
    std::array<std::vector<float>, 2> ring, smoothed, target;
    std::array<std::vector<double>, 2> sums;
    std::array<double, 2> idle { 1.0, 1.0 };
    std::array<int, 2> ringPos { 0, 0 };
    std::vector<float> window, fftData;
    float normalise = 1.0f;
};
