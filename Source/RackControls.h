#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "RackStyle.h"
#include "AluControls.h"

/** Bedienelemente des Effekt-Racks: Taste, Fader, LCD, Pegel, Schraube, Power-Schalter, kleine Symboltaste.
    Die Fader sind über juce::ParameterAttachment an die Parameter gebunden (Gesten, Host-Benachrichtigung). */
namespace rack
{
    using namespace juce;

    //==============================================================================
    class RackLookAndFeel : public LookAndFeel_V4
    {
    public:
        RackLookAndFeel()
        {
            setColour (PopupMenu::backgroundColourId, Colour (0xff1c1e21));
            setColour (PopupMenu::textColourId, col::text);
            setColour (PopupMenu::headerTextColourId, col::amber);
            setColour (PopupMenu::highlightedBackgroundColourId, col::amber.withAlpha (0.18f));
            setColour (PopupMenu::highlightedTextColourId, Colours::white);
            setColour (TooltipWindow::backgroundColourId, Colour (0xff1c1e21));
            setColour (TooltipWindow::textColourId, col::text);
            setColour (TooltipWindow::outlineColourId, Colour (0xff3a3d41));
            setColour (ScrollBar::thumbColourId, Colour (0xff50555b));
            setColour (TextEditor::backgroundColourId, Colours::transparentBlack);
            setColour (TextEditor::textColourId, col::amber);
            setColour (TextEditor::highlightColourId, col::amber.withAlpha (0.3f));
            setColour (TextEditor::outlineColourId, Colours::transparentBlack);
            setColour (TextEditor::focusedOutlineColourId, Colours::transparentBlack);
            setColour (CaretComponent::caretColourId, col::amber);
        }

        Font getPopupMenuFont() override { return font (Face::body, 14.0f); }

        void drawPopupMenuBackground (Graphics& g, int w, int h) override
        {
            g.fillAll (findColour (PopupMenu::backgroundColourId));
            g.setColour (Colour (0xff3a3d41));
            g.drawRect (0, 0, w, h);
        }

        void drawPopupMenuSectionHeader (Graphics& g, const Rectangle<int>& area, const String& name) override
        {
            g.setFont (font (Face::mono, 11.0f, 0.14f));
            g.setColour (col::amber);
            g.drawFittedText (name.toUpperCase(), area.reduced (12, 0), Justification::bottomLeft, 1);
        }

        TextLayout layoutTooltipText (const String& t, Colour c) noexcept
        {
            AttributedString s;
            s.setJustification (Justification::centredLeft);
            s.append (t, font (Face::body, 13.0f), c);
            TextLayout tl;
            tl.createLayoutWithBalancedLineLengths (s, 360.0f);
            return tl;
        }

        Rectangle<int> getTooltipBounds (const String& t, Point<int> pos, Rectangle<int> parent) override
        {
            const auto tl = layoutTooltipText (t, Colours::black);
            const int w = (int) (tl.getWidth() + 18.0f), h = (int) (tl.getHeight() + 12.0f);
            return Rectangle<int> (pos.x > parent.getCentreX() ? pos.x - (w + 12) : pos.x + 24,
                                   pos.y > parent.getCentreY() ? pos.y - (h + 6) : pos.y + 6, w, h)
                .constrainedWithin (parent);
        }

        void drawTooltip (Graphics& g, const String& t, int w, int h) override
        {
            g.fillAll (findColour (TooltipWindow::backgroundColourId));
            g.setColour (findColour (TooltipWindow::outlineColourId));
            g.drawRect (0, 0, w, h);
            layoutTooltipText (t, findColour (TooltipWindow::textColourId)).draw (g, Rectangle<float> ((float) w, (float) h).reduced (9.0f, 6.0f));
        }

