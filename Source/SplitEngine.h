#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "SplitDsp.h"
#include "Analyzer.h"
#include <memory>

/** Herz von FH Split: Aufteilung, je Band eine Kette gehosteter Plugins, Band-Regler, Latenzausgleich,
    Speichern/Laden. Ohne Editor und ohne Plugin-Formate (die liefert der Processor als Fabrik), damit der Test
    die Engine mit eigenen Test-Prozessoren messen kann.

    Threads:
      - Message-Thread: Plugins anlegen/entfernen/verschieben, Bypass, Laden/Speichern, poll().
        Jede Änderung baut einen unveränderlichen "Snapshot" der Ketten und übergibt ihn sperrfrei (atomarer Zeiger).
      - Audio-Thread: process() übernimmt den neuesten Snapshot am Blockanfang und quittiert ihn. Alte Snapshots
        (und damit entfernte Plugins) gibt erst der Message-Thread frei, wenn der Audio-Thread sie sicher nicht mehr
        benutzt. Der Audio-Thread alloziert und sperrt nichts. */
namespace split
{
    constexpr int maxChainLatency = 60000;     // Samples je Kette (Verzögerungsleitungen 2^16)
    constexpr int maxPluginChannels = 8;

    struct BandSettings
    {
        bool solo = false, mute = false, bypass = false, delta = false;
        float gainDb = 0.0f, pan = 0.0f /* -1..1 */, width = 1.0f /* 0..2 */, mix = 1.0f /* 0..1 */;
    };

    struct EngineSettings
    {
        Splitter::Settings split;
        std::array<BandSettings, maxBands> bands;
    };

    /** Ein Platz in einer Kette: ein geladenes Plugin - oder ein Platzhalter, wenn es beim Laden fehlte. */
    class Slot
    {
    public:
        explicit Slot (int slotId) : id (slotId) {}

        const int id;
        std::unique_ptr<juce::AudioPluginInstance> plugin;   // nullptr = fehlt (Platzhalter)
        juce::PluginDescription description;
        juce::MemoryBlock missingState;                      // Platzhalter: gespeicherter Zustand, unverändert weitergegeben
        juce::String problem;                                // Platzhalter: warum es fehlt
        std::atomic<bool> bypassed { false };
        int latency = 0;                                     // zuletzt gesehene Plugin-Latenz (Message-Thread)

        bool isMissing() const { return plugin == nullptr; }
        juce::String getName() const { return description.name.isNotEmpty() ? description.name : juce::String ("Plugin"); }
    };

    class Engine : public juce::ChangeBroadcaster
    {
    public:
        /** Erzeugt ein Plugin aus seiner Beschreibung (Message-Thread). Fehler -> nullptr und 'error' füllen. */
        using Factory = std::function<std::unique_ptr<juce::AudioPluginInstance> (const juce::PluginDescription&,
                                                                                  double sampleRate, int blockSize,
                                                                                  juce::String& error)>;
        Engine();
        ~Engine() override;

        //--- Audio -----------------------------------------------------------------------
        /** Audio steht still (Host-Vertrag). Bereitet auch alle geladenen Plugins neu vor. */
        void prepare (double sampleRate, int maxBlockSize);
        void reset();
        /** 1 oder 2 Kanäle, an Ort und Stelle. */
        void process (juce::AudioBuffer<float>&, const EngineSettings&);

        //--- Ketten (Message-Thread) -----------------------------------------------------
        /** Übernimmt das Plugin (Stereo-Layout, vorbereitet) in Band 'band' an Position 'index' (-1 = hinten).
            nullptr + 'error', wenn es nicht passt (z.B. kein Stereo, Instrument). */
        std::shared_ptr<Slot> addPlugin (int band, std::unique_ptr<juce::AudioPluginInstance>, int index, juce::String& error);
        void removeSlot (int slotId);
        void moveSlot (int slotId, int band, int index);
        void setBypassed (int slotId, bool);
        void clearAll();

        std::vector<std::shared_ptr<Slot>> chain (int band) const;
        std::shared_ptr<Slot> findSlot (int slotId) const;
        int bandOf (int slotId) const;
        int chainLatency (int band) const;

        //--- Zustand (Message-Thread) ------------------------------------------------------
        std::unique_ptr<juce::XmlElement> saveState() const;
        void restoreState (const juce::XmlElement&, const Factory&);

        //--- Wartung -----------------------------------------------------------------------
        /** Regelmäßig im Message-Thread aufrufen: Plugin-Latenzen prüfen, alte Snapshots freigeben.
            true, wenn sich eine Latenz geändert hat. */
        bool poll();

        /** Gesamtlatenz für diese Einstellungen (Aufteilung + längste aktive Kette), Message-Thread. */
        int totalLatency (const Splitter::Settings&) const;
        double tailSeconds() const { return tail.load(); }

        /** Wird vor dem Entfernen eines Plugins aufgerufen (z.B. um sein Fenster zu schließen). */
        std::function<void (int slotId)> onSlotRemoved;

        //--- Anzeige -------------------------------------------------------------------------
        Analyzer analyzer;
        struct Meter { std::atomic<float> pre { 0.0f }, post { 0.0f }; };
        std::array<Meter, maxBands> meters;
        double getSampleRate() const { return sampleRate.load(); }

        /** Hilfen für Fabriken/Tests: Plugin auf Stereo stellen und vorbereiten. */
        static bool prepareInstance (juce::AudioPluginInstance&, double sampleRate, int blockSize, juce::String& error);

    private:
        struct Snapshot;
        struct DelayLine
        {
            void prepare();
            void reset();
            /** Schreibt in und liest 'delay' Samples alt zurück (2 Kanäle, an Ort und Stelle). */
            void process (float* const* io, int n, int delay);
            std::array<std::vector<float>, 2> buf;
            int pos = 0;
            static constexpr int size = 1 << 16, mask = size - 1;
        };
        struct BandState
        {
            DelayLine dry, comp;
            juce::SmoothedValue<float> gain, panL, panR, width, mix, gate, delta, bypass;
        };

        void publish();                       // Message-Thread: neuen Snapshot bauen und übergeben
        void collectGarbage();
        std::shared_ptr<Slot> takeSlot (int slotId);   // aus dem Modell lösen (ohne publish)
        void releaseSlotInstance (const std::shared_ptr<Slot>&);

        // Modell (Message-Thread; prepare() kann aus einem anderen Thread kommen -> modelLock)
        mutable juce::CriticalSection modelLock;
        std::array<std::vector<std::shared_ptr<Slot>>, maxBands> model;
        int nextSlotId = 1;

        // Snapshots
        std::vector<std::unique_ptr<Snapshot>> published;   // Message-Thread besitzt alle
        std::atomic<Snapshot*> pending { nullptr };
        std::atomic<juce::uint64> acknowledged { 0 };
        juce::uint64 nextSeq = 1;
        Snapshot* current = nullptr;                        // nur Audio-Thread

        // Audio
        std::atomic<double> sampleRate { 44100.0 };
        int blockSize = 512;
        Splitter splitter;
        std::array<juce::AudioBuffer<float>, maxBands> bandIn;
        juce::AudioBuffer<float> work, dryBuf, out, stereoIn;
        juce::MidiBuffer midi;
        std::array<BandState, maxBands> bandState;
        std::atomic<double> tail { 0.0 };
        std::atomic<bool> snapSmoothers { true };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Engine)
    };
}
