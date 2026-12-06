#include "SplitProcessor.h"
#include "RackEditor.h"

using namespace juce;
using namespace split;

//==============================================================================
/** Fenster eines gehosteten Plugins (Editor des Plugins oder generische Regler). */
class PluginWindow : public DocumentWindow
{
public:
    PluginWindow (AudioPluginInstance& plugin, const String& title, std::function<void()> onCloseRequested)
        : DocumentWindow (title, ds::palette().backgroundBase, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          onClose (std::move (onCloseRequested))
    {
        setUsingNativeTitleBar (true);

        AudioProcessorEditor* editor = plugin.hasEditor() ? plugin.createEditorAndMakeActive() : nullptr;
        if (editor == nullptr)
            editor = new GenericAudioProcessorEditor (plugin);

        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        setAlwaysOnTop (true);   // sonst verschwindet es hinter dem Host-Fenster
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        ds::updateTitleBar (*this);
    }

    ~PluginWindow() override { clearContentComponent(); }   // Editor vor dem Plugin löschen

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();
    }

private:
    std::function<void()> onClose;
};

//==============================================================================
namespace
{
    /** Parameter mit Nummer im Namen: Schlüssel mit Platzhalter, z.B. "Band {0} Solo". */
    template <typename Base>
    struct Numbered : Base
    {
        template <typename... Args>
        explicit Numbered (int n, Args&&... args) : Base (std::forward<Args> (args)...), number (n) {}
        String getName (int maximumStringLength) const override { return pb::tr (this->name, number).substring (0, maximumStringLength); }
        String getLabel() const override { return pb::tr (this->label); }
        int number;
    };

    using Text = std::function<String (float, int)>;

    AudioParameterFloatAttributes floatAttributes (const String& unit, Text toText)
    {
        return AudioParameterFloatAttributes().withAutomatable (false).withLabel (unit).withStringFromValueFunction (std::move (toText));
    }

    std::unique_ptr<AudioParameterFloat> fixedFloat (const String& id, const String& key, NormalisableRange<float> range, float def,
                                                     Text toText, const String& unit = {})
    {
        return std::make_unique<pb::Translated<AudioParameterFloat>> (ParameterID { id, 1 }, key, range, def, floatAttributes (unit, std::move (toText)));
    }

    std::unique_ptr<AudioParameterFloat> numberedFloat (int n, const String& id, const String& key, NormalisableRange<float> range, float def,
                                                        Text toText, const String& unit = {})
    {
        return std::make_unique<Numbered<AudioParameterFloat>> (n, ParameterID { id, 1 }, key, range, def, floatAttributes (unit, std::move (toText)));
    }

    AudioParameterBoolAttributes boolAttributes()
    {
        return AudioParameterBoolAttributes()
            .withAutomatable (false)
            .withStringFromValueFunction ([] (bool v, int) { return pb::tr (v ? "kit.on" : "kit.off"); });
    }

    std::unique_ptr<AudioParameterBool> numberedBool (int n, const String& id, const String& key)
    {
        return std::make_unique<Numbered<AudioParameterBool>> (n, ParameterID { id, 1 }, key, false, boolAttributes());
    }

    /** Auswahl, nicht automatisierbar; Einträge sind Schlüssel (Host bekommt den Text in der aktuellen Sprache). */
    std::unique_ptr<AudioParameterChoice> fixedChoice (const String& id, const String& key, const StringArray& choices, int def)
    {
        return std::make_unique<pb::Translated<AudioParameterChoice>> (
            ParameterID { id, 1 }, key, choices, def,
            AudioParameterChoiceAttributes()
                .withAutomatable (false)
                .withStringFromValueFunction ([choices] (int index, int maximumLength)
                {
                    const auto text = pb::tr (choices[index]);
                    return maximumLength > 0 ? text.substring (0, maximumLength) : text;
                }));
    }

    String hzText (float v, int)
    {
        return v >= 1000.0f ? String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz" : String (roundToInt (v)) + " Hz";
    }

    String percentText (float v, int) { return String (roundToInt (v)) + " %"; }
}