        void drawScrollbar (Graphics& g, ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbStart, int thumbSize,
                            bool over, bool) override
        {
            const auto thumb = vertical ? Rectangle<float> ((float) x + 1.0f, (float) thumbStart, (float) w - 2.0f, (float) thumbSize)
                                        : Rectangle<float> ((float) thumbStart, (float) y + 1.0f, (float) thumbSize, (float) h - 2.0f);
            g.setColour (Colour (over ? 0xff6b7076 : 0xff4a4e53));
            g.fillRoundedRectangle (thumb, 2.0f);
        }

        void fillTextEditorBackground (Graphics&, int, int, TextEditor&) override {}
        void drawTextEditorOutline (Graphics&, int, int, TextEditor&) override {}
    };

    //==============================================================================
    /** FH Split hat ein festes Gerätedesign (Schema §7d): im silbernen Kopf gelten die Hell-Tokens, im dunklen
        Körper die Dunkel-Tokens - gleichzeitig, unabhängig vom Windows-Modus (AluLookAndFeel::setFixedMode). */
    inline void fixAlu (ds::AluLookAndFeel& l, bool dark, Colour pluginColour)
    {
        l.setFixedMode (dark);
        l.setPluginColour (pluginColour);
    }

    /** Tokens und Plugin-Farbe des Alu-LookAndFeels einer Komponente (ohne Alu: Dunkel, Rack-Bernstein). */
    inline const ds::AluTheme& aluTheme (const Component& c)
    {
        auto* l = dynamic_cast<const ds::AluLookAndFeel*> (&c.getLookAndFeel());
        return l != nullptr ? l->theme() : ds::AluTheme::get (true);
    }

    inline Colour aluPc (const Component& c)
    {
        auto* l = dynamic_cast<const ds::AluLookAndFeel*> (&c.getLookAndFeel());
        return l != nullptr ? l->getPluginColour() : col::amber;
    }

    /** Mulde einer Tastenfeld-Reihe (Schema §6.8): die Tasten liegen als eigene Komponenten darüber. */
    class KeyWell : public Component
    {
    public:
        KeyWell() { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override
        {
            ds::alu::drawWell (g, getLocalBounds().toFloat().withTrimmedBottom (1.0f), 7.0f, aluTheme (*this));
        }
        /** Bounds der i-ten von n Tasten (Innenabstand 3, Abstand 4 wie AluKeypad::setSegmentRow). */
        static Rectangle<int> keyBounds (Rectangle<int> well, int i, int n)
        {
            const auto inner = well.toFloat().reduced (3.0f);
            const float w = (inner.getWidth() - 4.0f * (float) (n - 1)) / (float) n;
            return Rectangle<float> (inner.getX() + (float) i * (w + 4.0f), inner.getY(), w, inner.getHeight()).toNearestInt();
        }
    };

