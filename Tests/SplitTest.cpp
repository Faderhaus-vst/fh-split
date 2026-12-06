// Messprogramm für FH Split - läuft im Release-CI, Release nur wenn alles grün ist.
//
// Misst die Engine direkt (Aufteilung, Ketten, Latenzausgleich, Zustand) mit einem eigenen Test-Prozessor
// statt echter VST-Plugins. Das Hosten echter VST3/VST2-Dateien prüft dieses Programm nicht.
#include "SplitEngine.h"
#include "PbTest.h"
#include <thread>

using namespace juce;
using split::Engine;
using split::EngineSettings;
using split::Mode;

//==============================================================================
/** Test-Plugin: verzögert um 'delay' Samples und verstärkt mit dem Parameter "Gain" (0..1).
    Meldet die Verzögerung als Latenz. Optional liefert es NaN (für den Robustheits-Test). */
class TestFx : public AudioPluginInstance
{
public:
    TestFx (int delaySamples, float gain, bool produceNaN = false)
        : AudioPluginInstance (BusesProperties().withInput ("In", AudioChannelSet::stereo()).withOutput ("Out", AudioChannelSet::stereo())),
          delay (delaySamples), nan (produceNaN)
    {
        auto p = std::make_unique<GainParam>();
        p->value = gain;
        gainParam = p.get();
        addHostedParameter (std::move (p));
        setLatencySamples (delay);
    }

    struct GainParam : public HostedParameter
    {
        float value = 1.0f;
        float get() const { return value; }
        GainParam& operator= (float v) { value = v; return *this; }
        float getValue() const override { return value; }
        void setValue (float v) override { value = v; }
        float getDefaultValue() const override { return 1.0f; }
        String getName (int) const override { return "Gain"; }
        String getLabel() const override { return {}; }
        float getValueForText (const String& t) const override { return t.getFloatValue(); }
        String getParameterID() const override { return "gain"; }
    };

    static constexpr const char* identifier = "test:fx";

    void fillInPluginDescription (PluginDescription& d) const override
    {
        d.name = "Test FX";
        d.descriptiveName = d.name;
        d.pluginFormatName = "Test";
        d.manufacturerName = "FH Test";
        d.fileOrIdentifier = identifier;
        d.uniqueId = d.deprecatedUid = 1234;
        d.numInputChannels = d.numOutputChannels = 2;
    }

    const String getName() const override { return "Test FX"; }
    void prepareToPlay (double, int) override
    {
        for (auto& r : ring) r.assign (1 << 17, 0.0f);
        pos = 0;
    }
    void releaseResources() override {}
    void reset() override
    {
        for (auto& r : ring) std::fill (r.begin(), r.end(), 0.0f);
    }
    void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
    {
        const float g = gainParam->get();
        const int mask = (1 << 17) - 1;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& r = ring[(size_t) ch];
                r[(size_t) ((pos + i) & mask)] = b.getSample (ch, i);
                b.setSample (ch, i, nan ? std::numeric_limits<float>::quiet_NaN() : g * r[(size_t) ((pos + i - delay) & mask)]);
            }
        }
        pos = (pos + b.getNumSamples()) & mask;
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}
    void getStateInformation (MemoryBlock& m) override
    {
        MemoryOutputStream s (m, false);
        s.writeInt (delay);
        s.writeFloat (gainParam->get());
    }
    void setStateInformation (const void* data, int size) override
    {
        MemoryInputStream s (data, (size_t) size, false);
        delay = s.readInt();
        *gainParam = s.readFloat();
        setLatencySamples (delay);
    }

    GainParam* gainParam = nullptr;

private:
    int delay = 0;
    bool nan = false;
    std::array<std::vector<float>, 2> ring;
    int pos = 0;
};

//==============================================================================
namespace
{
    constexpr double sr = 48000.0;
    constexpr int block = 512;

    /** Wie ein Host: in Blöcken verarbeiten. */
    void run (Engine& e, pbtest::Buffer& b, const EngineSettings& s)
    {
        for (int start = 0; start < b.getNumSamples(); start += block)
        {
            const int n = jmin (block, b.getNumSamples() - start);
            AudioBuffer<float> view (b.getArrayOfWritePointers(), b.getNumChannels(), start, n);
            e.process (view, s);
        }
    }

    pbtest::Buffer impulseResponse (Engine& e, const EngineSettings& s, int length = 1 << 16)
    {
        e.reset();
        auto b = pbtest::impulse (length, 0);
        run (e, b, s);
        return b;
    }