pb::Layout SplitProcessor::createLayout()
{
    // Parameter-IDs, Reihenfolge, Bereiche und Auswahl-Reihenfolge nie ändern (alte Projekte)
    pb::Layout layout;

    layout.add (fixedChoice ("mode", "param.mode", modeKeys(), 0));
    layout.add (fixedChoice ("bands", "param.bands", { "2", "3", "4" }, 1));
    layout.add (fixedChoice ("phase", "param.phase", { "choice.phase.min", "choice.phase.lin" }, 0));

    NormalisableRange<float> hz (minHz, maxHz);
    hz.setSkewForCentre (std::sqrt (minHz * maxHz));
    const float defaults[] = { 150.0f, 2500.0f, 8000.0f };
    for (int k = 0; k < maxCuts; ++k)
        layout.add (numberedFloat (k + 1, "x" + String (k + 1), "param.crossover", hz, defaults[k], hzText, "Hz"));

    layout.add (fixedFloat ("sens", "param.sens", { 0.0f, 1.0f }, 0.5f,
                            [] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; }, "%"));

    for (int b = 0; b < maxBands; ++b)
    {
        const int n = b + 1;
        layout.add (numberedBool (n, bandId (b, "solo"), "param.band.solo"));
        layout.add (numberedBool (n, bandId (b, "mute"), "param.band.mute"));
        layout.add (numberedBool (n, bandId (b, "bypass"), "param.band.bypass"));
        layout.add (numberedBool (n, bandId (b, "delta"), "param.band.delta"));
        layout.add (numberedFloat (n, bandId (b, "gain"), "param.band.gain", { -24.0f, 24.0f }, 0.0f,
                                   [] (float v, int) { return (v > 0.05f ? "+" : "") + String (v, 1) + " dB"; }, "dB"));
        layout.add (numberedFloat (n, bandId (b, "pan"), "param.band.pan", { -100.0f, 100.0f }, 0.0f,
                                   [] (float v, int) { return pb::panText (v); }));   // wie pb::panParam: L 40 / C / R 40
        layout.add (numberedFloat (n, bandId (b, "width"), "param.band.width", { 0.0f, 200.0f }, 100.0f, percentText, "%"));
        layout.add (numberedFloat (n, bandId (b, "mix"), "param.band.mix", { 0.0f, 100.0f }, 100.0f, percentText, "%"));
    }

    // Platzhalter der früheren Makros (gleiche IDs und Bereiche wie bis 0.1, ohne Wirkung, nicht automatisierbar)
    for (int m = 0; m < legacyMacroParams; ++m)
        layout.add (numberedFloat (m + 1, legacyMacroId (m), "param.unused", { 0.0f, 1.0f }, 0.0f,
                                   [] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; }, "%"));

    return layout;
}

/** Werks-Presets: Aufteilung und Band-Regler als Vorlage. Die geladenen Plugins bleiben in ihren Bändern.
    Aufteilung 0 = Frequenz, 1 = Mitte/Seite, 2 = Links/Rechts, 3 = Transient/Sustain; Bänder 0/1/2 = 2/3/4;
    Phase 1 = Linearphase. Je Kategorie von zurückhaltend bis extrem.
    Kategorie und Name sind Schlüssel (die bisherigen deutschen Namen, wörtlich - sie stehen in Projekten). */
std::vector<pb::Preset> SplitProcessor::getFactoryPresets() const
{
    return {
        { "Frequenz", "Bass und Rest",             { { "bands", 0 }, { "x1", 120 } } },
        { "Frequenz", "Sub getrennt",              { { "bands", 0 }, { "x1", 60 } } },
        { "Frequenz", "Drei Bänder Mix",           { { "x1", 200 }, { "x2", 3000 } } },
        { "Frequenz", "Drei Bänder Mastering",     { { "x1", 120 }, { "x2", 5000 }, { "phase", 1 } } },
        { "Frequenz", "Vier Bänder Mastering",     { { "bands", 2 }, { "x1", 100 }, { "x2", 1000 }, { "x3", 8000 }, { "phase", 1 } } },
        { "Frequenz", "Höhen und Luft",            { { "bands", 0 }, { "x1", 6000 } } },

        { "Stereo", "Bass mono",                   { { "bands", 0 }, { "x1", 120 }, { "b1width", 0 } } },
        { "Stereo", "Mitte/Seite",                 { { "mode", 1 } } },
        { "Stereo", "Seite breiter",               { { "mode", 1 }, { "b2width", 140 }, { "b2gain", 1.5f } } },
        { "Stereo", "Links/Rechts",                { { "mode", 2 } } },

        { "Dynamik", "Transient/Sustain",          { { "mode", 3 } } },
        { "Dynamik", "Nur Anschlag",               { { "mode", 3 }, { "sens", 65 }, { "b2mute", 1 } } },
        { "Dynamik", "Nur Ausklang",               { { "mode", 3 }, { "sens", 65 }, { "b1mute", 1 } } },
    };
}