    //==============================================================================
    /** Alu-Taste (Schema §6.8 / 7d): erhaben, an = gedrückt + Text in der Farbe als Licht; gesperrt = 45 %.
        In einer KeyWell als Tastenfeld-Taste (Radius 4), sonst als erhabener Textknopf (Radius 5). */
    class RackKey : public Button
    {
    public:
        RackKey (const String& label, Colour onColour = {}, float fontSize = 11.0f)
            : Button (label), colour (onColour), size (fontSize)
        {
            setWantsKeyboardFocus (false);
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        void setGlyph (Glyph gl, float glyphSize) { glyph = gl; hasGlyph = true; glyphPx = glyphSize; repaint(); }
        void setOnColour (Colour c) { colour = c; repaint(); }
        /** Gesperrt dargestellt (Taste bleibt bedienbar, wenn sie aktiviert ist). */
        void setLocked (bool l) { locked = l; setEnabled (! l); repaint(); }
        /** Taste in einer Tastenfeld-Mulde (Radius 4) statt freistehender Textknopf (Radius 5). */
        bool inWell = false;

        void paintButton (Graphics& g, bool over, bool down) override
        {
            const auto& t = aluTheme (*this);
            const bool on = getToggleState() && isEnabled();
            auto r = getLocalBounds().toFloat().withTrimmedBottom (1.0f);
            ds::alu::ScopedFade fade (g, ! isEnabled());
            ds::alu::drawRaised (g, r, inWell ? 4.0f : 5.0f, t,
                                 on || (down && isEnabled()) ? ds::alu::State::pressed
                                                            : over && isEnabled() ? ds::alu::State::hover : ds::alu::State::normal);
            const auto light = colour.isTransparent() ? aluPc (*this) : colour;
            const auto tc = on ? light : isEnabled() ? (over ? t.textTitle : t.textLabel) : t.textDisabled;
            const auto f = Font (ds::alu::font (size, ds::Weight::bold, false, 0.06f));
            const auto label = ds::alu::upper (getButtonText());

            if (hasGlyph)
            {
                const float tw = label.isEmpty() ? 0.0f : GlyphArrangement::getStringWidth (f, label);
                const float total = glyphPx + (tw > 0.0f ? 8.0f + tw : 0.0f);
                auto gr = Rectangle<float> (r.getCentreX() - total * 0.5f, r.getCentreY() - glyphPx * 0.5f, glyphPx, glyphPx);
                drawGlyph (g, glyph, gr, tc, 2.2f);
                if (tw > 0.0f)
                {
                    g.setFont (f);
                    g.setColour (tc);
                    g.drawText (label, Rectangle<float> (gr.getRight() + 8.0f, r.getY(), tw + 4.0f, r.getHeight()), Justification::centredLeft, false);
                }
                return;
            }
            if (on)
                ds::alu::drawGlowText (g, label, f, r, Justification::centred, tc, 1.2f);
            else
            {
                g.setFont (f);
                g.setColour (tc);
                g.drawFittedText (label, r.toNearestInt(), Justification::centred, 1, 0.8f);
            }
        }

    private:
        Colour colour;
        float size;
        bool hasGlyph = false, locked = false;
        Glyph glyph = Glyph::plus;
        float glyphPx = 14.0f;
    };

    //==============================================================================
    /** Kleine Symboltaste in der Plugin-Zeile / im Dialog (.ib, 20 × 20). */
    class IconButton : public Button
    {
    public:
        IconButton (const String& name, Glyph g, float glyphSize, float stroke = 2.4f)
            : Button (name), glyph (g), px (glyphSize), sw (stroke)
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
            setWantsKeyboardFocus (false);
        }

        void setColour (Colour c) { colour = c; repaint(); }
        void setGlyph (Glyph g) { glyph = g; repaint(); }

        void paintButton (Graphics& g, bool over, bool) override
        {
            auto r = getLocalBounds().toFloat();
            if (over && hoverWhite)
            {
                g.setColour (Colours::white.withAlpha (0.08f));
                g.fillRoundedRectangle (r, 2.0f);
            }
            drawGlyph (g, glyph, r.withSizeKeepingCentre (px, px), over && hoverWhite ? Colours::white : colour, sw);
        }

        bool hoverWhite = true;

    private:
        Glyph glyph;
        float px, sw;
        Colour colour { 0xff8f949a };
    };

    //==============================================================================
    class Screw : public Component
    {
    public:
        explicit Screw (float d = 13.0f) : diameter (d) { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override { drawScrew (g, getLocalBounds().toFloat().getCentre(), diameter); }
        float diameter;
    };

    class LcdLabel : public Component
    {
    public:
        explicit LcdLabel (float size = 11.0f) : fontSize (size) { setInterceptsMouseClicks (false, false); }
        void setText (const String& t) { if (t != txt) { txt = t; repaint(); } }
        const String& getText() const { return txt; }
        void paint (Graphics& g) override { drawLcd (g, getLocalBounds().toFloat(), txt, fontSize, justification); }
        float fontSize;
        Justification justification = Justification::centred;

