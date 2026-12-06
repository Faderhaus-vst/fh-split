#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

/** Woher FH Split seine Plugins nimmt und wie es sie lädt (Message-Thread).

    Liste = Plugin-Dateien aus dem letzten Scan von Faderhaus (%APPDATA%\PluginLauncher\plugins.txt, so wie Vocal Chain
    sie liest) plus ein eigener Blick in die Standard-VST3-Ordner. Die Liste kommt nur aus dem Dateisystem (schnell,
    kein Plugin wird dafür gestartet); erst beim Laden wird die Datei geöffnet.

    FL-eigene Plugins ("Fruity ...") sind keine VST-Dateien, sondern Teil von FL Studio - die kann kein anderes
    Programm laden. Das erklärt die Auswahl dem Nutzer (flStudioNote). */
class PluginCatalog
{
public:
    struct Entry
    {
        juce::File file;
        juce::String name, format;     // format: "VST3" oder "VST2"
        bool favourite = false;        // FH-Plugins
        bool fromFaderhaus = false;
        bool starred = false;          // vom Nutzer markierter Favorit (Stern im Dialog)
    };

    PluginCatalog();

    /** Liste (beim ersten Aufruf erstellt). */
    const std::vector<Entry>& entries();
    void refresh();

    /** Lädt das Plugin aus der Datei (bei mehreren Plugins in einer Datei das erste). */
    std::unique_ptr<juce::AudioPluginInstance> load (const juce::File&, double sampleRate, int blockSize, juce::String& error);

    /** Erzeugt ein Plugin aus einer gespeicherten Beschreibung (Laden des Zustands). */
    std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sampleRate, int blockSize,
                                                       juce::String& error);

    /** Favoriten-Stern umschalten (wird sofort gespeichert). */
    void toggleStar (size_t index);
    int numStarred() const;
    static juce::File starFile();

    static bool isSelf (const juce::String& pluginName);
    static juce::String flStudioNote();
    static juce::File faderhausPluginList();

    bool canHostVst2() const;

private:
    std::unique_ptr<juce::AudioPluginInstance> checked (std::unique_ptr<juce::AudioPluginInstance>, juce::String& error);

    juce::AudioPluginFormatManager formats;
    std::vector<Entry> list;
    bool built = false;
};