    /** Größte Abweichung des Betragsgangs von 0 dB zwischen 20 Hz und 20 kHz (FFT der Impulsantwort). */
    float flatnessDb (const pbtest::Buffer& ir, double rate = sr, int channel = 0)
    {
        constexpr int order = 16, n = 1 << order;
        dsp::FFT fft (order);
        std::vector<float> data ((size_t) n * 2, 0.0f);
        for (int i = 0; i < jmin (n, ir.getNumSamples()); ++i)
            data[(size_t) i] = ir.getSample (channel, i);
        fft.performFrequencyOnlyForwardTransform (data.data());
        float worst = 0.0f;
        for (int k = 1; k < n / 2; ++k)
        {
            const double hz = k * rate / n;
            if (hz < 20.0 || hz > 20000.0)
                continue;
            worst = jmax (worst, std::abs (pbtest::toDb (data[(size_t) k])));
        }
        return worst;
    }

    /** Pegel (dB) eines Sinus nach der Engine, gemessen im eingeschwungenen Teil. */
    float sineGainDb (Engine& e, const EngineSettings& s, double hz, int channel = 0)
    {
        e.reset();
        auto x = pbtest::sine (hz, 1.0, sr, 0.5f);
        run (e, x, s);
        const int start = x.getNumSamples() / 2;
        const int len = x.getNumSamples() - start;
        return pbtest::toDb (pbtest::magnitudeAt (x, hz, sr, channel, start, len) / 0.5f);
    }

    float maxDiff (const pbtest::Buffer& a, const pbtest::Buffer& b, int offsetB = 0)
    {
        float m = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i + offsetB < a.getNumSamples() && i + offsetB < b.getNumSamples(); ++i)
                m = jmax (m, std::abs (a.getSample (ch, i) - b.getSample (ch, i + offsetB)));
        return m;
    }

    EngineSettings freq (int bands, bool linear = false)
    {
        EngineSettings s;
        s.split.mode = Mode::frequency;
        s.split.numBands = bands;
        s.split.linearPhase = linear;
        s.split.crossover = { 120.0f, 1500.0f, 7000.0f };
        return s;
    }

    std::unique_ptr<AudioPluginInstance> testFactory (const PluginDescription& d, double, int, String& error)
    {
        if (d.fileOrIdentifier == TestFx::identifier)
            return std::make_unique<TestFx> (0, 1.0f);
        error = "nicht installiert";
        return {};
    }
}

