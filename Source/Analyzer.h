#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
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
    /** Neue Samples abholen und Spektren aktualisieren (ca. 30x pro Sekunde aufrufen). */
    void update()
    {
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
            if (size1 + size2 == 0)
            {
                for (auto& v : sm)
                    v = juce::jmax (-150.0f, v - 4.0f);   // nichts kommt: langsam ausblenden
                continue;
            }

            for (int i = 0; i < fftSize; ++i)
                fftData[(size_t) i] = r[(size_t) ((ringPos[(size_t) s] + i) % fftSize)] * window[(size_t) i];
            std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

            for (int k = 0; k < numBins; ++k)
            {
                const float db = juce::Decibels::gainToDecibels (fftData[(size_t) k] * normalise, -150.0f);
                auto& v = sm[(size_t) k];
                v = db > v ? v + (db - v) * 0.7f : v + (db - v) * 0.18f;   // schnell hoch, langsam runter
            }
        }
    }

    /** Pegel in dBFS um 'hz' (Breite 'widthHz': darüber gemittelt, darunter interpoliert). */
    float levelDb (Stream s, double hz, double widthHz, double sampleRate) const
    {
        const auto& sm = smoothed[(size_t) s];
        const double binHz = sampleRate / fftSize;
        const double centre = hz / binHz, half = 0.5 * widthHz / binHz;

        if (half < 1.0)
        {
            const int k = juce::jlimit (0, numBins - 2, (int) centre);
            const float t = (float) juce::jlimit (0.0, 1.0, centre - k);
            return sm[(size_t) k] + t * (sm[(size_t) k + 1] - sm[(size_t) k]);
        }

        const int k0 = juce::jlimit (0, numBins - 1, (int) std::floor (centre - half));
        const int k1 = juce::jlimit (0, numBins - 1, (int) std::ceil (centre + half));
        double power = 0.0;   // Mittel der Leistung über die Breite (ruhiger als das Maximum)
        for (int k = k0; k <= k1; ++k)
            power += std::pow (10.0, sm[(size_t) k] / 10.0);
        return (float) (10.0 * std::log10 (juce::jmax (1.0e-15, power / (k1 - k0 + 1))));
    }

private:
    std::array<juce::AbstractFifo, 2> fifo { juce::AbstractFifo (1 << 15), juce::AbstractFifo (1 << 15) };
    std::array<std::array<float, 1 << 15>, 2> queue {};

    juce::dsp::FFT fft { fftOrder };
    std::array<std::vector<float>, 2> ring, smoothed;
    std::array<int, 2> ringPos { 0, 0 };
    std::vector<float> window, fftData;
    float normalise = 1.0f;
};
