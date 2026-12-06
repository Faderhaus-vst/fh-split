#include "RackStyle.h"
#include "RackFonts.h"

namespace rack
{
    using namespace juce;

    namespace
    {
        Colour rgba (int r, int g, int b, float a) { return Colour ((uint8) r, (uint8) g, (uint8) b, a); }
        Colour white (float a) { return Colours::white.withAlpha (a); }
        Colour black (float a) { return Colours::black.withAlpha (a); }

        Path rounded (Rectangle<float> r, float radius)
        {
            Path p;
            p.addRoundedRectangle (r, radius);
            return p;
        }

        /** Farbverlauf mit mehreren Stopps zwischen zwei Punkten. */
        ColourGradient linear (Point<float> a, Point<float> b, std::initializer_list<std::pair<double, Colour>> stops)
        {
            ColourGradient grad;
            grad.point1 = a;
            grad.point2 = b;
            grad.isRadial = false;
            for (auto& s : stops)
                grad.addColour (s.first, s.second);
            return grad;
        }

        ColourGradient vertical (Rectangle<float> r, std::initializer_list<std::pair<double, Colour>> stops)
        {
            return linear (r.getTopLeft(), r.getBottomLeft(), stops);
        }

        ColourGradient horizontal (Rectangle<float> r, std::initializer_list<std::pair<double, Colour>> stops)
        {
            return linear (r.getTopLeft(), r.getTopRight(), stops);
        }

        void fill (Graphics& g, const Path& p, const ColourGradient& grad)
        {
            g.setGradientFill (grad);
            g.fillPath (p);
        }

        /** Elliptischer radialer Verlauf: Mittelpunkt c, Radien rx/ry. */
        void fillRadial (Graphics& g, const Path& p, Point<float> c, float rx, float ry,
                         std::initializer_list<std::pair<double, Colour>> stops)
        {
            ColourGradient grad;
            grad.isRadial = true;
            grad.point1 = { 0.0f, 0.0f };
            grad.point2 = { 1.0f, 0.0f };
            for (auto& s : stops)
                grad.addColour (s.first, s.second);
            FillType ft = FillType (grad).transformed (AffineTransform::scale (rx, ry).translated (c));
            g.setFillType (ft);
            g.fillPath (p);
        }

        /** Innenkante (box-shadow inset ohne Unschärfe): Streifen am Rand innerhalb der Form. */
        void insetEdges (Graphics& g, const Path& shape, Rectangle<float> r, float top, Colour topC, float bottom, Colour bottomC,
                         float left = 0.0f, Colour leftC = {}, float right = 0.0f, Colour rightC = {})
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            if (top > 0.0f)    { g.setColour (topC);    g.fillRect (r.withHeight (top)); }
            if (bottom > 0.0f) { g.setColour (bottomC); g.fillRect (r.withTop (r.getBottom() - bottom)); }
            if (left > 0.0f)   { g.setColour (leftC);   g.fillRect (r.withWidth (left)); }
            if (right > 0.0f)  { g.setColour (rightC);  g.fillRect (r.withLeft (r.getRight() - right)); }
        }