    private:
        String txt;
    };

    /** Alu-Pegelmeter (Schema §6.11, 7d): LED-Peak mit Hold, Klick setzt zurück; -60 ... +6 dBFS. */
    class LedMeter : public ds::AluLevelMeter, public SettableTooltipClient
    {
    public:
        LedMeter() : ds::AluLevelMeter (Mode::peak, -60.0f, 6.0f) {}
        /** Pegel als linearer Faktor; silent = Band stumm (Meter leer). */
        void setGain (float gainValue, bool silent) { setDb (silent ? -100.0f : Decibels::gainToDecibels (gainValue, -100.0f)); }
    };

    //==============================================================================
    /** Runder Alu-Bypass (Schema §6.5, auf den Platz von FH Split skaliert). Toggle-Zustand = Bypass:
        aktiv = erhaben, Symbol als Licht in der Farbe des LookAndFeels; Bypass = gedrückt, Symbol textLabel. */
    class PowerButton : public Button
    {
    public:
        PowerButton() : Button ("Bypass")
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
        }

        void paintButton (Graphics& g, bool over, bool down) override
        {
            const auto& t = aluTheme (*this);
            const auto pc = aluPc (*this);
            const bool byp = getToggleState();
            const auto b = getLocalBounds().toFloat();
            const float size = jmin (b.getWidth(), b.getHeight()) - 6.0f;
            const auto circle = Rectangle<float> (size, size).withCentre (b.getCentre().translated (0.0f, -1.0f));
            ds::alu::drawRaised (g, circle, size * 0.5f, t,
                                 byp || down ? ds::alu::State::pressed : over ? ds::alu::State::hover : ds::alu::State::normal);
            const float iconSize = jmax (16.0f, size * 0.36f);
            const auto icon = ds::alu::powerIconPath (Rectangle<float> (iconSize, iconSize).withCentre (circle.getCentre()));
            const float stroke = 1.75f * iconSize / 16.0f;
            if (! byp)
                ds::alu::strokeGlow (g, icon, pc, stroke, 2.0f);
            else
            {
                g.setColour (t.textLabel);
                g.strokePath (icon, PathStrokeType (stroke, PathStrokeType::curved, PathStrokeType::rounded));
            }
        }
    };

    //==============================================================================
    /** Basis der Fader: Wert in Parameter-Einheiten, Kappe folgt der Maus, Strg = fein, Doppelklick = Standard,
        Mausrad. Optional Mittenraste. */
    class FaderBase : public Component, public SettableTooltipClient
    {
    public:
        FaderBase (RangedAudioParameter& p, UndoManager* um = nullptr)
            : param (p), attachment (p, [this] (float v) { value = v; changed(); }, um)
        {
            setMouseCursor (MouseCursor::PointingHandCursor);
            attachment.sendInitialUpdate();
        }

        float getValue() const { return value; }
        float getNormalised() const { return param.convertTo0to1 (value); }
        std::function<void()> onValueChange;
        bool centreDetent = false;
        float wheelStep = 0.0f;   // in Parameter-Einheiten; 0 = 1/100 des Bereichs

        void mouseDown (const MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;
            dragStartNorm = getNormalised();
            lastPos = posOf (e);
            accum = dragStartNorm;
            attachment.beginGesture();
            dragging = true;
        }

        void mouseDrag (const MouseEvent& e) override
        {
            if (! dragging)
                return;
            const float pos = posOf (e);
            const float delta = (pos - lastPos) / jmax (1.0f, travel()) * (e.mods.isCtrlDown() || e.mods.isCommandDown() ? 0.15f : 1.0f);
            lastPos = pos;
            accum = jlimit (0.0f, 1.0f, accum + delta);
            float n = accum;
            if (centreDetent && std::abs (n - 0.5f) < 0.02f)
                n = 0.5f;
            attachment.setValueAsPartOfGesture (param.convertFrom0to1 (n));
        }