SplitProcessor::SplitProcessor() : pb::Processor (createLayout())
{
    const auto raw = [this] (const String& id)
    {
        auto* p = params.getRawParameterValue (id);
        jassert (p != nullptr);
        return p;
    };
    cached.mode = raw ("mode");
    cached.bands = raw ("bands");
    cached.phase = raw ("phase");
    cached.sens = raw ("sens");
    for (int k = 0; k < maxCuts; ++k)
        cached.x[(size_t) k] = raw ("x" + String (k + 1));
    for (int b = 0; b < maxBands; ++b)
        cached.band[(size_t) b] = { raw (bandId (b, "solo")), raw (bandId (b, "mute")), raw (bandId (b, "bypass")), raw (bandId (b, "delta")),
                                    raw (bandId (b, "gain")), raw (bandId (b, "pan")), raw (bandId (b, "width")), raw (bandId (b, "mix")) };

    engine.onSlotRemoved = [this] (int slotId) { closeWindow (slotId); };

    startTimerHz (10);
}

SplitProcessor::~SplitProcessor()
{
    stopTimer();
    windows.clear();                 // Plugin-Editoren vor den Plugins schließen
    engine.onSlotRemoved = nullptr;
}

//==============================================================================
split::EngineSettings SplitProcessor::currentSettings() const
{
    EngineSettings s;
    s.split.mode = (Mode) jlimit (0, 3, roundToInt (cached.mode->load()));
    s.split.numBands = 2 + jlimit (0, 2, roundToInt (cached.bands->load()));
    s.split.linearPhase = cached.phase->load() > 0.5f;
    for (int k = 0; k < maxCuts; ++k)
        s.split.crossover[(size_t) k] = cached.x[(size_t) k]->load();
    s.split.sensitivity = cached.sens->load();

    for (int b = 0; b < maxBands; ++b)
    {
        const auto& c = cached.band[(size_t) b];
        auto& d = s.bands[(size_t) b];
        d.solo = c.solo->load() > 0.5f;
        d.mute = c.mute->load() > 0.5f;
        d.bypass = c.bypass->load() > 0.5f;
        d.delta = c.delta->load() > 0.5f;
        d.gainDb = c.gain->load();
        d.pan = c.pan->load() / 100.0f;
        d.width = c.width->load() / 100.0f;
        d.mix = c.mix->load() / 100.0f;
    }
    return s;
}

int SplitProcessor::activeBands() const
{
    const auto s = splitSettings();
    return split::activeBands (s.mode, s.numBands);
}

Mode SplitProcessor::mode() const { return splitSettings().mode; }

void SplitProcessor::prepareDsp (double newSampleRate, int maxBlockSize, int)
{
    engine.prepare (newSampleRate, maxBlockSize);
    setDspLatency (engine.totalLatency (splitSettings()));
}

void SplitProcessor::processDsp (AudioBuffer<float>& buffer)
{
    engine.process (buffer, currentSettings());
}

void SplitProcessor::timerCallback()
{
    engine.poll();
    setDspLatency (engine.totalLatency (splitSettings()));
}

//==============================================================================
// Zustand: Parameter + Ketten (mit dem Zustand jedes Plugins)

void SplitProcessor::getStateInformation (MemoryBlock& dest)
{
    XmlElement root ("PBSPLIT");
    root.setAttribute ("version", 1);
    if (auto p = params.copyState().createXml())
        root.addChildElement (p.release());

    {
        const ScopedLock sl (pendingLock);
        if (pendingChains != nullptr)
            root.addChildElement (new XmlElement (*pendingChains));   // noch nicht angewendet: so weitergeben
        else
            root.addChildElement (engine.saveState().release());
    }
    copyXmlToBinary (root, dest);
}

void SplitProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr)
        return;

    if (xml->hasTagName (params.state.getType()))   // älteres/einfaches Format: nur Parameter
    {
        params.replaceState (ValueTree::fromXml (*xml));
        return;
    }
    if (! xml->hasTagName ("PBSPLIT"))
        return;

    if (auto* p = xml->getChildByName (params.state.getType()))
        params.replaceState (ValueTree::fromXml (*p));

    if (auto* chains = xml->getChildByName ("SPLITCHAINS"))
    {
        // Plugins dürfen nur im Message-Thread angelegt werden
        if (MessageManager::existsAndIsCurrentThread())
        {
            applyChains (*chains);
        }
        else
        {
            {
                const ScopedLock sl (pendingLock);
                pendingChains = std::make_unique<XmlElement> (*chains);
            }
            MessageManager::callAsync ([safe = WeakReference<SplitProcessor> (this)]
            {
                if (auto* self = safe.get())
                {
                    std::unique_ptr<XmlElement> c;
                    {
                        const ScopedLock sl (self->pendingLock);
                        c = std::move (self->pendingChains);
                    }
                    if (c != nullptr)
                        self->applyChains (*c);
                }
            });
        }
    }
}