//==============================================================================
int main()
{
    ScopedJuceInitialiser_GUI juceInit;   // Message-Thread für Änderungsmeldungen
    pbtest::Report r ("FH Split");

    auto enginePtr = std::make_unique<Engine>();
    auto& e = *enginePtr;
    e.prepare (sr, block);

    //--- Summe ohne Plugins ----------------------------------------------------------------
    for (int bands = 2; bands <= 4; ++bands)
    {
        const auto ir = impulseResponse (e, freq (bands));
        const float dev = flatnessDb (ir);
        r.check (dev < 0.01f, "minimalphasig, " + String (bands) + " Bänder: Summe flach 20 Hz-20 kHz (größte Abweichung "
                                  + pbtest::fmt (dev, 4) + " dB)");
    }
    r.check (e.totalLatency (freq (3).split) == 0, "minimalphasig: Latenz 0");

    for (int bands = 2; bands <= 4; ++bands)
    {
        const auto s = freq (bands, true);
        const auto ir = impulseResponse (e, s);
        const int lat = Splitter::linearLatency;
        float rest = 0.0f;
        for (int i = 0; i < ir.getNumSamples(); ++i)
            if (i != lat)
                rest = jmax (rest, std::abs (ir.getSample (0, i)));
        r.check (pbtest::near (ir.getSample (0, lat), 1.0f, 1.0e-4f) && rest < 1.0e-4f,
                 "linearphasig, " + String (bands) + " Bänder: Summe = Original um " + String (lat) + " Samples verzögert (Rest "
                     + pbtest::fmt (pbtest::toDb (rest), 1) + " dB)");
    }
    r.check (e.totalLatency (freq (3, true).split) == Splitter::linearLatency,
             "linearphasig: gemeldete Latenz " + String (Splitter::linearLatency) + " Samples ("
                 + pbtest::fmt ((float) (Splitter::linearLatency * 1000.0 / sr), 1) + " ms bei 48 kHz)");

    for (auto [mode, name] : { std::pair { Mode::midSide, "Mitte/Seite" }, std::pair { Mode::leftRight, "Links/Rechts" },
                               std::pair { Mode::transient, "Transient/Sustain" } })
    {
        EngineSettings s;
        s.split.mode = mode;
        e.reset();
        auto x = pbtest::noise (1.0, sr, 0.5f, 2, 7);
        // Transienten-Test braucht Einschwingvorgänge: Rauschen in Stößen
        for (int i = 0; i < x.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                x.setSample (ch, i, x.getSample (ch, i) * std::exp (-(float) (i % 6000) / 800.0f));
        auto y = x;
        run (e, y, s);
        const float d = maxDiff (x, y);
        r.check (d < 1.0e-5f, String (name) + ": Summe = Original (größte Abweichung " + pbtest::fmt (pbtest::toDb (d), 1) + " dB)");
    }

    //--- Solo und Mute -------------------------------------------------------------------------
    {
        auto s = freq (3);
        s.bands[0].solo = true;
        const float low = sineGainDb (e, s, 40.0), high = sineGainDb (e, s, 8000.0);
        r.check (low > -0.5f && high < -40.0f, "Solo Tief: 40 Hz " + pbtest::fmt (low, 1) + " dB, 8 kHz " + pbtest::fmt (high, 1) + " dB");

        s = freq (3);
        s.bands[2].solo = true;
        const float low2 = sineGainDb (e, s, 40.0), high2 = sineGainDb (e, s, 12000.0);
        r.check (high2 > -0.5f && low2 < -40.0f, "Solo Hoch: 12 kHz " + pbtest::fmt (high2, 1) + " dB, 40 Hz " + pbtest::fmt (low2, 1) + " dB");

        s = freq (3);
        s.bands[1].mute = true;
        const float mid = sineGainDb (e, s, 420.0), low3 = sineGainDb (e, s, 40.0);
        r.check (mid < -30.0f && low3 > -0.5f, "Mute Mitte: 420 Hz " + pbtest::fmt (mid, 1) + " dB, 40 Hz bleibt " + pbtest::fmt (low3, 1) + " dB");

        s = freq (4, true);
        s.bands[3].solo = true;
        const float lin = sineGainDb (e, s, 40.0), linHigh = sineGainDb (e, s, 14000.0);
        r.check (lin < -60.0f && linHigh > -0.5f, "linearphasig Solo oberstes Band: 40 Hz " + pbtest::fmt (lin, 1) + " dB, 14 kHz "
                                                    + pbtest::fmt (linHigh, 1) + " dB");

        EngineSettings ms;
        ms.split.mode = Mode::midSide;
        ms.bands[0].solo = true;
        auto side = pbtest::sine (500.0, 0.5, sr, 0.5f);
        for (int i = 0; i < side.getNumSamples(); ++i)
            side.setSample (1, i, -side.getSample (0, i));   // reines Seitensignal
        e.reset();
        run (e, side, ms);
        r.check (pbtest::peak (side) < 1.0e-5f, "Mitte/Seite: Solo Mitte löscht reines Seitensignal");

        EngineSettings lr;
        lr.split.mode = Mode::leftRight;
        lr.bands[1].mute = true;
        auto st = pbtest::sine (500.0, 0.5, sr, 0.5f);
        e.reset();
        run (e, st, lr);
        r.check (pbtest::peak (st, 4800, -1, 1) < 1.0e-6f && pbtest::peak (st, 0, -1, 0) > 0.49f, "Links/Rechts: Mute Rechts");

        EngineSettings ts;
        ts.split.mode = Mode::transient;
        ts.bands[0].solo = true;
        auto tone = pbtest::sine (300.0, 1.0, sr, 0.5f);
        e.reset();
        run (e, tone, ts);
        const float onset = pbtest::peak (tone, 0, 480), steady = pbtest::peak (tone, 24000, 24000);
        r.check (onset > 0.1f && steady < 0.005f, "Transient: Einsatz im Transienten-Band (" + pbtest::fmt (pbtest::toDb (onset), 1)
                                                     + " dB), Dauerton nicht (" + pbtest::fmt (pbtest::toDb (steady), 1) + " dB)");
    }

    //--- Band-Regler -----------------------------------------------------------------------------
    {
        auto s = freq (2);
        s.bands[0].gainDb = -6.0f;
        s.bands[1].gainDb = -6.0f;
        const float g = sineGainDb (e, s, 1000.0);
        r.check (pbtest::near (g, -6.0f, 0.05f), "Gain -6 dB in allen Bändern: " + pbtest::fmt (g) + " dB");

        s = freq (2);
        s.bands[0].width = 0.0f;
        s.bands[1].width = 0.0f;
        auto x = pbtest::noise (0.3, sr, 0.5f, 2, 3);
        e.reset();
        run (e, x, s);
        float diff = 0.0f;
        for (int i = 4800; i < x.getNumSamples(); ++i)
            diff = jmax (diff, std::abs (x.getSample (0, i) - x.getSample (1, i)));
        r.check (diff < 1.0e-5f, "Breite 0 %: Mono");

        s = freq (2);
        s.bands[0].pan = -1.0f;
        s.bands[1].pan = -1.0f;
        auto y = pbtest::sine (1000.0, 0.3, sr, 0.5f);
        e.reset();
        run (e, y, s);
        r.check (pbtest::peak (y, 4800, -1, 1) < 1.0e-5f, "Panorama ganz links: rechts still");
    }

    //--- Latenzausgleich mit verzögerndem Test-Plugin -------------------------------------------
    {
        const int delay = 300;
        String err;
        auto slot = e.addPlugin (1, std::make_unique<TestFx> (delay, 1.0f), -1, err);
        r.check (slot != nullptr, "Test-Plugin in Band 2 geladen" + (err.isNotEmpty() ? " (" + err + ")" : String()));
        e.poll();

        const auto s = freq (3);
        r.check (e.totalLatency (s.split) == delay, "Latenz = Kettenlatenz (" + String (e.totalLatency (s.split)) + " Samples)");

        const auto ir = impulseResponse (e, s);
        auto refPtr = std::make_unique<Engine>();
        auto& ref = *refPtr;
        ref.prepare (sr, block);
        const auto irRef = impulseResponse (ref, s);
        const float d = maxDiff (irRef, ir, delay);
        r.check (d < 1.0e-5f, "Alle Bänder gleich verzögert: Antwort = ohne Plugin, um " + String (delay) + " Samples später (Abweichung "
                                  + pbtest::fmt (pbtest::toDb (d), 1) + " dB)");
        r.check (flatnessDb (ir) < 0.01f, "Summe mit Latenzausgleich weiter flach");

        const auto sl = freq (3, true);
        r.check (e.totalLatency (sl.split) == Splitter::linearLatency + delay, "linearphasig + Kette: Latenz addiert sich");
        const auto irl = impulseResponse (e, sl);
        r.check (pbtest::indexOfPeak (irl) == Splitter::linearLatency + delay
                     && pbtest::near (irl.getSample (0, Splitter::linearLatency + delay), 1.0f, 1.0e-4f),
                 "linearphasig + Kette: Impuls genau bei " + String (Splitter::linearLatency + delay));

        // Mix 0 und Band-Bypass: trocken, aber zeitrichtig
        auto sm = freq (3);
        sm.bands[1].mix = 0.0f;
        r.check (maxDiff (irRef, impulseResponse (e, sm), delay) < 1.0e-5f, "Mix 0 %: trockenes Band zeitrichtig");
        sm = freq (3);
        sm.bands[1].bypass = true;
        r.check (maxDiff (irRef, impulseResponse (e, sm), delay) < 1.0e-5f, "Band-Bypass: zeitrichtig");

        // Plugin-Bypass ohne eigenen Bypass-Parameter: Kette fällt weg, Latenz auch
        e.setBypassed (slot->id, true);
        r.check (e.totalLatency (s.split) == 0, "Plugin-Bypass: Latenz fällt weg");
        e.setBypassed (slot->id, false);

        // Plugin ändert seine Latenz -> poll() bemerkt es
        MemoryBlock m;
        { MemoryOutputStream o (m, false); o.writeInt (500); o.writeFloat (1.0f); }
        slot->plugin->setStateInformation (m.getData(), (int) m.getSize());
        r.check (e.poll() && e.totalLatency (s.split) == 500, "Latenzänderung eines Plugins wird übernommen (500)");

        e.removeSlot (slot->id);
        e.poll();
        r.check (e.totalLatency (s.split) == 0 && e.chain (1).empty(), "Plugin entfernt: Latenz wieder 0");
    }

    //--- Delta (Links/Rechts: Band 0 = links) ---------------------------------------------------------
    {
        String err;
        e.addPlugin (0, std::make_unique<TestFx> (0, 0.5f), -1, err);
        EngineSettings s;
        s.split.mode = Mode::leftRight;
        s.bands[0].delta = true;
        auto x = pbtest::sine (1000.0, 0.3, sr, 0.5f);
        e.reset();
        run (e, x, s);
        const float left = pbtest::toDb (pbtest::magnitudeAt (x, 1000.0, sr, 0, 4800, 9600) / 0.5f);
        r.check (pbtest::near (left, -6.02f, 0.05f), "Delta: nur die Veränderung (Plugin -6 dB -> Delta " + pbtest::fmt (left) + " dB)");

        e.clearAll();
    }

    //--- Speichern und Laden ---------------------------------------------------------------------
    {
        String err;
        auto a = e.addPlugin (2, std::make_unique<TestFx> (37, 0.5f), -1, err);
        auto b = e.addPlugin (2, std::make_unique<TestFx> (0, 0.8f), -1, err);
        e.setBypassed (b->id, true);
        e.poll();

        const auto s = freq (3);
        const auto before = impulseResponse (e, s);
        auto xml = e.saveState();

        // Projekte bis 0.1 enthalten Makro-Zuweisungen: dürfen nicht stören
        auto* oldMacro = xml->createNewChildElement ("MACRO");
        oldMacro->setAttribute ("macro", 1);
        oldMacro->setAttribute ("slot", a->id);
        oldMacro->setAttribute ("param", 0);
        oldMacro->setAttribute ("name", "Gain");

        // ein fehlendes Plugin von Hand dazulegen
        auto* band0 = xml->getChildByAttribute ("index", "0");
        auto* missing = band0->createNewChildElement ("SLOT");
        missing->setAttribute ("id", 99);
        PluginDescription gone;
        gone.name = "Fehlt Reverb";
        gone.pluginFormatName = "VST3";
        gone.fileOrIdentifier = "C:\\gibt\\es\\nicht.vst3";
        missing->addChildElement (gone.createXml().release());
        MemoryBlock data ("geheime Daten", 13);
        missing->createNewChildElement ("STATE")->addTextElement (data.toBase64Encoding());

        auto loadedPtr = std::make_unique<Engine>();
        auto& loaded = *loadedPtr;
        loaded.prepare (sr, block);
        loaded.restoreState (*xml, testFactory);
        loaded.poll();
        // TestFx aus der Fabrik startet mit Verzögerung 0 / Gain 1 - der Zustand muss 37 / 0,5 zurückbringen
        const auto after = impulseResponse (loaded, s);
        r.check (loaded.chain (2).size() == 2 && loaded.chain (2)[1]->bypassed.load(), "Laden: Kette, Reihenfolge und Bypass zurück");
        r.check (loaded.totalLatency (s.split) == 37, "Laden: Plugin-Zustand zurück (Latenz 37)");
        r.check (maxDiff (before, after) < 1.0e-6f, "Laden: gleiche Antwort wie vorher");
        r.check (loaded.saveState()->getChildByName ("MACRO") == nullptr, "alte Makro-Zuweisung im Projekt: übergangen, kein Absturz");

        const auto ph = loaded.chain (0);
        r.check (ph.size() == 1 && ph[0]->isMissing() && ph[0]->getName() == "Fehlt Reverb" && ph[0]->problem.isNotEmpty(),
                 "fehlendes Plugin: Platzhalter mit Namen, kein Absturz");
        auto again = loaded.saveState();
        auto* slotXml = again->getChildByAttribute ("index", "0")->getChildByName ("SLOT");
        MemoryBlock back;
        back.fromBase64Encoding (slotXml->getChildByName ("STATE")->getAllSubText().trim());
        r.check (back == data && slotXml->getChildByName ("PLUGIN") != nullptr, "fehlendes Plugin: Daten bleiben beim erneuten Speichern erhalten");

        const auto withPlaceholder = impulseResponse (loaded, s);
        r.check (pbtest::allFinite (withPlaceholder) && pbtest::peak (withPlaceholder) > 0.1f,
                 "Platzhalter lässt das Band durch (Spitze " + pbtest::fmt (pbtest::peak (withPlaceholder), 3) + ")");
        e.clearAll();
    }

    //--- Austausch während Audio läuft (sperrfrei, kein Absturz) --------------------------------
    {
        std::atomic<bool> stop { false }, bad { false };
        std::atomic<int> blocks { 0 };
        std::thread audio ([&]
        {
            auto s = freq (4);
            auto buf = pbtest::noise ((double) block / sr, sr, 0.5f, 2, 5);
            while (! stop.load())
            {
                auto b = buf;
                e.process (b, s);
                if (! pbtest::allFinite (b))
                    bad = true;
                ++blocks;
            }
        });

        Random rng (42);
        std::vector<int> ids;
        for (int i = 0; i < 400; ++i)
        {
            const int action = rng.nextInt (3);
            if (action == 0 || ids.empty())
            {
                String err;
                if (auto sl = e.addPlugin (rng.nextInt (4), std::make_unique<TestFx> (rng.nextInt (200), 0.9f), -1, err))
                    ids.push_back (sl->id);
            }
            else if (action == 1)
            {
                const int k = rng.nextInt ((int) ids.size());
                e.removeSlot (ids[(size_t) k]);
                ids.erase (ids.begin() + k);
            }
            else
            {
                e.moveSlot (ids[(size_t) rng.nextInt ((int) ids.size())], rng.nextInt (4), 0);
            }
            e.poll();
            Thread::sleep (1);
        }
        stop = true;
        audio.join();
        e.clearAll();
        e.poll();
        r.check (! bad.load() && blocks.load() > 100, "400 Ketten-Änderungen während Audio läuft: kein Absturz, keine ungültigen Werte ("
                                                      + String (blocks.load()) + " Blöcke)");
    }

    //--- Robustheit ---------------------------------------------------------------------------------
    {
        for (bool linear : { false, true })
        {
            auto s = freq (4, linear);
            auto x = pbtest::silence (1.0, sr);
            e.reset();
            run (e, x, s);
            r.check (pbtest::peak (x) == 0.0f, String ("Stille bleibt still (") + (linear ? "linear" : "minimal") + "phasig)");
        }
        for (auto mode : { Mode::midSide, Mode::leftRight, Mode::transient })
        {
            EngineSettings s;
            s.split.mode = mode;
            auto x = pbtest::silence (0.5, sr);
            e.reset();
            run (e, x, s);
            r.check (pbtest::peak (x) == 0.0f, "Stille bleibt still (Modus " + String ((int) mode) + ")");
        }

        auto s = freq (4);
        auto n = pbtest::noise (1.0, sr, 1.0f);
        run (e, n, s);
        r.check (pbtest::allFinite (n), "lautes Rauschen: keine ungültigen Werte");

        String err;
        e.addPlugin (0, std::make_unique<TestFx> (0, 1.0f, true), -1, err);
        auto n2 = pbtest::noise (0.5, sr, 0.5f);
        run (e, n2, s);
        r.check (pbtest::allFinite (n2), "Plugin liefert NaN: Ausgang bleibt gültig");
        e.clearAll();

        // Mono-Bus
        AudioBuffer<float> mono (1, 4800);
        for (int i = 0; i < mono.getNumSamples(); ++i)
            mono.setSample (0, i, 0.5f * (float) std::sin (MathConstants<double>::twoPi * 1000.0 * i / sr));
        auto ref = mono;
        e.reset();
        auto ms = EngineSettings();
        ms.split.mode = Mode::midSide;
        for (int start = 0; start < mono.getNumSamples(); start += block)
        {
            AudioBuffer<float> view (mono.getArrayOfWritePointers(), 1, start, jmin (block, mono.getNumSamples() - start));
            e.process (view, ms);
        }
        float d = 0.0f;
        for (int i = 0; i < mono.getNumSamples(); ++i)
            d = jmax (d, std::abs (mono.getSample (0, i) - ref.getSample (0, i)));
        r.check (d < 1.0e-6f, "Mono-Bus: Summe = Original");

        // andere Abtastraten
        for (double rate : { 44100.0, 96000.0 })
        {
            auto e2Ptr = std::make_unique<Engine>();
            auto& e2 = *e2Ptr;
            e2.prepare (rate, 256);
            auto ir = pbtest::impulse (1 << 16, 0);
            auto st = freq (4);
            for (int start = 0; start < ir.getNumSamples(); start += 256)
            {
                AudioBuffer<float> view (ir.getArrayOfWritePointers(), 2, start, 256);
                e2.process (view, st);
            }
            const float worst = flatnessDb (ir, rate);
            r.check (worst < 0.01f, "Summe flach bei " + String (rate / 1000.0, 1) + " kHz (" + pbtest::fmt (worst, 4) + " dB)");
        }
    }

    return r.finish();
}