        void mouseUp (const MouseEvent&) override
        {
            if (dragging)
                attachment.endGesture();
            dragging = false;
        }

        void mouseDoubleClick (const MouseEvent&) override
        {
            attachment.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue()));
        }

        void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
        {
            const float range = param.getNormalisableRange().end - param.getNormalisableRange().start;
            const float step = (wheelStep > 0.0f ? wheelStep : range / 100.0f) * (e.mods.isCtrlDown() ? 0.2f : 1.0f);
            const float dir = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
            if (dir == 0.0f)
                return;
            float v = value + (dir > 0.0f ? step : -step);
            v = param.getNormalisableRange().snapToLegalValue (jlimit (param.getNormalisableRange().start, param.getNormalisableRange().end, v));
            attachment.setValueAsCompleteGesture (v);
        }

    protected:
        virtual float posOf (const MouseEvent&) const = 0;   // Mausposition entlang des Weges (wächst mit dem Wert)
        virtual float travel() const = 0;
        void changed() { repaint(); if (onValueChange) onValueChange(); }

        RangedAudioParameter& param;
        ParameterAttachment attachment;
        float value = 0.0f;

    private:
        float dragStartNorm = 0.0f, lastPos = 0.0f, accum = 0.0f;
        bool dragging = false;
    };

    //==============================================================================
    /** Senkrechter Alu-Fader (Gain, Schema §6.8): Skala links (Zahlen + Kerben), Schlitz 6 px als Mulde,
        Füllung in der Bandfarbe von der 0, Griff 26 × 14 mit Querrille. Fläche 66 × 132. */
    class VFader : public FaderBase
    {
    public:
        VFader (RangedAudioParameter& p, Colour c) : FaderBase (p), stripe (c) { wheelStep = 0.5f; centreDetent = true; }
        void setStripe (Colour c) { stripe = c; repaint(); }

        static constexpr float trackTop = 10.0f, slotX = 43.0f;

        void paint (Graphics& g) override
        {
            const auto& t = aluTheme (*this);
            const float tr = travel();
            const auto& range = param.getNormalisableRange();
            const auto yOf = [&] (float v) { return trackTop + (1.0f - range.convertTo0to1 (v)) * tr; };
            const bool atZero = std::abs (value) < 0.05f;

            g.setFont (Font (ds::alu::scaleFont()).withHeight (10.0f));
            for (const int v : { 24, 12, 0, -12, -24 })
            {
                const float y = std::round (yOf ((float) v)) + 0.5f;
                const bool zero = v == 0;
                g.setColour (t.textLabel);
                g.drawText (ds::alu::withRealMinus (v > 0 ? "+" + String (v) : String (v)), Rectangle<float> (0.0f, y - 6.0f, 24.0f, 12.0f),
                            Justification::centredRight, false);
                g.setColour (zero && atZero ? stripe : zero ? t.scale : t.textLabel.withMultipliedAlpha (0.55f));
                g.fillRect (Rectangle<float> (zero ? 28.0f : 31.0f, y - 0.5f, zero ? 10.0f : 7.0f, 1.0f));
            }

            const auto slot = Rectangle<float> (slotX, trackTop - 4.0f, 6.0f, tr + 8.0f);
            ds::alu::drawWell (g, slot, 3.0f, t);
            const float yPos = yOf (value), yZero = yOf (0.0f);
            if (std::abs (yPos - yZero) > 0.5f)
            {
                Path fill;
                fill.addRoundedRectangle (Rectangle<float> (slot.getX() + 1.0f, jmin (yZero, yPos) - 2.0f, slot.getWidth() - 2.0f,
                                                            std::abs (yPos - yZero) + 4.0f).getIntersection (slot.reduced (1.0f)), 2.0f);
                ds::alu::fillGlow (g, fill, stripe, 3.0f);
            }
            const auto cap = Rectangle<float> ((float) ds::aluMetrics::faderCapW, (float) ds::aluMetrics::faderCapH)
                                 .withCentre ({ slot.getCentreX(), yPos });
            ds::alu::drawRaised (g, cap, 3.0f, t, isMouseOverOrDragging() ? ds::alu::State::hover : ds::alu::State::normal);
            g.setColour (t.pointerShadow);
            g.fillRoundedRectangle (cap.getX() + 3.0f, cap.getY() + 7.0f, cap.getWidth() - 6.0f, 2.0f, 1.0f);
            g.setColour (t.pointer);
            g.fillRoundedRectangle (cap.getX() + 3.0f, cap.getY() + 6.0f, cap.getWidth() - 6.0f, 2.0f, 1.0f);
        }

        void mouseEnter (const MouseEvent&) override { repaint(); }
        void mouseExit (const MouseEvent&) override  { repaint(); }

    protected:
        float posOf (const MouseEvent& e) const override { return -e.position.y; }
        float travel() const override { return (float) getHeight() - 20.0f; }

    private:
        Colour stripe;
    };

    //==============================================================================
    /** Alu-Mini-Slider (Pan/Breite/Mix, Empfindlichkeit; Schema §6.8): Bahn 4 px als Mulde, Füllung in der
        Bandfarbe mit Glow (bipolar von der Mitte), Griff 12 × 16 mit senkrechter Rille. */
    class HFader : public FaderBase
    {
    public:
        struct Style { bool bipolar = false; };

        HFader (RangedAudioParameter& p, Colour fillColour) : HFader (p, fillColour, Style()) {}
        HFader (RangedAudioParameter& p, Colour fillColour, Style s) : FaderBase (p), fill (fillColour), style (s)
        {
            centreDetent = s.bipolar;
        }

        void setFillColour (Colour c) { fill = c; repaint(); }

        void paint (Graphics& g) override
        {
            const auto& t = aluTheme (*this);
            const float w = (float) getWidth(), cy = (float) getHeight() * 0.5f;
            const float span = travel(), half = (float) ds::aluMetrics::miniCapW * 0.5f;
            const float x = half + span * getNormalised();
            const auto slot = Rectangle<float> ((float) ds::aluMetrics::miniInset, cy - 2.0f, w - 2.0f * (float) ds::aluMetrics::miniInset, 4.0f);
            ds::alu::drawWell (g, slot, 2.0f, t);
            if (style.bipolar)
            {
                g.setColour (t.scale);
                g.fillRect (Rectangle<float> (w * 0.5f - 0.5f, cy - 8.0f, 1.0f, 3.0f));
            }
            const float x0 = style.bipolar ? w * 0.5f : slot.getX();
            if (std::abs (x - x0) > 0.5f)
            {
                Path p;
                p.addRoundedRectangle (Rectangle<float> (jmin (x0, x), slot.getY(), std::abs (x - x0), slot.getHeight()), 2.0f);
                ds::alu::fillGlow (g, p, fill, 2.5f);
            }
            const auto cap = Rectangle<float> ((float) ds::aluMetrics::miniCapW, 16.0f).withCentre ({ x, cy });
            ds::alu::drawRaised (g, cap, 3.0f, t, isMouseOverOrDragging() ? ds::alu::State::hover : ds::alu::State::normal);
            g.setColour (t.pointer);
            g.fillRoundedRectangle (cap.getCentreX() - 1.0f, cap.getY() + 3.0f, 2.0f, cap.getHeight() - 6.0f, 1.0f);
        }

        void mouseEnter (const MouseEvent&) override { repaint(); }
        void mouseExit (const MouseEvent&) override  { repaint(); }

    protected:
        float posOf (const MouseEvent& e) const override { return e.position.x; }
        float travel() const override { return (float) getWidth() - (float) ds::aluMetrics::miniCapW; }

    private:
        Colour fill;
        Style style;
    };
}