void SplitProcessor::applyChains (const XmlElement& chains)
{
    engine.restoreState (chains, [this] (const PluginDescription& d, double sr, int bs, String& error)
    {
        return catalog.create (d, sr, bs, error);
    });
    setDspLatency (engine.totalLatency (splitSettings()));
}

//==============================================================================
bool SplitProcessor::loadPlugin (int band, const File& file, int index, String& error)
{
    const double sr = engine.getSampleRate();
    const int bs = jmax (512, getBlockSize());
    auto instance = catalog.load (file, sr, bs, error);
    if (instance == nullptr)
        return false;

    auto slot = engine.addPlugin (band, std::move (instance), index, error);
    if (slot == nullptr)
        return false;

    setDspLatency (engine.totalLatency (splitSettings()));
    return true;
}

void SplitProcessor::openWindow (int slotId)
{
    if (auto it = windows.find (slotId); it != windows.end())
    {
        it->second->toFront (true);
        return;
    }

    auto slot = engine.findSlot (slotId);
    if (slot == nullptr || slot->plugin == nullptr)
        return;

    const int band = engine.bandOf (slotId);
    const auto s = splitSettings();
    const String title = pb::tr ("window.title", slot->getName(), bandName (s.mode, split::activeBands (s.mode, s.numBands), band));
    const WeakReference<SplitProcessor> weak (this);
    windows[slotId] = std::make_unique<PluginWindow> (*slot->plugin, title, [weak, slotId]
    {
        MessageManager::callAsync ([safe = weak, slotId]
        {
            if (auto* self = safe.get())
                self->closeWindow (slotId);
        });
    });
}

void SplitProcessor::closeWindow (int slotId)
{
    windows.erase (slotId);
}

//==============================================================================
AudioProcessorEditor* SplitProcessor::createEditor()
{
    // Nur für Vorschaubilder (EditorSnapshot): PB_SPLIT_DEMO=1 legt Beispiel-Ketten an (ohne echte Plugins);
    // PB_SPLIT_DEMO=2 lädt echte FH-Plugins (Bildschirmfotos mit PB Inspect)
    if (SystemStats::getEnvironmentVariable ("PB_SPLIT_DEMO", {}) == "1" && engine.chain (0).empty())
    {
        XmlElement xml ("SPLITCHAINS");
        const char* demo[3][3] = { { "FH Compressor", "FH Saturation", nullptr },
                                   { "FH EQ 2", "FH Chorus", "FH Delay" },
                                   { "FH Transient Shaper", "FH Reverb 2", nullptr } };
        for (int b = 0; b < 3; ++b)
        {
            auto* band = xml.createNewChildElement ("BAND");
            band->setAttribute ("index", b);
            for (auto* name : demo[b])
                if (name != nullptr)
                {
                    PluginDescription d;
                    d.name = name;
                    d.pluginFormatName = "Demo";
                    band->createNewChildElement ("SLOT")->addChildElement (d.createXml().release());
                }
        }
        engine.restoreState (xml, nullptr);
    }
    else if (SystemStats::getEnvironmentVariable ("PB_SPLIT_DEMO", {}) == "2" && engine.chain (0).empty())
    {
        // PB_SPLIT_DEMO=2: echte FH-Plugins aus dem Katalog wie im Design-Mockup, dazu ein fehlendes Plugin in Band 3
        XmlElement xml ("SPLITCHAINS");
        auto* band = xml.createNewChildElement ("BAND");
        band->setAttribute ("index", 2);
        PluginDescription missing;
        missing.name = "EQ-Plugin.vst3";
        missing.pluginFormatName = "VST3";
        band->createNewChildElement ("SLOT")->addChildElement (missing.createXml().release());
        engine.restoreState (xml, nullptr);

        struct Demo { int band; const char* name; bool bypassed; };
        const Demo demo[] = { { 0, "FH Compressor 2 (test)", false }, { 0, "FH Distortion (test)", true }, { 0, "FH Chorus", false },
                              { 1, "FH De-Esser (test)", false }, { 2, "FH Delay", false } };
        for (auto& d : demo)
            for (auto& e : catalog.entries())
                if (e.name.equalsIgnoreCase (d.name))
                {
                    String error;
                    if (loadPlugin (d.band, e.file, -1, error) && d.bypassed)
                        engine.setBypassed (engine.chain (d.band).back()->id, true);
                    break;
                }
    }

    return createRackEditor (*this);
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SplitProcessor(); }
