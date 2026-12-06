// FH Split - Prüfung mit ECHTEN Plugins (nicht im CI: braucht installierte Plugins auf diesem PC).
//
//   PbSplitHostCheck.exe ["Pfad\zum\VST2.dll"]
//
// Lädt installierte FH-Plugins (VST3) und optional ein VST2 in den echten Processor, verarbeitet Audio,
// prüft Latenzausgleich mit einem Plugin mit Latenz, Speichern/Laden des ganzen Aufbaus, fehlende Plugins
// und dass FH Split sich nicht selbst lädt.
#include "SplitProcessor.h"
#include "PbTest.h"

using namespace juce;

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
    const File pbFolder (File (SystemStats::getEnvironmentVariable ("CommonProgramFiles", "C:\\Program Files\\Common Files"))
                             .getChildFile ("VST3").getChildFile ("Faderhaus"));

    std::unique_ptr<SplitProcessor> makeProcessor()
    {
        std::unique_ptr<SplitProcessor> p (dynamic_cast<SplitProcessor*> (createPluginFilter()));
        p->setPlayConfigDetails (2, 2, 48000.0, 512);
        p->prepareToPlay (48000.0, 512);
        return p;
    }

    bool runAudio (SplitProcessor& p, int seconds = 1)
    {
        MidiBuffer midi;
        auto x = pbtest::noise (1.0, 48000.0, 0.3f);
        bool ok = true;
        for (int s = 0; s < seconds; ++s)
            for (int start = 0; start + 512 <= x.getNumSamples(); start += 512)
            {
                AudioBuffer<float> block (2, 512);
                block.copyFrom (0, 0, x, 0, start, 512);
                block.copyFrom (1, 0, x, 1, start, 512);
                p.processBlock (block, midi);
                ok = ok && pbtest::allFinite (block);
            }
        return ok;
    }

    StringArray names (SplitProcessor& p)
    {
        StringArray n;
        for (int b = 0; b < split::maxBands; ++b)
            for (auto& s : p.engine.chain (b))
                n.add (String (b) + ":" + s->getName() + (s->isMissing() ? "(fehlt)" : ""));
        return n;
    }
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    pbtest::Report r ("FH Split - echte Plugins");

    auto proc = makeProcessor();
    String err;

    const auto load = [&] (int band, const File& f)
    {
        err.clear();
        const bool ok = proc->loadPlugin (band, f, -1, err);
        r.check (ok, "laden: " + f.getFileName() + (ok ? String() : " - " + err));
        return ok;
    };

    load (0, pbFolder.getChildFile ("FH Gain.vst3"));
    load (1, pbFolder.getChildFile ("FH Chorus.vst3"));
    const bool pitch = load (2, pbFolder.getChildFile ("FH Pitch Shifter.vst3"));
    proc->engine.poll();

    if (pitch)
    {
        const int pluginLatency = proc->engine.chain (2).back()->plugin->getLatencySamples();
        const int total = proc->engine.totalLatency (proc->splitSettings());
        r.check (pluginLatency > 0 && total == pluginLatency,
                 "Latenz eines echten Plugins übernommen: FH Pitch Shifter " + String (pluginLatency) + " Samples, gesamt " + String (total));
    }
    r.check (runAudio (*proc), "Audio durch 3 Ketten mit echten Plugins: keine ungültigen Werte");

    // VST2 (optional)
    if (argc > 1)
    {
        const File vst2 (String::fromUTF8 (argv[1]));
        if (load (1, vst2))
            r.check (runAudio (*proc), "Audio mit VST2 " + vst2.getFileNameWithoutExtension() + ": keine ungültigen Werte");
    }

    // Selbst laden geht nicht
    {
        const File self (File::getSpecialLocation (File::currentExecutableFile).getParentDirectory().getParentDirectory()
                             .getChildFile ("PbSplit_artefacts").getChildFile ("Release").getChildFile ("VST3").getChildFile ("FH Split.vst3"));
        String e;
        const bool loaded = proc->loadPlugin (0, self, -1, e);
        r.check (! loaded && e.isNotEmpty(), "FH Split lädt sich nicht selbst (" + e + ")");
    }

    // Speichern/Laden des ganzen Aufbaus
    proc->params.getParameter ("bands")->setValueNotifyingHost (proc->params.getParameter ("bands")->convertTo0to1 (2.0f));
    proc->params.getParameter ("b2gain")->setValueNotifyingHost (proc->params.getParameter ("b2gain")->convertTo0to1 (-4.5f));
    MemoryBlock state;
    proc->getStateInformation (state);
    const auto before = names (*proc);

    auto restored = makeProcessor();
    restored->setStateInformation (state.getData(), (int) state.getSize());
    restored->engine.poll();
    r.check (names (*restored) == before, "Laden: gleiche Ketten (" + before.joinIntoString (", ") + ")");
    r.check (std::abs (restored->currentSettings().bands[1].gainDb + 4.5f) < 0.01f && restored->activeBands() == 4,
             "Laden: Band-Regler und Bänderzahl zurück");
    r.check (restored->engine.totalLatency (restored->splitSettings()) == proc->engine.totalLatency (proc->splitSettings()),
             "Laden: gleiche Latenz");
    r.check (runAudio (*restored), "geladener Aufbau spielt");

    // Fehlendes Plugin: Pfad im Zustand verbiegen
    {
        auto xml = AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        bool bent = false;
        for (auto* band : xml->getChildByName ("SPLITCHAINS")->getChildWithTagNameIterator ("BAND"))
            for (auto* slot : band->getChildWithTagNameIterator ("SLOT"))
                if (auto* d = slot->getChildByName ("PLUGIN"); d != nullptr && ! bent)
                {
                    d->setAttribute ("file", "C:\\gibt\\es\\nicht\\Weg.vst3");
                    d->setAttribute ("name", "Weg");
                    bent = true;
                }
        MemoryBlock broken;
        AudioProcessor::copyXmlToBinary (*xml, broken);
        auto p3 = makeProcessor();
        p3->setStateInformation (broken.getData(), (int) broken.getSize());
        const auto n = names (*p3);
        r.check (n.contains ("0:Weg(fehlt)") && n.size() == before.size(), "fehlendes Plugin -> Platzhalter, Rest geladen (" + n.joinIntoString (", ") + ")");
        r.check (runAudio (*p3), "mit Platzhalter: Audio läuft");
        MemoryBlock again;
        p3->getStateInformation (again);
        r.check (again.toString().contains ("Weg") || AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize())->toString().contains ("Weg"),
                 "Platzhalter wird mitgespeichert");
    }

    // Plugin-Fenster öffnen und schließen
    {
        const int id = proc->engine.chain (1).front()->id;
        proc->openWindow (id);
        const bool open = proc->isWindowOpen (id);
        proc->removePlugin (id);
        r.check (open && ! proc->isWindowOpen (id), "Fenster öffnen, Plugin entfernen schließt das Fenster");
        proc->engine.poll();
    }

    proc->releaseResources();
    restored.reset();
    proc.reset();
    return r.finish();
}
