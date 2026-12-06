#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/** FH Split, Oberfläche „Effekt-Rack“: Farben, Schriften und die gezeichneten Grundflächen.

    Alle Werte stammen aus dem Design-Handoff (Main.dc.html / Bauteile.dc.html). Gezeichnet wird alles mit
    juce::Graphics in Koordinaten der Grundgröße 1180 × 800; der Editor skaliert das Ganze. Texturen (gebürstetes
    Alu, Stahl, Modul-Linien) werden pro Fenstergröße einmal in ein Bild gelegt (siehe RackEditor). */
namespace rack
{
    using juce::Colour;
    using juce::Graphics;
    using juce::Rectangle;

    //==============================================================================
    namespace col
    {
        inline const Colour amber     { 0xffffb547 };
        inline const Colour text      { 0xffe6e8ea };
        inline const Colour label     { 0xffa9aeb4 };
        inline const Colour sub       { 0xffa3a8ae };
        inline const Colour dim       { 0xff868c92 };
        inline const Colour engrave   { 0xff24272b };
        inline const Colour engraveLo { 0xff3d4146 };
        inline const Colour ink       { 0xff1b1d20 };
        inline const Colour solo      { 0xffffd54a };
        inline const Colour mute      { 0xffff5b4f };
        inline const Colour bypass    { 0xffff9a3c };
        inline const Colour delta     { 0xffb48cff };
        inline const Colour ledOn     { 0xff59e07a };
        inline const Colour error     { 0xffff5b4f };
    }

    /** Bandfarben; bei 2 Bändern Blau/Gelb. */
    Colour bandColour (int band, int numBands);

    //==============================================================================
    enum class Face { condSemi, condBold, body, mono };

    /** Schrift in CSS-Pixeln (font-size) mit Buchstabenabstand in em (letter-spacing). */
    juce::Font font (Face, float sizePx, float letterSpacingEm = 0.0f);

    /** Text mit einfachem Schatten (text-shadow 0 dy 0 shadow). */
    void text (Graphics&, const juce::String&, Rectangle<float>, juce::Justification, Colour colour,
               Colour shadow = juce::Colours::transparentBlack, float shadowDy = 0.0f);

    /** Beschriftung auf dunklem Grund (.lbl) bzw. auf Alu eingraviert (.eng). */
    void lbl (Graphics&, const juce::String&, Rectangle<float>, juce::Justification = juce::Justification::centredLeft, float size = 11.0f);
    void eng (Graphics&, const juce::String&, Rectangle<float>, juce::Justification = juce::Justification::centredLeft,
              float size = 11.0f, Colour colour = col::engrave);

    //==============================================================================
    // Flächen

    /** Schatten außen wie box-shadow 0 dy blur (rgba). */
    void dropShadow (Graphics&, Rectangle<float>, float radius, Colour, float dy, float blur, float spread = 0.0f);

    void drawRails (Graphics&, Rectangle<float> area);                          // Hintergrund + Rack-Schienen
    void drawAlu (Graphics&, Rectangle<float>, bool dialog = false);            // .alu
    void drawSteel (Graphics&, Rectangle<float>);                               // .steel
    void drawChassisWell (Graphics&, Rectangle<float>);                         // Schacht der Bandmodule
    void drawModule (Graphics&, Rectangle<float>);                              // .module
    void drawScreen (Graphics&, Rectangle<float>);                              // .screen (ohne Glas)
    void drawGlass (Graphics&, Rectangle<float>);                               // .glass
    void drawScrew (Graphics&, juce::Point<float> centre, float diameter);      // .screw / .screw.sm
    void drawInsertWell (Graphics&, Rectangle<float>);                          // Insert-Schacht
    void drawEmptyHatch (Graphics&, Rectangle<float>);                          // leerer Schacht (schraffiert)

    /** LCD-Feld (.lcd) mit Text. */
    void drawLcd (Graphics&, Rectangle<float>, const juce::String&, float fontSize = 11.0f,
                  juce::Justification = juce::Justification::centred);

    //==============================================================================
    // Tasten

    enum class KeyState { off, on, disabled };
    void drawKey (Graphics&, Rectangle<float>, KeyState, Colour onColour, bool hover, bool down);
    Colour keyTextColour (KeyState);

    //==============================================================================
    // Fader

    void drawVGroove (Graphics&, Rectangle<float> groove);                      // 6 breit
    void drawVCap (Graphics&, Rectangle<float> cap, Colour stripe);             // 38 × 24
    void drawHGroove (Graphics&, Rectangle<float> groove);                      // 4 hoch
    void drawHCap (Graphics&, Rectangle<float> cap);                            // 14 × 18

    /** Pegelbalken (.meter) mit Füllhöhe 0..1. */
    void drawMeter (Graphics&, Rectangle<float>, float fill01);

    /** LED (6–8 px). on: farbig leuchtend, sonst dunkel. */
    void drawLed (Graphics&, Rectangle<float>, Colour colour, bool on, Colour offColour = Colour (0xff3a3d41));

    //==============================================================================
    // Symbole (24er-Raster wie die SVGs im Mockup)

    enum class Glyph { power, window, close, plus, search, refresh, info, star, starFilled, grip, arrow, gear };
    void drawGlyph (Graphics&, Glyph, Rectangle<float>, Colour, float strokeWidth = 2.4f);

    /** Rendert eine statische Fläche einmal in ein Bild passend zur Bildschirmauflösung. */
    juce::Image cache (int w, int h, float scale, const std::function<void (Graphics&)>& paint);
}
