#pragma once

#include "PbPlugin.h"
#include "PbI18n.h"
#include "SplitEngine.h"
#include "PluginCatalog.h"

namespace split
{
    inline juce::String bandId (int band, const char* what) { return "b" + juce::String (band + 1) + what; }

    /** Frühere Makro-Regler (bis 0.1): die Parameter bleiben (nicht automatisierbar, Name "(unused)")
        stehen, damit alte Projekte laden; sie bewirken nichts mehr. */
    constexpr int legacyMacroParams = 4;
    inline juce::String legacyMacroId (int m) { return "macro" + juce::String (m + 1); }

    /** Schlüssel der Aufteilungen (Reihenfolge = gespeicherter Index, nie ändern). */
    inline juce::StringArray modeKeys()
    {
        return { "choice.mode.freq", "choice.mode.ms", "choice.mode.lr", "choice.mode.ts" };
    }

    /** Name eines Bandes je nach Aufteilung (übersetzt). */
    inline juce::String bandName (Mode mode, int numBands, int band)
    {
        switch (mode)
        {
            case Mode::midSide:   return pb::tr (band == 0 ? "band.mid" : "band.side");
            case Mode::leftRight: return pb::tr (band == 0 ? "band.left" : "band.right");
            case Mode::transient: return pb::tr (band == 0 ? "band.transient" : "band.sustain");
            case Mode::frequency: break;
        }
        if (numBands == 2) return pb::tr (band == 0 ? "band.low" : "band.high");
        if (numBands == 3) return pb::tr (band == 0 ? "band.low" : band == 1 ? "band.mid" : "band.high");
        const char* four[] = { "band.low", "band.lowMid", "band.highMid", "band.high" };
        return pb::tr (four[juce::jlimit (0, 3, band)]);
    }

    inline juce::Colour bandColour (int band)
    {
        const juce::uint32 colours[] = { 0xff38bdf8, 0xffa3e635, 0xfff59e0b, 0xfff472b6 };
        return juce::Colour (colours[juce::jlimit (0, maxBands - 1, band)]);
    }
}

class PluginWindow;

/** FH Split: Processor. Parameter sind die Aufteilung und die Band-Regler (nicht automatisierbar), dazu die
    unsichtbaren Platzhalter der früheren Makros. Die Ketten liegen in der Engine. */
class SplitProcessor : public pb::Processor,
                       private juce::Timer
{
public:
    SplitProcessor();
    ~SplitProcessor() override;

    static pb::Layout createLayout();

    juce::StringArray getEditorParameters() const override { return {}; }
    juce::Point<int> getEditorSize() const override { return { 1180, 704 }; }
    juce::AudioProcessorEditor* createEditor() override;
    std::vector<pb::Preset> getFactoryPresets() const override;   // Aufteilung und Band-Regler, ohne Plugin-Ketten

    void prepareDsp (double sampleRate, int maxBlockSize, int numChannels) override;
    void resetDsp() override { engine.reset(); }
    void processDsp (juce::AudioBuffer<float>&) override;
    double getTailLengthSeconds() const override { return engine.tailSeconds(); }

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    split::EngineSettings currentSettings() const;
    Splitter::Settings splitSettings() const { return currentSettings().split; }
    int activeBands() const;
    split::Mode mode() const;

    //--- Plugins (Message-Thread) -----------------------------------------------------
    /** Lädt ein Plugin aus der Datei ins Band. Fehlertext bei Misserfolg. */
    bool loadPlugin (int band, const juce::File&, int index, juce::String& error);
    void removePlugin (int slotId) { engine.removeSlot (slotId); }

    void openWindow (int slotId);
    void closeWindow (int slotId);
    bool isWindowOpen (int slotId) const { return windows.count (slotId) > 0; }

    split::Engine engine;
    PluginCatalog catalog;

private:
    void timerCallback() override;
    void applyChains (const juce::XmlElement&);

    std::map<int, std::unique_ptr<PluginWindow>> windows;

    struct Cached
    {
        std::atomic<float>* mode = nullptr, *bands = nullptr, *phase = nullptr, *sens = nullptr;
        std::array<std::atomic<float>*, split::maxCuts> x {};
        struct Band { std::atomic<float>* solo, *mute, *bypass, *delta, *gain, *pan, *width, *mix; };
        std::array<Band, split::maxBands> band {};
    } cached;

    // Zustand, der aus einem Nicht-Message-Thread kam und noch angewendet wird
    std::unique_ptr<juce::XmlElement> pendingChains;
    juce::CriticalSection pendingLock;

    JUCE_DECLARE_WEAK_REFERENCEABLE (SplitProcessor)
};