        /** Unscharfer Innenschatten (box-shadow inset 0 dy blur). */
        void innerShadow (Graphics& g, const Path& shape, Colour c, float dy, float blur)
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            Path ring;
            ring.addRectangle (shape.getBounds().expanded (blur * 3.0f + std::abs (dy)));
            ring.addPath (shape);
            ring.setUsingNonZeroWinding (false);
            DropShadow (c, jmax (1, roundToInt (blur)), { 0, roundToInt (dy) }).drawForPath (g, ring);
            if (blur < 1.5f)
            {
                g.setColour (c);
                g.fillPath (ring, AffineTransform::translation (0.0f, dy));
            }
        }

        /** Ring außen um die Form (box-shadow 0 0 0 w). */
        void ring (Graphics& g, Rectangle<float> r, float radius, float w, Colour c, float dx = 0.0f, float dy = 0.0f)
        {
            g.setColour (c);
            g.fillRoundedRectangle (r.expanded (w).translated (dx, dy), radius + w);
        }

        Typeface::Ptr typeface (Face f)
        {
            static Typeface::Ptr faces[4] = {
                Typeface::createSystemTypefaceFor (RackFonts::BarlowCondensedSemiBold_ttf, (size_t) RackFonts::BarlowCondensedSemiBold_ttfSize),
                Typeface::createSystemTypefaceFor (RackFonts::BarlowCondensedBold_ttf, (size_t) RackFonts::BarlowCondensedBold_ttfSize),
                Typeface::createSystemTypefaceFor (RackFonts::BarlowMedium_ttf, (size_t) RackFonts::BarlowMedium_ttfSize),
                Typeface::createSystemTypefaceFor (RackFonts::ShareTechMonoRegular_ttf, (size_t) RackFonts::ShareTechMonoRegular_ttfSize),
            };
            return faces[(int) f];
        }
    }

    //==============================================================================
    Colour bandColour (int band, int numBands)
    {
        const uint32 c[] = { 0xff4aa8ff, 0xff5bd46b, 0xfff5a524, 0xffff6b5a };   // Schema §7d: Tief, Mitte, Hoch
        if (numBands == 2)
            return Colour (band == 0 ? c[0] : c[2]);
        return Colour (c[jlimit (0, 3, band)]);
    }

    Font font (Face f, float size, float letterSpacing)
    {
        Font fnt (FontOptions (typeface (f)).withPointHeight (size));
        if (letterSpacing != 0.0f)
            fnt.setExtraKerningFactor (letterSpacing * size / jmax (1.0f, fnt.getHeight()));
        return fnt;
    }

    void text (Graphics& g, const String& s, Rectangle<float> r, Justification j, Colour c, Colour shadow, float dy)
    {
        if (! shadow.isTransparent() && dy != 0.0f)
        {
            g.setColour (shadow);
            g.drawText (s, r.translated (0.0f, dy), j, false);
        }
        g.setColour (c);
        g.drawText (s, r, j, false);
    }

    void lbl (Graphics& g, const String& s, Rectangle<float> r, Justification j, float size)
    {
        g.setFont (font (Face::condSemi, size, 0.12f));
        text (g, s.toUpperCase(), r, j, col::label, black (0.75f), -1.0f);
    }

    void eng (Graphics& g, const String& s, Rectangle<float> r, Justification j, float size, Colour c)
    {
        g.setFont (font (Face::condSemi, size, 0.14f));
        text (g, s.toUpperCase(), r, j, c, white (0.6f), 1.0f);
    }

    //==============================================================================
    void dropShadow (Graphics& g, Rectangle<float> r, float radius, Colour c, float dy, float blur, float spread)
    {
        DropShadow (c, jmax (1, roundToInt (blur)), { 0, roundToInt (dy) }).drawForPath (g, rounded (r.expanded (spread), radius));
    }

    void drawRails (Graphics& g, Rectangle<float> area)
    {
        // Hintergrund: radial-gradient(ellipse at 50% 40%, #17191c, #08090a 78%)
        {
            Path all;
            all.addRectangle (area);
            const auto c = Point<float> (area.getCentreX(), area.getY() + area.getHeight() * 0.4f);
            fillRadial (g, all, c, area.getWidth() * 0.5f * 1.414f / 0.78f, area.getHeight() * 0.6f * 1.414f / 0.78f,
                        { { 0.0, Colour (0xff17191c) }, { 0.78 * 0.78, Colour (0xff08090a) }, { 1.0, Colour (0xff08090a) } });
        }

        for (const float x : { area.getX(), area.getRight() - 22.0f })
        {
            const Rectangle<float> rail (x, area.getY(), 22.0f, area.getHeight());
            g.setColour (black (0.8f));
            g.fillRect (rail.expanded (2.0f, 0.0f).withTrimmedLeft (x > area.getX() ? 0.0f : 4.0f));
            g.setGradientFill (horizontal (rail, { { 0.0, Colour (0xff26292d) }, { 0.22, Colour (0xff5f6369) }, { 0.42, Colour (0xff8f949a) },
                                                   { 0.64, Colour (0xff62666c) }, { 1.0, Colour (0xff2a2d31) } }));
            g.fillRect (rail);
            g.setColour (black (0.6f));
            g.drawRect (rail, 1.0f);

            // Lochreihe
            const float hx = x + 8.0f;
            for (float y = area.getY(); y < area.getBottom(); y += 22.0f)
            {
                g.setColour (Colours::black);
                g.fillRect (hx, y + 10.0f, 6.0f, 2.0f);
                g.setColour (Colour (0xff0a0b0c));
                g.fillRect (hx, y + 12.0f, 6.0f, 5.0f);
                g.setColour (white (0.35f));
                g.fillRect (hx, y + 17.0f, 6.0f, 1.0f);
            }
        }
    }

    void drawAlu (Graphics& g, Rectangle<float> r, bool dialog)
    {
        const float rad = 4.0f;
        const auto shape = rounded (r, rad);

        if (dialog)
        {
            DropShadow (black (0.8f), 70, { 0, 30 }).drawForPath (g, shape);
            ring (g, r, rad, 1.0f, Colours::black);
        }
        else
        {
            DropShadow (black (0.75f), 18, { 0, 9 }).drawForPath (g, shape);
            DropShadow (black (0.6f), 4, { 0, 2 }).drawForPath (g, shape);
            g.setColour (Colours::black);
            g.fillPath (shape, AffineTransform::translation (0.0f, 1.0f));
        }

        fill (g, shape, vertical (r, { { 0.0, Colour (0xffd6d9dd) }, { 0.55, Colour (0xffbcc0c5) }, { 1.0, Colour (0xffa8acb1) } }));

        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);

            // gebürstet: feine senkrechte Linien (Periode 7 px) und gröbere (92 px)
            for (float x = r.getX(); x < r.getRight(); x += 7.0f)
            {
                g.setColour (white (0.09f));  g.fillRect (x, r.getY(), 1.0f, r.getHeight());
                g.setColour (black (0.045f)); g.fillRect (x + 1.0f, r.getY(), 1.0f, r.getHeight());
                g.setColour (black (0.025f)); g.fillRect (x + 3.0f, r.getY(), 2.0f, r.getHeight());
            }
            for (float x = r.getX(); x < r.getRight(); x += 92.0f)
            {
                g.setColour (black (0.03f)); g.fillRect (x + 37.0f, r.getY(), 1.0f, r.getHeight());
                g.setColour (white (0.06f)); g.fillRect (x + 91.0f, r.getY(), 1.0f, r.getHeight());
            }

            g.setGradientFill (horizontal (r, { { 0.0, black (0.07f) }, { 0.28, white (0.1f) }, { 0.52, black (0.04f) },
                                                { 0.78, white (0.12f) }, { 1.0, black (0.09f) } }));
            g.fillRect (r);
            g.setGradientFill (vertical (r, { { 0.0, white (0.35f) }, { 0.16, white (0.0f) }, { 0.82, black (0.0f) }, { 1.0, black (0.14f) } }));
            g.fillRect (r);
        }

        insetEdges (g, shape, r, 2.0f, white (0.85f), 3.0f, black (0.3f), 2.0f, white (0.35f), 2.0f, black (0.16f));
    }

    void drawSteel (Graphics& g, Rectangle<float> r)
    {
        const float rad = 4.0f;
        const auto shape = rounded (r, rad);
        DropShadow (black (0.75f), 18, { 0, 9 }).drawForPath (g, shape);
        g.setColour (Colours::black);
        g.fillPath (shape, AffineTransform::translation (0.0f, 1.0f));

        fill (g, shape, vertical (r, { { 0.0, Colour (0xff313439) }, { 1.0, Colour (0xff1c1e21) } }));
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            // Kreuzschraffur ±45°, Periode 4 px (quer gemessen)
            const float step = 4.0f * 1.41421f;
            const float span = r.getWidth() + r.getHeight();
            for (float d = -r.getHeight(); d < span; d += step)
            {
                for (int dir = 0; dir < 2; ++dir)
                {
                    const float x0 = r.getX() + d;
                    Line<float> a = dir == 0 ? Line<float> (x0, r.getBottom(), x0 + r.getHeight(), r.getY())
                                             : Line<float> (x0, r.getY(), x0 + r.getHeight(), r.getBottom());
                    g.setColour (white (0.014f));
                    g.drawLine (a, 2.0f);
                    g.setColour (black (0.035f));
                    g.drawLine (Line<float> (a.getStart().translated (2.83f, 0.0f), a.getEnd().translated (2.83f, 0.0f)), 2.0f);
                }
            }
            g.setGradientFill (vertical (r, { { 0.0, white (0.08f) }, { 0.1, white (0.0f) }, { 0.9, black (0.0f) }, { 1.0, black (0.3f) } }));
            g.fillRect (r);
        }
        insetEdges (g, shape, r, 1.0f, white (0.2f), 2.0f, black (0.7f), 1.0f, white (0.07f));
    }

    void drawChassisWell (Graphics& g, Rectangle<float> r)
    {
        const float rad = 3.0f;
        const auto shape = rounded (r, rad);
        g.setColour (black (0.6f));
        g.fillRoundedRectangle (r.translated (0.0f, -1.0f), rad);
        g.setColour (white (0.1f));
        g.fillRoundedRectangle (r.translated (0.0f, 1.0f), rad);

        fill (g, shape, vertical (r, { { 0.0, Colour (0xff050606) }, { 1.0, Colour (0xff0c0d0f) } }));
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            g.setColour (white (0.012f));
            for (float x = r.getX(); x < r.getRight(); x += 4.0f)
                g.fillRect (x, r.getY(), 1.0f, r.getHeight());
        }
        innerShadow (g, shape, black (0.95f), 6.0f, 16.0f);
        insetEdges (g, shape, r, 1.0f, Colours::black, 1.0f, white (0.04f), 1.0f, Colours::black, 1.0f, Colours::black);
    }

    void drawModule (Graphics& g, Rectangle<float> r)
    {
        const float rad = 4.0f;
        const auto shape = rounded (r, rad);
        DropShadow (black (0.9f), 16, { 0, 12 }).drawForPath (g, rounded (r.reduced (4.0f, 4.0f).withTrimmedTop (-4.0f), rad));
        DropShadow (black (0.7f), 3, { 0, 2 }).drawForPath (g, shape);
        ring (g, r, rad, 1.0f, Colour (0xff040405));

        fill (g, shape, horizontal (r, { { 0.0, Colour (0xff2b2d31) }, { 1.0, Colour (0xff222427) } }));
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            for (float y = r.getY(); y < r.getBottom(); y += 3.0f)
            {
                g.setColour (white (0.024f)); g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
                g.setColour (black (0.04f));  g.fillRect (r.getX(), y + 2.0f, r.getWidth(), 1.0f);
            }
            g.setGradientFill (vertical (r, { { 0.0, white (0.08f) }, { 0.07, white (0.0f) }, { 0.93, black (0.0f) }, { 1.0, black (0.28f) } }));
            g.fillRect (r);
            g.setGradientFill (horizontal (r, { { 0.0, white (0.05f) }, { 0.05, white (0.0f) }, { 0.95, black (0.0f) }, { 1.0, black (0.24f) } }));
            g.fillRect (r);
        }
        insetEdges (g, shape, r, 1.0f, white (0.16f), 2.0f, black (0.65f), 1.0f, white (0.06f), 1.0f, black (0.5f));
    }

    void drawScreen (Graphics& g, Rectangle<float> r)
    {
        const float rad = 4.0f;
        // Rahmen: 3 px #16181b, 1 px schwarz .65, unten Lichtkante
        ring (g, r, rad, 4.0f, white (0.55f), 0.0f, 1.0f);
        ring (g, r, rad, 4.0f, black (0.65f));
        ring (g, r, rad, 3.0f, Colour (0xff16181b));

        const auto shape = rounded (r, rad);
        fillRadial (g, shape, { r.getCentreX(), r.getY() }, r.getWidth() * 0.6f * 1.2f, r.getHeight() * 1.0f * 1.1f,
                    { { 0.0, Colour (0xff101416) }, { 1.0, Colour (0xff050607) } });
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (shape);
            g.setColour (white (0.014f));
            for (float y = r.getY(); y < r.getBottom(); y += 3.0f)
                g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
            for (float x = r.getX(); x < r.getRight(); x += 3.0f)
                g.fillRect (x, r.getY(), 1.0f, r.getHeight());
        }
    }

    void drawGlass (Graphics& g, Rectangle<float> r)
    {
        const float rad = 4.0f;
        const auto shape = rounded (r, rad);
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (shape);

        // 165°: von oben links schräg nach unten, harte Kante bei 33 %
        const float a = degreesToRadians (165.0f);
        const Point<float> dir (std::sin (a), -std::cos (a));
        const float len = std::abs (r.getWidth() * dir.x) + std::abs (r.getHeight() * dir.y);
        const auto c = r.getCentre();
        g.setGradientFill (linear (c - dir * (len * 0.5f), c + dir * (len * 0.5f),
                                   { { 0.0, white (0.1f) }, { 0.32, white (0.035f) }, { 0.33, white (0.0f) }, { 1.0, white (0.0f) } }));
        g.fillRect (r);

        fillRadial (g, shape, { r.getCentreX(), r.getY() + r.getHeight() * 1.2f }, r.getWidth() * 0.7f * 1.2f, r.getHeight() * 0.9f * 1.2f,
                    { { 0.0, black (0.35f) }, { 0.6, black (0.0f) }, { 1.0, black (0.0f) } });
        innerShadow (g, shape, black (0.7f), 0.0f, 18.0f);
        insetEdges (g, shape, r, 1.0f, Colours::black, 1.0f, Colours::black, 1.0f, Colours::black, 1.0f, Colours::black);
        innerShadow (g, shape, black (0.95f), 3.0f, 14.0f);
    }

    void drawScrew (Graphics& g, Point<float> c, float d)
    {
        const auto r = Rectangle<float> (d, d).withCentre (c);
        DropShadow (black (0.65f), 3, { 0, 2 }).drawForPath (g, [&] { Path p; p.addEllipse (r); return p; }());
        g.setColour (white (0.16f));
        g.fillEllipse (r.expanded (3.0f));
        g.setColour (black (0.3f));
        g.fillEllipse (r.expanded (2.0f));

        Path p;
        p.addEllipse (r);
        fillRadial (g, p, { r.getX() + d * 0.36f, r.getY() + d * 0.30f }, d * 0.85f, d * 0.85f,
                    { { 0.0, Colours::white }, { 0.2, Colour (0xffd9dce0) }, { 0.6, Colour (0xff959a9f) }, { 1.0, Colour (0xff4b4f54) } });
        innerShadow (g, p, black (0.4f), -1.0f, 1.0f);

        const float w = d >= 12.0f ? 8.0f : 6.0f, h = d >= 12.0f ? 2.0f : 1.5f;
        for (const float deg : { 28.0f, 118.0f })
        {
            Path slot;
            slot.addRoundedRectangle (-w * 0.5f, -h * 0.5f, w, h, h * 0.5f);
            const auto t = AffineTransform::rotation (degreesToRadians (deg)).translated (c);
            g.setColour (white (0.5f));
            g.fillPath (slot, t.translated (0.0f, 1.0f));
            g.setColour (Colour (0xff3a3d41));
            g.fillPath (slot, t);
        }
    }

    void drawInsertWell (Graphics& g, Rectangle<float> r)
    {
        const float rad = 3.0f;
        g.setColour (white (0.07f));
        g.fillRoundedRectangle (r.translated (0.0f, 1.0f), rad);
        const auto shape = rounded (r, rad);
        fill (g, shape, vertical (r, { { 0.0, Colour (0xff0b0c0d) }, { 1.0, Colour (0xff111214) } }));
        innerShadow (g, shape, black (0.9f), 2.0f, 6.0f);
        g.setColour (Colours::black);
        g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f);
    }

    void drawEmptyHatch (Graphics& g, Rectangle<float> r)
    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (rounded (r, 2.0f));
        g.setColour (white (0.022f));
        const float step = 12.0f * 1.41421f;
        for (float d = -r.getHeight(); d < r.getWidth() + r.getHeight(); d += step)
        {
            Path band;
            const float x0 = r.getX() + d, w = 6.0f * 1.41421f;
            band.startNewSubPath (x0, r.getBottom());
            band.lineTo (x0 + w, r.getBottom());
            band.lineTo (x0 + w + r.getHeight(), r.getY());
            band.lineTo (x0 + r.getHeight(), r.getY());
            band.closeSubPath();
            g.fillPath (band);
        }
    }

    void drawLcd (Graphics& g, Rectangle<float> r, const String& s, float fontSize, Justification j)
    {
        const float rad = 2.0f;
        g.setColour (black (0.35f));
        g.fillRoundedRectangle (r.translated (0.0f, -1.0f), rad);
        g.setColour (white (0.14f));
        g.fillRoundedRectangle (r.translated (0.0f, 1.0f), rad);

        const auto shape = rounded (r, rad);
        g.setColour (Colour (0xff130f07));
        g.fillPath (shape);
        {
            Graphics::ScopedSaveState st (g);
            g.reduceClipRegion (shape);
            g.setColour (black (0.28f));
            for (float y = r.getY(); y < r.getBottom(); y += 2.0f)
                g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
            g.setGradientFill (vertical (r, { { 0.0, white (0.06f) }, { 0.5, white (0.0f) }, { 1.0, white (0.0f) } }));
            g.fillRect (r);
        }
        innerShadow (g, shape, black (0.95f), 1.0f, 4.0f);
        g.setColour (black (0.8f));
        g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f);

        const float pad = fontSize >= 12.0f ? 6.0f : 4.0f;
        auto tr = r.reduced (pad, 0.0f);
        g.setFont (font (Face::mono, fontSize));
        g.setColour (col::amber.withAlpha (0.16f));
        for (auto o : { Point<float> (-1.0f, 0.0f), Point<float> (1.0f, 0.0f), Point<float> (0.0f, -1.0f), Point<float> (0.0f, 1.0f) })
            g.drawText (s, tr.translated (o.x, o.y), j, false);
        g.setColour (col::amber);
        g.drawText (s, tr, j, false);
    }

    //==============================================================================
    Colour keyTextColour (KeyState s)
    {
        switch (s)
        {
            case KeyState::on:       return Colour (0xff17140d);
            case KeyState::disabled: return Colour (0xff62676d);
            case KeyState::off:      break;
        }
        return Colour (0xffcdd1d6);
    }

    void drawKey (Graphics& g, Rectangle<float> r, KeyState state, Colour c, bool hover, bool down)
    {
        const float rad = 4.0f;
        if (state == KeyState::off)
        {
            r = r.translated (0.0f, down ? 0.0f : -1.0f);
            const auto shape = rounded (r, rad);
            DropShadow (black (0.55f), 7, { 0, 5 }).drawForPath (g, shape);
            g.setColour (Colour (0xff0a0b0c));
            g.fillPath (shape, AffineTransform::translation (0.0f, down ? 1.0f : 3.0f));
            fill (g, shape, vertical (r, { { 0.0, Colour (0xff46494e) }, { 0.6, Colour (0xff2b2d31) }, { 1.0, Colour (0xff222427) } }));
            fillRadial (g, shape, { r.getCentreX(), r.getY() }, r.getWidth() * 0.6f * 1.2f, r.getHeight() * 0.9f * 1.2f,
                        { { 0.0, white (hover ? 0.24f : 0.16f) }, { 0.6, white (0.0f) }, { 1.0, white (0.0f) } });
            insetEdges (g, shape, r, 1.0f, white (0.24f), 2.0f, black (0.35f));
            g.setColour (Colour (0xff08090a));
            g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f);
        }
        else if (state == KeyState::on)
        {
            r = r.translated (0.0f, 1.0f);
            const auto shape = rounded (r, rad);
            DropShadow (c.withAlpha (0.5f), 16, {}).drawForPath (g, shape);
            DropShadow (black (0.5f), 3, { 0, 2 }).drawForPath (g, shape);
            g.setColour (Colour (0xff0a0b0c));
            g.fillPath (shape, AffineTransform::translation (0.0f, 1.0f));
            const auto lite = c.interpolatedWith (Colours::white, 0.5f);
            const auto dark = c.interpolatedWith (Colours::black, 0.38f);
            fillRadial (g, shape, { r.getCentreX(), r.getY() + r.getHeight() * 0.42f }, r.getWidth() * 0.75f * 0.8f, r.getHeight() * 0.85f * 0.8f,
                        { { 0.0, lite }, { 0.58, c }, { 1.0, dark } });
            insetEdges (g, shape, r, 1.0f, white (0.65f), 2.0f, black (0.18f));
            g.setColour (c.interpolatedWith (Colours::black, 0.6f));
            g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f);
        }
        else
        {
            const auto shape = rounded (r, rad);
            DropShadow (black (0.4f), 4, { 0, 3 }).drawForPath (g, shape);
            g.setColour (Colour (0xff0a0b0c));
            g.fillPath (shape, AffineTransform::translation (0.0f, 2.0f));
            fill (g, shape, vertical (r, { { 0.0, Colour (0xff34373a) }, { 1.0, Colour (0xff26282b) } }));
            insetEdges (g, shape, r, 1.0f, white (0.07f), 0.0f, {});
            g.setColour (Colour (0xff08090a));
            g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f);
        }
    }

    //==============================================================================
    void drawVGroove (Graphics& g, Rectangle<float> r)
    {
        const float rad = 3.0f;
        g.setColour (white (0.07f));
        g.fillRoundedRectangle (r.expanded (2.0f).translated (1.0f, 1.0f), rad + 2.0f);
        g.setColour (white (0.03f));
        g.fillRoundedRectangle (r.expanded (2.0f), rad + 2.0f);
        g.setColour (black (0.65f));
        g.fillRoundedRectangle (r.expanded (1.0f), rad + 1.0f);
        const auto shape = rounded (r, rad);
        fill (g, shape, horizontal (r, { { 0.0, Colours::black }, { 0.5, Colour (0xff0d0e0f) }, { 1.0, Colours::black } }));
        innerShadow (g, shape, Colours::black, 2.0f, 3.0f);
    }

    void drawVCap (Graphics& g, Rectangle<float> r, Colour stripe)
    {
        const float rad = 3.0f;
        const auto shape = rounded (r, rad);
        DropShadow (black (0.35f), 16, { 0, 13 }).drawForPath (g, shape);
        DropShadow (black (0.7f), 9, { 0, 7 }).drawForPath (g, shape);
        g.setColour (Colour (0xff3b3e42));
        g.fillPath (shape, AffineTransform::translation (0.0f, 2.0f));
        ring (g, r, rad, 1.0f, black (0.55f));

        fill (g, shape, vertical (r, { { 0.0, Colour (0xfffbfbfc) }, { 0.16, Colour (0xffd7dadd) }, { 0.38, Colour (0xffb3b7bb) },
                                       { 0.45, Colour (0xff2a2c2f) }, { 0.55, Colour (0xff2a2c2f) }, { 0.62, Colour (0xffb3b7bb) },
                                       { 0.84, Colour (0xffcdd0d3) }, { 1.0, Colour (0xff989ca1) } }));
        fill (g, shape, horizontal (r, { { 0.0, black (0.3f) }, { 0.18, black (0.0f) }, { 0.45, white (0.2f) }, { 0.82, black (0.0f) },
                                         { 1.0, black (0.34f) } }));
        insetEdges (g, shape, r, 1.0f, white (0.5f), 2.0f, black (0.35f));

        const auto s = Rectangle<float> (r.getX() + 5.0f, r.getY() + 11.0f, r.getWidth() - 10.0f, 2.0f);
        DropShadow (stripe, 4, {}).drawForRectangle (g, s.toNearestInt());
        g.setColour (stripe);
        g.fillRect (s);
    }

    void drawHGroove (Graphics& g, Rectangle<float> r)
    {
        const float rad = 2.0f;
        g.setColour (white (0.07f));
        g.fillRoundedRectangle (r.expanded (1.0f).translated (0.0f, 1.0f), rad + 1.0f);
        g.setColour (black (0.6f));
        g.fillRoundedRectangle (r.expanded (1.0f), rad + 1.0f);
        const auto shape = rounded (r, rad);
        fill (g, shape, vertical (r, { { 0.0, Colours::black }, { 0.5, Colour (0xff0d0e0f) }, { 1.0, Colours::black } }));
        innerShadow (g, shape, Colours::black, 2.0f, 2.0f);
    }

    void drawHCap (Graphics& g, Rectangle<float> r)
    {
        const float rad = 2.0f;
        const auto shape = rounded (r, rad);
        DropShadow (black (0.65f), 7, { 0, 5 }).drawForPath (g, shape);
        g.setColour (Colour (0xff3b3e42));
        g.fillPath (shape, AffineTransform::translation (0.0f, 2.0f));
        ring (g, r, rad, 1.0f, black (0.55f));
        fill (g, shape, horizontal (r, { { 0.0, Colour (0xfffbfbfc) }, { 0.2, Colour (0xffd7dadd) }, { 0.4, Colour (0xffb3b7bb) },
                                         { 0.45, Colour (0xff2a2c2f) }, { 0.55, Colour (0xff2a2c2f) }, { 0.6, Colour (0xffb3b7bb) },
                                         { 0.8, Colour (0xffcdd0d3) }, { 1.0, Colour (0xff989ca1) } }));
        fill (g, shape, vertical (r, { { 0.0, white (0.28f) }, { 0.4, black (0.0f) }, { 1.0, black (0.32f) } }));
        insetEdges (g, shape, r, 1.0f, white (0.55f), 0.0f, {});
    }

    void drawMeter (Graphics& g, Rectangle<float> r, float fill01)
    {
        g.setColour (white (0.07f));
        g.fillRect (r.expanded (1.0f).translated (0.0f, 1.0f));
        g.setColour (Colours::black);
        g.fillRect (r.expanded (1.0f));
        g.setColour (Colour (0xff050606));
        g.fillRect (r);

        const float h = r.getHeight();
        const float fh = jlimit (0.0f, 1.0f, fill01) * h;
        if (fh > 0.5f)
        {
            const auto f = r.withTop (r.getBottom() - fh);
            g.setGradientFill (linear (r.getBottomLeft(), r.getTopLeft(),
                                       { { 0.0, Colour (0xff33d16a) }, { 88.0 / 132.0, Colour (0xff33d16a) },
                                         { 108.0 / 132.0, Colour (0xfff2d03c) }, { 1.0, Colour (0xffff4a3d) } }));
            g.fillRect (f);
        }
        g.setGradientFill (horizontal (r, { { 0.0, white (0.16f) }, { 0.55, white (0.0f) }, { 1.0, black (0.25f) } }));
        g.fillRect (r);
        g.setColour (Colour (0xff050606));
        for (float y = r.getBottom() - 4.0f; y > r.getY(); y -= 4.0f)
            g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
        {
            Graphics::ScopedSaveState s (g);
            Path p;
            p.addRectangle (r);
            innerShadow (g, p, Colours::black, 1.0f, 3.0f);
        }
    }

    void drawLed (Graphics& g, Rectangle<float> r, Colour c, bool on, Colour offColour)
    {
        if (on)
        {
            Path p;
            p.addEllipse (r);
            DropShadow (c, 7, {}).drawForPath (g, p);
            fillRadial (g, p, { r.getX() + r.getWidth() * 0.4f, r.getY() + r.getHeight() * 0.35f }, r.getWidth() * 0.75f, r.getHeight() * 0.75f,
                        { { 0.0, c.interpolatedWith (Colours::white, 0.7f) }, { 0.55, c }, { 1.0, c.interpolatedWith (Colours::black, 0.45f) } });
        }
        else
        {
            Path p;
            p.addEllipse (r);
            g.setColour (offColour);
            g.fillPath (p);
            innerShadow (g, p, black (0.6f), 1.0f, 1.0f);
        }
    }

    //==============================================================================
    void drawGlyph (Graphics& g, Glyph glyph, Rectangle<float> r, Colour c, float sw)
    {
        Path p;
        bool filled = false;
        float vbW = 24.0f, vbH = 24.0f;
        switch (glyph)
        {
            case Glyph::power:
                p.startNewSubPath (12.0f, 3.0f);
                p.lineTo (12.0f, 11.0f);
                p.addCentredArc (12.0f, 12.61f, 8.0f, 8.0f, 0.0f, degreesToRadians (45.4f), degreesToRadians (314.6f), true);
                break;
            case Glyph::gear:
            {
                // Zahnrad: Ring mit 8 Zähnen und Nabe
                for (int i = 0; i < 8; ++i)
                {
                    const float a = MathConstants<float>::twoPi * (float) i / 8.0f;
                    p.startNewSubPath (12.0f + 7.0f * std::sin (a), 12.0f - 7.0f * std::cos (a));
                    p.lineTo (12.0f + 10.0f * std::sin (a), 12.0f - 10.0f * std::cos (a));
                }
                p.addEllipse (5.0f, 5.0f, 14.0f, 14.0f);
                p.addEllipse (9.0f, 9.0f, 6.0f, 6.0f);
                break;
            }
            case Glyph::window:
                p.addRoundedRectangle (3.0f, 4.0f, 18.0f, 16.0f, 1.5f);
                p.startNewSubPath (3.0f, 9.0f);
                p.lineTo (21.0f, 9.0f);
                break;
            case Glyph::close:
                p.startNewSubPath (5.0f, 5.0f);  p.lineTo (19.0f, 19.0f);
                p.startNewSubPath (19.0f, 5.0f); p.lineTo (5.0f, 19.0f);
                break;
            case Glyph::plus:
                p.startNewSubPath (12.0f, 5.0f); p.lineTo (12.0f, 19.0f);
                p.startNewSubPath (5.0f, 12.0f); p.lineTo (19.0f, 12.0f);
                break;
            case Glyph::search:
                p.addEllipse (4.5f, 4.5f, 13.0f, 13.0f);
                p.startNewSubPath (16.0f, 16.0f);
                p.lineTo (20.5f, 20.5f);
                break;
            case Glyph::refresh:
                p.addCentredArc (12.0f, 11.0f, 8.0f, 8.0f, 0.0f, degreesToRadians (90.0f), degreesToRadians (-225.0f), true);
                p.startNewSubPath (20.0f, 4.0f);
                p.lineTo (20.0f, 11.0f);
                p.lineTo (13.0f, 11.0f);
                break;
            case Glyph::info:
                p.addEllipse (3.0f, 3.0f, 18.0f, 18.0f);
                p.startNewSubPath (12.0f, 11.0f); p.lineTo (12.0f, 17.0f);
                p.startNewSubPath (12.0f, 7.5f);  p.lineTo (12.0f, 8.0f);
                break;
            case Glyph::star:
            case Glyph::starFilled:
            {
                const float pts[] = { 12, 3.5f, 14.6f, 8.8f, 20.4f, 9.6f, 16.2f, 13.7f, 17.2f, 19.5f, 12, 16.8f, 6.8f, 19.5f, 7.8f, 13.7f, 3.6f, 9.6f, 9.4f, 8.8f };
                p.startNewSubPath (pts[0], pts[1]);
                for (int i = 2; i < 20; i += 2)
                    p.lineTo (pts[i], pts[i + 1]);
                p.closeSubPath();
                filled = glyph == Glyph::starFilled;
                break;
            }
            case Glyph::grip:
                vbW = 6.0f; vbH = 12.0f;
                for (float y : { 2.0f, 6.0f, 10.0f })
                    for (float x : { 1.2f, 4.8f })
                        p.addEllipse (x - 1.0f, y - 1.0f, 2.0f, 2.0f);
                g.setColour (c);
                g.fillPath (p, AffineTransform::scale (r.getWidth() / vbW, r.getHeight() / vbH).translated (r.getPosition()));
                return;
            case Glyph::arrow:
                vbW = 44.0f; vbH = 10.0f;
                p.startNewSubPath (1.0f, 5.0f);  p.lineTo (41.0f, 5.0f);
                p.startNewSubPath (37.0f, 1.0f); p.lineTo (41.0f, 5.0f); p.lineTo (37.0f, 9.0f);
                break;
        }

        const auto t = AffineTransform::scale (r.getWidth() / vbW, r.getHeight() / vbH).translated (r.getPosition());
        if (filled)
        {
            g.setColour (c);
            g.fillPath (p, t);
        }
        g.setColour (c);
        g.strokePath (p, PathStrokeType (sw, PathStrokeType::curved, PathStrokeType::rounded), t);
    }

    Image cache (int w, int h, float scale, const std::function<void (Graphics&)>& paint)
    {
        Image img (Image::ARGB, jmax (1, roundToInt ((float) w * scale)), jmax (1, roundToInt ((float) h * scale)), true, SoftwareImageType());
        Graphics g (img);
        g.addTransform (AffineTransform::scale (scale));
        paint (g);
        return img;
    }
}
