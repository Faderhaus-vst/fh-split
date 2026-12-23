#include "RackEditor.h"
#include "RackControls.h"
#include "AluTheme.h"
#include "FhSmooth.h"

/*  FH Split – Oberfläche „Effekt-Rack“

      Einheit 1 (Alu, oben)      Name, Aufteilung/Bänder/Phase bzw. Empfindlichkeit, Anzeige mit Trennfrequenzen,
                                 Bypass-Schalter, Latenz
      Einheit 2 (Stahl-Chassis)  2–4 Bandmodule: S/M/B/Δ, Insert-Schacht mit Plugin-Slots, Gain-Fader, Pegel, Pan/Breite/Mix
      Dialog „Plugin laden“      über dem abgedunkelten Rack

    Alles wird in Koordinaten der Grundgröße 1180 × 704 gezeichnet; der Editor skaliert die ganze Ansicht. Statische
    Flächen (Rack, Alu, Stahl, Modulkörper, Dialograhmen) liegen pro Größe einmal als Bild im Speicher.
    Texte kommen aus dem Wörterbuch (Source/Strings.cpp, pb::tr); beim Sprachwechsel wird alles neu gezeichnet. */

namespace splitrack
{
    using namespace juce;
    using namespace rack;

    constexpr int baseW = 1180, baseH = 704;

    /** Zählt Sprachwechsel - Teil des Schlüssels der gecachten Flächen mit Text. */
    int languageStamp() { return pb::i18n::current() == pb::Language::german ? 1 : 0; }

    float textWidth (const Font& f, const String& s) { return GlyphArrangement::getStringWidth (f, s); }

    /** LCD (.lcd.sm), rechtsbündig an 'right' bzw. mittig um 'centreX'. */
    void lcdSmall (Graphics& g, float x, float y, const String& s, bool centred)
    {
        const float w = std::ceil (textWidth (font (Face::mono, 11.0f), s)) + 8.0f;
        drawLcd (g, Rectangle<float> (centred ? x - w * 0.5f : x - w, y, w, 14.0f), s, 11.0f);
    }

    String fShort (float f)
    {
        if (f >= 1000.0f)
        {
            const float k = f / 1000.0f;
            return std::abs (k - std::round (k)) < 0.05f ? String (roundToInt (k)) + "k" : String (k, 1) + "k";
        }
        return String (roundToInt (f));
    }

    String fLong (float f)
    {
        return f >= 1000.0f ? String (f / 1000.0f, 2) + " kHz" : String (roundToInt (f)) + " Hz";
    }

    /** Statisches Bild, das bei Größen- oder Skalenwechsel neu gezeichnet wird. */
    struct Cached
    {
        Image image;
        float scale = 0.0f;
        int w = 0, h = 0, key = -1;

        void draw (Graphics& g, Rectangle<float> area, int stateKey, const std::function<void (Graphics&)>& painter, float margin = 0.0f)
        {
            const float s = jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
            const int iw = (int) std::ceil (area.getWidth() + 2.0f * margin), ih = (int) std::ceil (area.getHeight() + 2.0f * margin);
            if (! image.isValid() || std::abs (s - scale) > 0.01f || iw != w || ih != h || key != stateKey)
            {
                scale = s;
                w = iw;
                h = ih;
                key = stateKey;
                image = cache (iw, ih, s, [&] (Graphics& ig)
                {
                    ig.addTransform (AffineTransform::translation (margin, margin));
                    painter (ig);
                });
            }
            g.drawImageTransformed (image, AffineTransform::scale (1.0f / scale).translated (area.getX() - margin, area.getY() - margin));
        }
    };

    //==============================================================================
    /** Anzeige: Spektrum mit farbigen Bandflächen, ziehbare Trennlinien mit Frequenz-Pille, log. Skala.
        Bei M/S, L/R und T/S zwei Spuren mit dem Pegelverlauf der Bänder. 548 × 184. */
    class SpectrumDisplay : public Component, public SettableTooltipClient
    {
    public:
        explicit SpectrumDisplay (SplitProcessor& p) : proc (p)
        {
            for (auto& h : history)
                h.fill (0.0f);
        }

        void pushLevels (const std::array<float, split::maxBands>& pre)
        {
            for (size_t b = 0; b < history.size(); ++b)
            {
                std::move (history[b].begin() + 1, history[b].end(), history[b].begin());
                history[b].back() = pre[b];
            }
        }

        void paint (Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            drawScreen (g, area);

            Graphics::ScopedSaveState clip (g);
            g.reduceClipRegion ([&] { Path p; p.addRoundedRectangle (area, 4.0f); return p; }());

            const auto s = proc.splitSettings();
            const int n = split::activeBands (s.mode, s.numBands);
            const bool freq = s.mode == split::Mode::frequency;

            if (freq)
            {
                const auto cuts = currentCuts();
                for (int b = 0; b < n; ++b)
                {
                    const float x0 = b == 0 ? 0.0f : xFor (cuts[(size_t) b - 1]);
                    const float x1 = b == n - 1 ? plotW : xFor (cuts[(size_t) b]);
                    const auto c = bandColour (b, n);
                    g.setColour (c.withAlpha (0x1c / 255.0f));
                    g.fillRect (Rectangle<float> (x0, 0.0f, x1 - x0, plotH));
                    g.setFont (font (Face::mono, 11.0f, 0.08f));
                    g.setColour (c);
                    g.drawText (split::bandName (s.mode, n, b).toUpperCase(), Rectangle<float> (x0 + 8.0f, 7.0f, jmax (0.0f, x1 - x0 - 10.0f), 12.0f),
                                Justification::centredLeft, false);
                }

                g.setColour (Colours::white.withAlpha (0.05f));
                for (const float y : { 40.0f, 80.0f, 120.0f })
                    g.fillRect (0.0f, y, plotW, 1.0f);
                for (const float hz : scaleHz)
                    g.fillRect (xFor (hz), 0.0f, 1.0f, plotH);

                // Spektrum (Ausgang)
                {
                    Path line, area2;
                    const double sr = sampleRate();
                    std::vector<float> ys, scratch;
                    for (float x = 0.0f; x <= plotW + 0.1f; x += 2.0f)
                    {
                        const double hz = hzFor (x);
                        const float db = proc.engine.analyzer.levelDb (Analyzer::output, hz, hz * 0.1, sr) + 4.5f * (float) std::log2 (hz / 1000.0);
                        ys.push_back (jmap (jlimit (-78.0f, 0.0f, db), -78.0f, 0.0f, plotH, 12.0f));
                    }
                    pb::smooth::gaussian (ys, 3.0f, scratch);
                    std::vector<Point<float>> pts;
                    for (size_t i = 0; i < ys.size(); ++i)
                        pts.push_back ({ 2.0f * (float) i, ys[i] });
                    pb::smooth::addCurve (line, pts);
                    area2.startNewSubPath (0.0f, plotH);
                    pb::smooth::addCurve (area2, pts, false);
                    area2.lineTo (plotW, plotH);
                    area2.closeSubPath();
                    g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.22f), 0.0f, 0.0f, Colours::white.withAlpha (0.02f), 0.0f, plotH, false));
                    g.fillPath (area2);
                    g.setColour (Colour (0xfff2f4f6).withAlpha (0.7f));
                    g.strokePath (line, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
                }

                // Trennlinien + Pillen
                for (int k = 0; k < n - 1; ++k)
                {
                    const float x = xFor (cuts[(size_t) k]);
                    const bool hot = k == dragging || k == hover;
                    const auto lineR = Rectangle<float> (x - 1.0f, 0.0f, 2.0f, plotH);
                    DropShadow (Colours::white.withAlpha (0.3f), 6, {}).drawForRectangle (g, lineR.toNearestInt());
                    g.setColour (Colours::white.withAlpha (0.85f));
                    g.fillRect (lineR);

                    const auto pill = pillRect (x);
                    DropShadow (Colours::black.withAlpha (0.8f), 6, { 0, 2 }).drawForPath (g, [&] { Path p; p.addRoundedRectangle (pill, 11.0f); return p; }());
                    g.setColour (Colour (0xff101214));
                    g.fillRoundedRectangle (pill, 11.0f);
                    g.setColour (hot ? col::amber : Colours::white.withAlpha (0.85f));
                    g.drawRoundedRectangle (pill.reduced (0.5f), 10.5f, 1.0f);
                    g.setFont (font (Face::mono, 11.0f));
                    g.setColour (hot ? col::amber : Colour (0xfff2f4f6));
                    g.drawText (fLong (cuts[(size_t) k]), pill, Justification::centred, false);
                }

                // Skala
                auto strip = Rectangle<float> (0.0f, plotH, plotW, area.getHeight() - plotH);
                g.setColour (Colour (0xff0a0c0d));
                g.fillRect (strip);
                g.setColour (Colour (0xff1d2023));
                g.fillRect (strip.withHeight (1.0f));
                g.setFont (font (Face::mono, 10.0f));
                g.setColour (Colour (0xff8d9399));
                for (const float hz : scaleHz)
                    g.drawText (hz >= 1000.0f ? String (roundToInt (hz / 1000.0f)) + "k" : String (roundToInt (hz)),
                                Rectangle<float> (xFor (hz) - 15.0f, plotH + 6.0f, 30.0f, 12.0f), Justification::centred, false);
            }
            else
            {
                for (int b = 0; b < 2; ++b)
                {
                    const auto c = bandColour (b, 2);
                    const auto lane = Rectangle<float> (0.0f, (float) b * 80.0f, plotW, 80.0f);
                    g.setColour (c.withAlpha (0x14 / 255.0f));
                    g.fillRect (lane);
                    g.setColour (Colours::white.withAlpha (0.06f));
                    g.fillRect (lane.withTop (lane.getBottom() - 1.0f));

                    Path env, half;   // obere Hälfte als weiche Kurve, unten gespiegelt
                    const auto& h = history[(size_t) b];
                    const int count = (int) h.size();
                    const float mid = lane.getY() + 40.0f;
                    std::vector<Point<float>> pts;
                    for (int i = 0; i < count; ++i)
                        pts.push_back ({ (float) i * 4.0f, mid - 1.0f - 31.0f * level01 (h[(size_t) i]) });
                    pb::smooth::addCurve (half, pts);
                    env = half;
                    env.addPath (half, AffineTransform::verticalFlip (2.0f * mid));
                    half.lineTo (pts.back().x, mid);
                    half.lineTo (0.0f, mid);
                    half.closeSubPath();
                    half.addPath (Path (half), AffineTransform::verticalFlip (2.0f * mid));
                    g.setColour (c.withAlpha (0.35f));
                    g.fillPath (half);
                    g.setColour (c);
                    g.strokePath (env, PathStrokeType (1.0f));

                    g.setFont (font (Face::mono, 11.0f, 0.08f));
                    g.drawText (split::bandName (s.mode, 2, b).toUpperCase(), Rectangle<float> (8.0f, lane.getY() + 7.0f, 200.0f, 12.0f),
                                Justification::centredLeft, false);
                }
                auto strip = Rectangle<float> (0.0f, plotH, plotW, area.getHeight() - plotH);
                g.setColour (Colour (0xff0a0c0d));
                g.fillRect (strip);
                g.setColour (Colour (0xff1d2023));
                g.fillRect (strip.withHeight (1.0f));
                g.setFont (font (Face::mono, 10.0f, 0.08f));
                g.setColour (Colour (0xff8d9399));
                g.drawText (pb::tr ("display.noCrossover", pb::tr (split::modeKeys()[(int) s.mode]).toUpperCase()), strip.reduced (10.0f, 0.0f),
                            Justification::centredLeft, false);
            }

            drawGlass (g, area);
        }

        void mouseMove (const MouseEvent& e) override
        {
            const int h = handleAt (e.position);
            if (h != hover)
            {
                hover = h;
                setMouseCursor (h >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit (const MouseEvent&) override
        {
            if (hover >= 0)
            {
                hover = -1;
                repaint();
            }
        }

        void mouseDown (const MouseEvent& e) override
        {
            dragging = handleAt (e.position);
            if (dragging >= 0)
            {
                grabDx = xFor (currentCuts()[(size_t) dragging]) - e.position.x;
                if (auto* p = proc.params.getParameter ("x" + String (dragging + 1)))
                    p->beginChangeGesture();
            }
        }

        void mouseDrag (const MouseEvent& e) override
        {
            if (dragging < 0)
                return;
            const auto s = proc.splitSettings();
            const int numCuts = split::activeBands (s.mode, s.numBands) - 1;
            const auto cuts = currentCuts();
            const float step = std::pow (2.0f, 1.0f / 6.0f);
            const float lo = dragging == 0 ? split::minHz : cuts[(size_t) dragging - 1] * step;
            const float hi = dragging == numCuts - 1 ? (float) jmin (20000.0, sampleRate() * 0.45) : cuts[(size_t) dragging + 1] / step;
            const float hz = jlimit (lo, jmax (lo, hi), hzFor (e.position.x + grabDx));
            if (auto* p = proc.params.getParameter ("x" + String (dragging + 1)))
                p->setValueNotifyingHost (p->convertTo0to1 (hz));
            repaint();
        }

        void mouseUp (const MouseEvent&) override
        {
            if (dragging >= 0)
                if (auto* p = proc.params.getParameter ("x" + String (dragging + 1)))
                    p->endChangeGesture();
            dragging = -1;
            repaint();
        }

        void mouseDoubleClick (const MouseEvent& e) override
        {
            const int h = handleAt (e.position);
            if (h >= 0)
                if (auto* p = proc.params.getParameter ("x" + String (h + 1)))
                {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost (p->getDefaultValue());
                    p->endChangeGesture();
                }
        }

    private:
        static constexpr float plotW = 548.0f, plotH = 160.0f;
        static constexpr float scaleHz[] = { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f };

        double sampleRate() const { return jmax (8000.0, proc.engine.getSampleRate()); }

        split::Cuts currentCuts() const
        {
            const auto s = proc.splitSettings();
            return Splitter::sanitise (s.crossover, split::activeBands (s.mode, s.numBands) - 1, sampleRate());
        }

        static float xFor (float hz) { return std::log10 (hz / 20.0f) / 3.0f * plotW; }
        static float hzFor (float x) { return 20.0f * std::pow (10.0f, jlimit (0.0f, 1.0f, x / plotW) * 3.0f); }
        static float level01 (float gain) { return jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (gain, -60.0f) + 60.0f) / 60.0f); }

        static Rectangle<float> pillRect (float x)
        {
            return Rectangle<float> (jlimit (2.0f, plotW - 74.0f, x - 36.0f), 128.0f, 72.0f, 22.0f);
        }

        int handleAt (Point<float> pos) const
        {
            const auto s = proc.splitSettings();
            if (s.mode != split::Mode::frequency || pos.y > plotH)
                return -1;
            const int numCuts = split::activeBands (s.mode, s.numBands) - 1;
            const auto cuts = currentCuts();
            int best = -1;
            float bestDist = 7.0f;
            for (int k = 0; k < numCuts; ++k)
            {
                const float x = xFor (cuts[(size_t) k]);
                if (pillRect (x).contains (pos))
                    return k;
                if (const float d = std::abs (x - pos.x); d < bestDist)
                {
                    bestDist = d;
                    best = k;
                }
            }
            return best;
        }

        SplitProcessor& proc;
        std::array<std::array<float, 138>, split::maxBands> history;
        int dragging = -1, hover = -1;
        float grabDx = 0.0f;
        pb::smooth::FrameClock clock { *this, [this] (double dt)
        {
            proc.engine.analyzer.update (dt);
            repaint();
        } };   // zuletzt: wird zuerst gelöscht
    };

    //==============================================================================
    /** Ein Plugin im Insert-Schacht (40 hoch), als Karte: Griff, Nummer, LED, Name groß, darunter Hersteller,
        Format und Latenz; rechts Bypass und Entfernen.
        Klick öffnet das Fenster des Plugins, Gedrückthalten und Ziehen verschiebt es (auch in ein anderes Band). */
    class PluginSlot : public Component, public SettableTooltipClient
    {
    public:
        PluginSlot (SplitProcessor& p, std::shared_ptr<split::Slot> s, int position) : proc (p), slot (std::move (s)), number (position)
        {
            const bool missing = isMissing();
            bypass.setTooltip (pb::tr ("tip.slotBypass"));
            bypass.onClick = [this] { proc.engine.setBypassed (slot->id, ! slot->bypassed.load()); repaint(); updateColours(); };
            remove.setTooltip (pb::tr ("tip.slotRemove"));
            remove.onClick = [this]
            {
                const int id = slot->id;
                MessageManager::callAsync ([&pr = proc, id] { pr.removePlugin (id); });   // nicht im eigenen Klick löschen
            };
            for (auto* b : { &bypass, &remove })
                addAndMakeVisible (*b);
            bypass.setVisible (! missing);
            updateColours();
            setMouseCursor (missing ? MouseCursor::DraggingHandCursor : MouseCursor::PointingHandCursor);

            setTooltip (missing ? pb::tr ("tip.slotMissing", slot->getName(), slot->problem)
                                : pb::tr ("tip.slot", slot->getName()));
        }

        bool isMissing() const { return slot->isMissing() && slot->problem.isNotEmpty(); }   // Demo-Platzhalter wie geladen zeigen

        void updateColours()
        {
            bypass.setColour (slot->bypassed.load() ? col::dim : col::ledOn);
        }

        void paint (Graphics& g) override
        {
            const auto r = getLocalBounds().toFloat();
            const bool missing = isMissing();
            const bool off = slot->bypassed.load();

            if (missing)
            {
                g.setColour (Colour (0xffff5b4f).withAlpha (0.07f));
                g.fillRoundedRectangle (r, 2.0f);
                Path border, dashed;
                border.addRoundedRectangle (r.reduced (0.5f), 2.0f);
                const float dashes[] = { 3.0f, 2.0f };
                PathStrokeType (1.0f).createDashedStroke (dashed, border, dashes, 2);
                g.setColour (Colour (0xffff6b5a).withAlpha (0.6f));
                g.fillPath (dashed);
            }
            else
            {
                Path shape;
                shape.addRoundedRectangle (r, 2.0f);
                DropShadow (Colours::black.withAlpha (0.65f), 3, { 0, 2 }).drawForPath (g, shape);
                g.setGradientFill ([&]
                {
                    ColourGradient cg (Colour (0xff2c2e32), 0.0f, 0.0f, Colour (0xff17181b), 0.0f, r.getHeight(), false);
                    cg.addColour (0.55, Colour (0xff1d1e21));
                    return cg;
                }());
                g.fillPath (shape);
                if (isMouseOverOrDragging (true))
                {
                    g.setColour (Colours::white.withAlpha (pressed ? 0.08f : 0.05f));
                    g.fillPath (shape);
                }
                g.setColour (Colours::white.withAlpha (0.11f));
                g.fillRect (r.reduced (1.0f, 0.0f).withHeight (1.0f).translated (0.0f, 1.0f));
                g.setColour (Colours::black.withAlpha (0.5f));
                g.fillRect (r.reduced (1.0f, 0.0f).withTop (r.getBottom() - 2.0f).withHeight (1.0f));
                g.setColour (Colour (0xff060707));
                g.drawRoundedRectangle (r.reduced (0.5f), 2.0f, 1.0f);
            }

            const float cy = r.getCentreY();
            drawGlyph (g, Glyph::grip, Rectangle<float> (4.0f, cy - 6.0f, 6.0f, 12.0f), Colour (0xff5d6268));
            g.setFont (font (Face::mono, 10.0f));
            g.setColour (Colour (0xff7f858b));
            g.drawText (String (number), Rectangle<float> (16.0f, cy - 6.0f, 8.0f, 12.0f), Justification::centredLeft, false);

            const auto led = Rectangle<float> (30.0f, 10.0f, 6.0f, 6.0f);
            if (missing)   drawLed (g, led, col::error, true);
            else if (off)  drawLed (g, led, col::ledOn, false);
            else           drawLed (g, led, col::ledOn, true);

            const float right = (missing ? remove.getX() : bypass.getX()) - 6.0f;
            const auto textArea = Rectangle<float> (42.0f, 3.0f, jmax (0.0f, right - 42.0f), r.getHeight() - 6.0f);

            g.setFont (font (Face::condSemi, 15.0f, 0.02f));
            g.setColour (missing ? Colour (0xffff8a7e) : off ? col::dim : col::text);
            g.drawText (missing ? pb::tr ("slot.missing", slot->getName()) : slot->getName(),
                        textArea.withHeight (19.0f), Justification::centredLeft, true);

            // zweite Zeile: Hersteller · Format · Latenz (bzw. warum es fehlt)
            StringArray parts;
            if (missing)
                parts.add (slot->problem);
            else
            {
                if (slot->description.manufacturerName.isNotEmpty())
                    parts.add (slot->description.manufacturerName);
                if (slot->description.pluginFormatName.isNotEmpty() && slot->description.pluginFormatName != "Demo")
                    parts.add (slot->description.pluginFormatName == "VST" ? String ("VST2") : slot->description.pluginFormatName);
                if (slot->latency > 0)
                    parts.add (String (slot->latency * 1000.0 / jmax (1.0, proc.engine.getSampleRate()), 1) + " ms");
                if (off)
                    parts.add (pb::tr ("slot.off"));
            }
            g.setFont (font (Face::mono, 10.0f));
            g.setColour (missing ? Colour (0xffd9776c) : Colour (0xff80868c));
            g.drawText (parts.joinIntoString (" · "), textArea.withTrimmedTop (19.0f), Justification::centredLeft, true);
        }

        void resized() override
        {
            const int y = (getHeight() - 20) / 2;
            int x = getWidth() - 3 - 20;
            remove.setBounds (x, y, 20, 20);
            x -= 26;
            bypass.setBounds (x, y, 20, 20);
        }

        void mouseEnter (const MouseEvent&) override { repaint(); }
        void mouseExit (const MouseEvent&) override { repaint(); }

        void mouseDown (const MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                showMenu();
                return;
            }
            pressed = true;
            repaint();
        }

        void mouseDrag (const MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 5)
                return;
            if (auto* container = DragAndDropContainer::findParentDragContainerFor (this))
                if (! container->isDragAndDropActive())
                    container->startDragging ("slot:" + String (slot->id), this);
        }

        void mouseUp (const MouseEvent& e) override
        {
            pressed = false;
            repaint();
            // Klick (ohne Ziehen) öffnet das Fenster
            if (! e.mods.isPopupMenu() && ! e.mouseWasDraggedSinceMouseDown() && e.getDistanceFromDragStart() < 5 && slot->plugin != nullptr)
                proc.openWindow (slot->id);
        }

    private:
        void showMenu()
        {
            PopupMenu menu;
            const int id = slot->id;
            auto& pr = proc;

            if (slot->plugin != nullptr)
            {
                menu.addItem (pb::tr ("menu.openWindow"), [&pr, id] { pr.openWindow (id); });
                menu.addItem (pb::tr ("kit.bypass"), true, slot->bypassed.load(), [&pr, id, s = slot] { pr.engine.setBypassed (id, ! s->bypassed.load()); });
                menu.addSeparator();
            }
            menu.addItem (pb::tr ("menu.remove"), [&pr, id] { pr.removePlugin (id); });
            menu.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
        }

        SplitProcessor& proc;
        std::shared_ptr<split::Slot> slot;
        int number;
        bool pressed = false;
        rack::IconButton bypass { "Bypass", Glyph::power, 12.0f, 2.6f }, remove { "Remove", Glyph::close, 11.0f, 2.6f };
    };

    //==============================================================================
    /** Insert-Schacht eines Bandes: Plugin-Slots untereinander, Ziel für Ziehen (auch aus anderen Bändern). */
    class ChainWell : public Component, public DragAndDropTarget
    {
    public:
        ChainWell (SplitProcessor& p, int bandIndex) : proc (p), band (bandIndex)
        {
            viewport.setViewedComponent (&content, false);
            viewport.setScrollBarsShown (true, false);
            viewport.setScrollBarThickness (5);
            addAndMakeVisible (viewport);
        }

        void refresh()
        {
            slots.clear();
            int n = 1;
            for (auto& slot : proc.engine.chain (band))
                content.addAndMakeVisible (slots.add (new PluginSlot (proc, slot, n++)));
            layout();
            repaint();
        }

        int numSlots() const { return slots.size(); }

        void paint (Graphics& g) override
        {
            const auto r = getLocalBounds().toFloat();
            drawInsertWell (g, r);
            if (slots.isEmpty())
            {
                const auto inner = r.reduced (4.0f);
                drawEmptyHatch (g, inner);
                const auto c = inner.getCentre();
                drawGlyph (g, Glyph::arrow, Rectangle<float> (c.x - 22.0f, c.y - 18.0f, 44.0f, 10.0f), Colour (0xff6d737a), 1.5f);
                g.setFont (font (Face::body, 12.0f));
                g.setColour (col::sub);
                g.drawFittedText (pb::tr ("chain.empty"), inner.withTop (c.y - 2.0f).withHeight (34.0f).reduced (8.0f, 0.0f).toNearestInt(),
                                  Justification::centredTop, 2, 1.0f);
            }
        }

        void paintOverChildren (Graphics& g) override
        {
            if (dropIndex >= 0)
            {
                const float y = 4.0f + (float) dropIndex * (rowH + gap) - gap * 0.5f - (float) viewport.getViewPositionY();
                g.setColour (col::amber);
                g.fillRoundedRectangle (Rectangle<float> (4.0f, jmax (2.0f, y - 1.0f), (float) getWidth() - 8.0f, 2.0f), 1.0f);
            }
        }

        void resized() override
        {
            viewport.setBounds (getLocalBounds().reduced (4));
            layout();
        }

        bool isInterestedInDragSource (const SourceDetails& d) override { return d.description.toString().startsWith ("slot:"); }
        void itemDragEnter (const SourceDetails& d) override { itemDragMove (d); }
        void itemDragMove (const SourceDetails& d) override
        {
            const float y = (float) d.localPosition.y - 4.0f + (float) viewport.getViewPositionY();
            dropIndex = jlimit (0, slots.size(), (int) ((y + rowH * 0.5f) / (rowH + gap)));
            repaint();
        }
        void itemDragExit (const SourceDetails&) override
        {
            dropIndex = -1;
            repaint();
        }
        void itemDropped (const SourceDetails& d) override
        {
            const int id = d.description.toString().fromFirstOccurrenceOf ("slot:", false, false).getIntValue();
            int index = dropIndex;
            dropIndex = -1;

            // Position in der Liste ohne das gezogene Plugin
            const auto current = proc.engine.chain (band);
            for (int i = 0; i < (int) current.size(); ++i)
                if (current[(size_t) i]->id == id && i < index)
                    --index;

            MessageManager::callAsync ([&pr = proc, id, b = band, index] { pr.engine.moveSlot (id, b, index); });
            repaint();
        }

    private:
        void layout()
        {
            const int needed = slots.size() * (int) (rowH + gap) - (int) gap;
            const int w = viewport.getWidth() - (needed > viewport.getHeight() ? 7 : 0);
            int y = 0;
            for (auto* s : slots)
            {
                s->setBounds (0, y, w, (int) rowH);
                y += (int) (rowH + gap);
            }
            content.setSize (jmax (1, w), jmax (1, y - (int) gap + 3));
        }

        static constexpr float rowH = 40.0f, gap = 4.0f;
        SplitProcessor& proc;
        const int band;
        Viewport viewport;
        Component content;
        OwnedArray<PluginSlot> slots;
        int dropIndex = -1;
    };

    //==============================================================================
    /** „+ PLUGIN“ unter dem Schacht (gestrichelter Rahmen). */
    class AddSlotButton : public Button
    {
    public:
        AddSlotButton() : Button ("+ PLUGIN") { setMouseCursor (MouseCursor::PointingHandCursor); setWantsKeyboardFocus (false); }

        void paintButton (Graphics& g, bool over, bool down) override
        {
            const auto r = getLocalBounds().toFloat().translated (0.0f, down ? 1.0f : 0.0f);
            g.setColour (Colours::white.withAlpha (0.06f));
            g.fillRoundedRectangle (r.translated (0.0f, 1.0f), 3.0f);
            g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.35f), 0.0f, r.getY(), Colours::black.withAlpha (0.15f), 0.0f, r.getBottom(), false));
            g.fillRoundedRectangle (r, 3.0f);
            Path border, dashed;
            border.addRoundedRectangle (r.reduced (0.5f), 3.0f);
            const float dashes[] = { 3.0f, 3.0f };
            PathStrokeType (1.0f).createDashedStroke (dashed, border, dashes, 2);
            g.setColour (Colour (over ? 0xff9aa0a6 : 0xff50555b));
            g.fillPath (dashed);
            g.setFont (font (Face::condSemi, 12.0f, 0.12f));
            rack::text (g, "+ PLUGIN", r, Justification::centred, over ? Colours::white : Colour (0xffb9bdc2), Colours::black, -1.0f);
        }
    };

    //==============================================================================
    /** Bandmodul: Kopf, S/M/B/Δ, Insert-Schacht, Gain-Fader, Pegel vor/nach, Pan/Breite/Mix. */
    class BandModule : public Component
    {
    public:
        BandModule (SplitProcessor& p, int bandIndex)
            : well (p, bandIndex), proc (p), band (bandIndex),
              gain (param ("gain"), bandColour (bandIndex, 4)),
              pan (param ("pan"), bandColour (bandIndex, 4), { true }),
              width (param ("width"), bandColour (bandIndex, 4)),
              mix (param ("mix"), bandColour (bandIndex, 4))
        {
            // Alu-Bedienelemente im dunklen Körper (Schema §7d): Dunkel-Tokens, Licht in der Bandfarbe
            fixAlu (lnf, true, bandColour (bandIndex, 4));
            keyWell.setLookAndFeel (&lnf);
            addAndMakeVisible (keyWell);
            const char* ids[] = { "solo", "mute", "bypass", "delta" };
            const char* tips[] = { "tip.solo", "tip.mute", "tip.bandBypass", "tip.delta" };
            const Colour colours[] = { col::solo, col::mute, col::bypass, col::delta };
            for (int i = 0; i < 4; ++i)
            {
                auto* k = keys.add (new RackKey (i == 3 ? String::fromUTF8 ("Δ") : String ("SMB").substring (i, i + 1), colours[i], 12.0f));
                k->inWell = true;
                k->setLookAndFeel (&lnf);
                k->setClickingTogglesState (true);
                pb::setTooltipKey (*k, tips[i]);
                attachments.add (new AudioProcessorValueTreeState::ButtonAttachment (proc.params, split::bandId (band, ids[i]), *k));
                k->onStateChange = [this] { repaint(); };
                addAndMakeVisible (k);
            }
            keys[2]->onClick = [this] { updateBypassLook(); };

            for (auto* s : { &screwL, &screwR })
                addAndMakeVisible (*s);
            addAndMakeVisible (well);
            pb::setTooltipKey (add, "tip.add");
            addAndMakeVisible (add);

            pb::setTooltipKey (gain, "tip.gain");
            pb::setTooltipKey (pan, "tip.pan");
            pb::setTooltipKey (width, "tip.width");
            pb::setTooltipKey (mix, "tip.mix");
            for (auto* f : std::initializer_list<FaderBase*> { &gain, &pan, &width, &mix })
            {
                f->onValueChange = [this] { repaint (bottomArea()); };
                f->setLookAndFeel (&lnf);
                addAndMakeVisible (f);
            }
            for (auto* m : { &meterPre, &meterPost })
            {
                m->setLookAndFeel (&lnf);
                addAndMakeVisible (m);
            }
            pb::setTooltipKey (meterPre, "tip.meterPre");
            pb::setTooltipKey (meterPost, "tip.meterPost");
            updateBypassLook();
        }

        ~BandModule() override
        {
            for (auto* k : keys)
                k->setLookAndFeel (nullptr);
            for (auto* c : std::initializer_list<Component*> { &keyWell, &gain, &pan, &width, &mix, &meterPre, &meterPost })
                c->setLookAndFeel (nullptr);
        }

        ds::AluLookAndFeel lnf;   // vor allen Bedienelementen: lebt länger als sie
        ChainWell well;
        AddSlotButton add;

        void setLook (int numBands)
        {
            n = numBands;
            const auto c = bandColour (band, n);
            lnf.setPluginColour (c);
            gain.setStripe (c);
            for (auto* h : { &pan, &width, &mix })
                h->setFillColour (c);
            repaint();
        }

        void setLevels (float pre, float post, bool silent)
        {
            const auto decay = [] (float& v, float peak) { v = jmax (peak, v * 0.82f); };
            decay (levelPre, pre);
            decay (levelPost, silent ? 0.0f : post);
            meterPre.setGain (levelPre, false);
            meterPost.setGain (levelPost, silent);
        }

        void updateBypassLook()
        {
            well.setAlpha (bandBypassed() ? 0.4f : 1.0f);
            repaint();
        }

        void refreshChain()
        {
            well.refresh();
            repaint();
        }

        void paint (Graphics& g) override
        {
            const auto r = getLocalBounds().toFloat();
            body.draw (g, r, 0, [&] (Graphics& ig) { drawModule (ig, r.withPosition (0.0f, 0.0f)); }, 24.0f);

            const auto s = proc.splitSettings();
            const bool freq = s.mode == split::Mode::frequency;
            const auto c = bandColour (band, n);
            const auto name = split::bandName (s.mode, n, band).toUpperCase();

            // Kopf: Farbschild + Bereich
            {
                const String chip = String (band + 1) + String::fromUTF8 (" · ") + name;
                const auto f = font (Face::condBold, 13.0f, 0.1f);
                const float cw = std::ceil (textWidth (f, chip)) + 16.0f;
                const auto cr = Rectangle<float> (10.0f + 10.0f + 8.0f, 8.0f + 4.5f, cw, 21.0f);
                DropShadow (Colours::black.withAlpha (0.75f), 3, { 0, 2 }).drawForRectangle (g, cr.toNearestInt());
                g.setColour (Colours::white.withAlpha (0.08f));
                g.fillRoundedRectangle (cr.translated (0.0f, 1.0f), 2.0f);
                g.setColour (c);
                g.fillRoundedRectangle (cr, 2.0f);
                g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.3f), 0.0f, cr.getY(), Colours::black.withAlpha (0.12f), 0.0f, cr.getBottom(), false));
                g.fillRoundedRectangle (cr, 2.0f);
                g.setColour (Colours::white.withAlpha (0.6f));
                g.fillRect (cr.reduced (1.0f, 0.0f).withHeight (1.0f));
                g.setColour (Colours::black.withAlpha (0.25f));
                g.fillRect (cr.reduced (1.0f, 0.0f).withTop (cr.getBottom() - 1.0f));
                g.setFont (f);
                rack::text (g, chip, cr, Justification::centred, Colour (0xff111214), Colours::white.withAlpha (0.3f), 1.0f);

                String range;
                if (freq)
                {
                    const auto cuts = Splitter::sanitise (s.crossover, n - 1, jmax (8000.0, proc.engine.getSampleRate()));
                    const String lo = band == 0 ? String ("20") : fShort (cuts[(size_t) band - 1]);
                    const String hi = band == n - 1 ? String ("20k") : fShort (cuts[(size_t) band]);
                    range = lo + String::fromUTF8 (" – ") + hi + " Hz";
                }
                else
                {
                    const char* sub[4][2] = { { "", "" }, { "range.mid", "range.side" }, { "range.left", "range.right" }, { "range.attack", "range.decay" } };
                    range = pb::tr (sub[(int) s.mode][band]).toUpperCase();
                }
                const int lat = proc.engine.chainLatency (band);
                if (lat > 0)
                    range = String (lat * 1000.0 / jmax (1.0, proc.engine.getSampleRate()), 1) + String::fromUTF8 (" ms · ") + range;
                g.setFont (font (Face::mono, 11.0f));
                g.setColour (col::sub);
                const float rx = cr.getRight() + 8.0f;
                g.drawText (range, Rectangle<float> (rx, 8.0f, r.getWidth() - 10.0f - 10.0f - 8.0f - rx, 30.0f), Justification::centredRight, true);
            }

            // Inserts-Kopf
            {
                lbl (g, "Inserts", Rectangle<float> (10.0f, insertsY, 80.0f, 14.0f));
                const bool byp = bandBypassed();
                const int count = well.numSlots();
                g.setFont (font (Face::mono, 10.0f, 0.06f));
                g.setColour (byp ? col::bypass : col::dim);
                g.drawText (byp ? pb::tr ("chain.bandBypass") : count > 0 ? pb::tr ("chain.loaded", count) : pb::tr ("chain.none"),
                            Rectangle<float> (90.0f, insertsY, r.getWidth() - 100.0f, 14.0f), Justification::centredRight, false);
            }

            // Unterer Teil
            const float by = bottomY();
            g.setColour (Colour (0xff0b0c0d));
            g.fillRect (10.0f, by, r.getWidth() - 20.0f, 1.0f);
            g.setColour (Colours::white.withAlpha (0.05f));
            g.fillRect (10.0f, by + 1.0f, r.getWidth() - 20.0f, 1.0f);

            const float cy = by + 8.0f;
            lbl (g, "Gain", Rectangle<float> (10.0f, cy, 66.0f, 11.0f), Justification::centred);
            const float gv = gain.getValue();
            lcdSmall (g, 10.0f + 33.0f, cy + 15.0f + 132.0f + 4.0f, (gv > 0.05f ? "+" : "") + String (gv, 1) + " dB", true);

            lbl (g, pb::tr ("label.level"), Rectangle<float> (84.0f, cy, 46.0f, 11.0f), Justification::centred);
            g.setFont (font (Face::condSemi, 9.0f, 0.06f));
            const auto vn = Rectangle<float> (84.0f, cy + 15.0f + 132.0f + 4.0f, 46.0f, 10.0f);
            rack::text (g, pb::tr ("label.pre").toUpperCase(), vn.withWidth (23.0f).withTrimmedRight (2.0f), Justification::centredRight, col::label, Colours::black.withAlpha (0.75f), -1.0f);
            rack::text (g, pb::tr ("label.post").toUpperCase(), vn.withTrimmedLeft (25.0f), Justification::centredLeft, col::label, Colours::black.withAlpha (0.75f), -1.0f);

            const float sx = 138.0f, sw = r.getWidth() - 10.0f - sx;
            const String labels[] = { "Pan", pb::tr ("label.width"), "Mix" };
            const float pv = pan.getValue();
            const int pi = roundToInt (pv);
            const String vals[] = { pb::panText ((float) pi),
                                    String (roundToInt (width.getValue())) + " %", String (roundToInt (mix.getValue())) + " %" };
            for (int i = 0; i < 3; ++i)
            {
                const float y = sliderY (i);
                lbl (g, labels[i], Rectangle<float> (sx, y, sw * 0.5f, 14.0f));
                lcdSmall (g, sx + sw, y, vals[i], false);
            }
        }

        void resized() override
        {
            const float w = (float) getWidth();
            screwL.setBounds (10, 8 + 10, 10, 10);
            screwR.setBounds (getWidth() - 20, 8 + 10, 10, 10);
            screwL.setCentrePosition (15, 8 + 15);
            screwR.setCentrePosition (getWidth() - 15, 8 + 15);

            const auto wellR = Rectangle<float> (10.0f, 42.0f, w - 20.0f, 34.0f).toNearestInt();
            keyWell.setBounds (wellR);
            for (int i = 0; i < 4; ++i)
                keys[i]->setBounds (KeyWell::keyBounds (wellR, i, 4));

            const float wellTop = insertsY + 18.0f;
            const float addTop = bottomY() - 6.0f - 26.0f;
            well.setBounds (Rectangle<float> (10.0f, wellTop, w - 20.0f, addTop - 4.0f - wellTop).toNearestInt());
            add.setBounds (Rectangle<float> (10.0f, addTop, w - 20.0f, 26.0f).toNearestInt());

            const float cy = bottomY() + 8.0f + 15.0f;
            gain.setBounds (10, (int) cy, 66, 132);
            meterPre.setBounds (84 + 10, (int) cy, 8, 132);
            meterPost.setBounds (84 + 28, (int) cy, 8, 132);

            const float sx = 138.0f, sw = w - 10.0f - sx;
            pan.setBounds (Rectangle<float> (sx, sliderY (0) + 17.0f, sw, 22.0f).toNearestInt());
            width.setBounds (Rectangle<float> (sx, sliderY (1) + 17.0f, sw, 22.0f).toNearestInt());
            mix.setBounds (Rectangle<float> (sx, sliderY (2) + 17.0f, sw, 22.0f).toNearestInt());
        }

    private:
        RangedAudioParameter& param (const char* what)
        {
            auto* p = dynamic_cast<RangedAudioParameter*> (proc.params.getParameter (split::bandId (band, what)));
            jassert (p != nullptr);
            return *p;
        }

        bool bandBypassed() const { return keys.size() > 2 && keys[2]->getToggleState(); }

        static constexpr float insertsY = 80.0f;
        float bottomY() const { return (float) getHeight() - 10.0f - 176.0f; }
        float sliderY (int i) const { return bottomY() + 8.0f + 2.0f + (float) i * (39.0f + (164.0f - 3.0f * 39.0f) / 2.0f); }
        Rectangle<int> bottomArea() const { return getLocalBounds().withTop ((int) bottomY()); }

        SplitProcessor& proc;
        const int band;
        int n = 3;
        OwnedArray<RackKey> keys;
        OwnedArray<AudioProcessorValueTreeState::ButtonAttachment> attachments;
        Screw screwL { 10.0f }, screwR { 10.0f };
        KeyWell keyWell;
        VFader gain;
        HFader pan, width, mix;
        LedMeter meterPre, meterPost;
        float levelPre = 0.0f, levelPost = 0.0f;
        Cached body;
    };

    //==============================================================================
    /** Dialog „Plugin laden“: Suche, Neu einlesen, Liste (FH-Plugins oben, dann weitere), Favoriten-Stern,
        Format, FL-Hinweis, Schließen. */
    class PluginBrowser : public Component
    {
    public:
        explicit PluginBrowser (SplitProcessor& p) : proc (p), list (*this)
        {
            closeKey.setGlyph (Glyph::close, 14.0f);
            pb::setTooltipKey (closeKey, "tip.close");
            closeKey.onClick = [this] { hide(); };
            closeBottom.onClick = [this] { hide(); };
            rescan.setGlyph (Glyph::refresh, 14.0f);
            pb::setTooltipKey (rescan, "tip.rescan");
            pb::setTextKey (rescan, "button.rescan");
            pb::setTextKey (closeBottom, "button.close");
            rescan.onClick = [this]
            {
                MouseCursor::showWaitCursor();
                proc.catalog.refresh();
                MouseCursor::hideWaitCursor();
                filter();
            };
            fixAlu (keyLnf, false, Colour (0xfff5a524));
            for (auto* k : { &closeKey, &closeBottom, &rescan })
            {
                k->setLookAndFeel (&keyLnf);
                addAndMakeVisible (*k);
            }

            search.setFont (font (Face::mono, 14.0f));
            search.setJustification (Justification::centredLeft);
            search.setIndents (0, 0);
            search.setBorder ({});
            search.onTextChange = [this] { filter(); };   // filter() zeichnet auch den Platzhalter neu
            search.onEscapeKey = [this] { hide(); };
            search.onReturnKey = [this] { list.chooseFirst(); };
            search.setTitle (pb::tr ("browser.search"));
            addAndMakeVisible (search);

            viewport.setViewedComponent (&list, false);
            viewport.setScrollBarsShown (true, false);
            viewport.setScrollBarThickness (6);
            screen.addAndMakeVisible (viewport);
            addAndMakeVisible (screen);

            for (auto& s : screws)
                addAndMakeVisible (s);
        }

        void show (int forBand)
        {
            band = forBand;
            error.clear();
            search.clear();
            filter();
            setVisible (true);
            toFront (true);
            search.grabKeyboardFocus();
            repaint();
        }

        void hide() { setVisible (false); }

        void paint (Graphics& g) override
        {
            g.fillAll (Colour ((uint8) 4, (uint8) 5, (uint8) 6, 0.68f));
            frame.draw (g, panel, 0, [&] (Graphics& ig) { drawAlu (ig, panel.withPosition (0.0f, 0.0f), true); }, 110.0f);

            const float x = panel.getX() + 26.0f, top = panel.getY() + 18.0f;
            g.setFont (font (Face::condBold, 22.0f, 0.08f));
            rack::text (g, pb::tr ("browser.title"), Rectangle<float> (x, top, 200.0f, 32.0f), Justification::centredLeft, col::ink);
            const float titleW = std::ceil (textWidth (font (Face::condBold, 22.0f, 0.08f), pb::tr ("browser.title")));

            // Band-Schild
            {
                const auto s = proc.splitSettings();
                const int n = split::activeBands (s.mode, s.numBands);
                const auto c = bandColour (band, n);
                const String chip = pb::tr ("browser.inBand", band + 1, split::bandName (s.mode, n, band).toUpperCase());
                const auto f = font (Face::condSemi, 12.0f, 0.1f);
                const float cw = 9.0f + 8.0f + 7.0f + std::ceil (textWidth (f, chip)) + 9.0f;
                const auto cr = Rectangle<float> (x + titleW + 12.0f, top + 5.0f, cw, 22.0f);
                g.setColour (Colours::white.withAlpha (0.5f));
                g.fillRoundedRectangle (cr.translated (0.0f, 1.0f), 2.0f);
                g.setColour (Colour (0xff1a1c1f));
                g.fillRoundedRectangle (cr, 2.0f);
                const auto dot = Rectangle<float> (cr.getX() + 9.0f, cr.getCentreY() - 4.0f, 8.0f, 8.0f);
                DropShadow (c, 6, {}).drawForPath (g, [&] { Path p; p.addEllipse (dot); return p; }());
                g.setColour (c);
                g.fillEllipse (dot);
                g.setFont (f);
                g.setColour (col::text);
                g.drawText (chip, cr.withTrimmedLeft (24.0f), Justification::centredLeft, false);
            }

            // Suchfeld
            {
                const auto sr = searchBox();
                g.setColour (Colours::white.withAlpha (0.65f));
                g.fillRoundedRectangle (sr.translated (0.0f, 1.0f), 3.0f);
                g.setColour (Colour (0xff0b0c0a));
                g.fillRoundedRectangle (sr, 3.0f);
                Path p;
                p.addRoundedRectangle (sr, 3.0f);
                {
                    Graphics::ScopedSaveState st (g);
                    g.reduceClipRegion (p);
                    Path ringP;
                    ringP.addRectangle (sr.expanded (20.0f));
                    ringP.addPath (p);
                    ringP.setUsingNonZeroWinding (false);
                    DropShadow (Colours::black.withAlpha (0.9f), 5, { 0, 2 }).drawForPath (g, ringP);
                }
                if (search.hasKeyboardFocus (true))
                {
                    g.setColour (col::amber.withAlpha (0.6f));
                    g.drawRoundedRectangle (sr.expanded (1.0f), 4.0f, 1.0f);
                }
                drawGlyph (g, Glyph::search, Rectangle<float> (sr.getX() + 11.0f, sr.getY() + 10.0f, 16.0f, 16.0f), col::amber, 2.2f);
                if (search.isEmpty())   // Platzhalter auch mit Fokus (JUCE blendet ihn dann aus)
                {
                    g.setFont (font (Face::mono, 14.0f));
                    g.setColour (Colour (0xff6d737a));
                    g.drawText (pb::tr ("browser.searchHint"), sr.withTrimmedLeft (36.0f), Justification::centredLeft, false);
                }
            }

            // Hinweis bzw. Fehler
            {
                const auto nr = noteBox();
                const bool err = error.isNotEmpty();
                drawGlyph (g, Glyph::info, Rectangle<float> (nr.getX(), nr.getY() + 1.0f, 16.0f, 16.0f), err ? Colour (0xff8e1f17) : Colour (0xff2b2e32), 2.0f);
                noteLayout().draw (g, nr.withTrimmedLeft (26.0f));
            }

            // Fußzeile
            const auto& entries = proc.catalog.entries();
            eng (g, pb::tr ("browser.footer", (int) entries.size(), proc.catalog.numStarred()),
                 Rectangle<float> (x, closeBottom.getY() * 1.0f, 300.0f, 30.0f), Justification::centredLeft, 11.0f, col::engraveLo);
        }

        void resized() override
        {
            const float x = panel.getX() + 26.0f, right = panel.getRight() - 26.0f, top = panel.getY() + 18.0f;
            closeKey.setBounds (Rectangle<float> (right - 36.0f, top, 36.0f, 32.0f).toNearestInt());

            const float rw = 14.0f + 14.0f + 8.0f + std::ceil (textWidth (font (Face::condBold, 12.0f, 0.1f), rescan.getButtonText())) + 14.0f;
            rescan.setBounds (Rectangle<float> (right - rw, top + 44.0f, rw, 36.0f).toNearestInt());
            search.setBounds (searchBox().withTrimmedLeft (36.0f).withTrimmedRight (12.0f).toNearestInt());

            const float bottom = panel.getBottom() - 16.0f;
            const float cw = 18.0f * 2.0f + std::ceil (textWidth (font (Face::condBold, 12.0f, 0.1f), closeBottom.getButtonText()));
            closeBottom.setBounds (Rectangle<float> (right - cw, bottom - 30.0f, cw, 30.0f).toNearestInt());

            const auto nr = noteBox();
            screen.setBounds (Rectangle<float> (x, top + 44.0f + 36.0f + 12.0f, right - x, nr.getY() - 12.0f - (top + 92.0f)).toNearestInt());
            viewport.setBounds (screen.getLocalBounds());
            list.setSize (viewport.getMaximumVisibleWidth(), list.getHeight());

            const float s = 8.0f + 5.0f;
            const Point<float> centres[] = { { panel.getX() + s, panel.getY() + s }, { panel.getRight() - s, panel.getY() + s },
                                             { panel.getX() + s, panel.getBottom() - s }, { panel.getRight() - s, panel.getBottom() - s } };
            for (int i = 0; i < 4; ++i)
                screws[i].setBounds (Rectangle<float> (14.0f, 14.0f).withCentre (centres[i]).toNearestInt());
        }

        void mouseDown (const MouseEvent& e) override
        {
            if (! panel.contains (e.position))
                hide();
        }

        bool keyPressed (const KeyPress& k) override
        {
            if (k == KeyPress::escapeKey)
            {
                hide();
                return true;
            }
            return false;
        }

        void choose (size_t entryIndex)
        {
            const auto& entries = proc.catalog.entries();
            if (entryIndex >= entries.size())
                return;
            const auto file = entries[entryIndex].file;

            String err;
            MouseCursor::showWaitCursor();
            const bool ok = proc.loadPlugin (band, file, -1, err);
            MouseCursor::hideWaitCursor();

            if (ok)
            {
                hide();
                return;
            }
            error = pb::tr ("browser.loadFailed", file.getFileNameWithoutExtension(), err);
            resized();
            repaint();
        }

        void toggleStar (size_t entryIndex)
        {
            proc.catalog.toggleStar (entryIndex);
            filter();
            repaint();
        }

    private:
        //==============================================================================
        struct Row
        {
            bool header = false;
            String title;
            int count = 0;
            int entry = -1;
        };

        class ScreenFrame : public Component
        {
        public:
            void paint (Graphics& g) override { drawScreen (g, getLocalBounds().toFloat()); }
            void paintOverChildren (Graphics& g) override { drawGlass (g, getLocalBounds().toFloat()); }
        };

        class List : public Component
        {
        public:
            explicit List (PluginBrowser& b) : owner (b) { setMouseCursor (MouseCursor::PointingHandCursor); }

            std::vector<Row> rows;
            bool noHits = false;

            void rebuild (std::vector<Row> newRows, bool none)
            {
                rows = std::move (newRows);
                noHits = none;
                int h = 4 + 8;
                for (auto& r : rows)
                    h += r.header ? headerH : rowH;
                if (noHits)
                    h += 72;
                setSize (getWidth(), h);
                hover = -1;
                repaint();
            }

            void chooseFirst()
            {
                for (auto& r : rows)
                    if (! r.header)
                    {
                        owner.choose ((size_t) r.entry);
                        return;
                    }
            }

            void paint (Graphics& g) override
            {
                const auto& entries = owner.proc.catalog.entries();
                const float w = (float) getWidth();
                float y = 4.0f;
                for (int i = 0; i < (int) rows.size(); ++i)
                {
                    const auto& r = rows[(size_t) i];
                    if (r.header)
                    {
                        const auto f = font (Face::mono, 11.0f, 0.14f);
                        const float tw = std::ceil (textWidth (f, r.title));
                        const auto cf = font (Face::mono, 11.0f);
                        const String cnt (r.count);
                        const float cw = std::ceil (textWidth (cf, cnt));
                        const float ty = y + 12.0f;
                        g.setFont (f);
                        g.setColour (col::amber);
                        g.drawText (r.title, Rectangle<float> (16.0f, ty, tw + 4.0f, 11.0f), Justification::centredLeft, false);
                        g.setColour (Colour (0xff2a2d31));
                        g.fillRect (16.0f + tw + 10.0f, ty + 5.5f, jmax (0.0f, w - 16.0f - cw - 10.0f - (16.0f + tw + 10.0f)), 1.0f);
                        g.setFont (cf);
                        g.setColour (col::dim);
                        g.drawText (cnt, Rectangle<float> (w - 16.0f - cw, ty, cw, 11.0f), Justification::centredRight, false);
                        y += (float) headerH;
                        continue;
                    }

                    const auto& e = entries[(size_t) r.entry];
                    const auto rr = Rectangle<float> (0.0f, y, w, (float) rowH);
                    if (i == hover)
                    {
                        g.setColour (col::amber.withAlpha (0.08f));
                        g.fillRect (rr);
                    }
                    const auto star = Rectangle<float> (10.0f, y + 5.0f, 20.0f, 20.0f);
                    if (i == hover && hoverStar)
                    {
                        g.setColour (Colours::white.withAlpha (0.08f));
                        g.fillRoundedRectangle (star, 2.0f);
                    }
                    drawGlyph (g, e.starred ? Glyph::starFilled : Glyph::star, star.withSizeKeepingCentre (14.0f, 14.0f),
                               e.starred ? col::amber : (i == hover && hoverStar ? Colours::white : Colour (0xff737980)), 1.8f);

                    const auto bf = font (Face::mono, 10.0f);
                    const float bw = std::ceil (textWidth (bf, e.format)) + 12.0f;
                    const auto badge = Rectangle<float> (w - 16.0f - bw, y + 7.0f, bw, 16.0f);
                    g.setGradientFill (ColourGradient (Colour (0xff1c1e21), 0.0f, badge.getY(), Colour (0xff121315), 0.0f, badge.getBottom(), false));
                    g.fillRoundedRectangle (badge, 2.0f);
                    g.setColour (Colours::white.withAlpha (0.06f));
                    g.fillRect (badge.reduced (1.0f, 0.0f).withHeight (1.0f).translated (0.0f, 1.0f));
                    g.setColour (Colour (0xff3a3d41));
                    g.drawRoundedRectangle (badge.reduced (0.5f), 2.0f, 1.0f);
                    g.setFont (bf);
                    g.setColour (col::label);
                    g.drawText (e.format, badge, Justification::centred, false);

                    g.setFont (font (Face::body, 14.0f));
                    g.setColour (col::text);
                    g.drawText (e.name, Rectangle<float> (38.0f, y, badge.getX() - 8.0f - 38.0f, (float) rowH), Justification::centredLeft, true);
                    y += (float) rowH;
                }
                if (noHits)
                {
                    g.setFont (font (Face::mono, 12.0f));
                    g.setColour (col::dim);
                    const bool empty = owner.proc.catalog.entries().empty();
                    g.drawFittedText (empty ? pb::tr ("browser.nothing") : pb::tr ("browser.noHits"),
                                      Rectangle<int> (16, (int) y + 28, getWidth() - 32, 30), Justification::centredTop, 2);
                }
            }

            int rowAt (float yPos) const
            {
                float y = 4.0f;
                for (int i = 0; i < (int) rows.size(); ++i)
                {
                    const float h = (float) (rows[(size_t) i].header ? headerH : rowH);
                    if (yPos >= y && yPos < y + h)
                        return rows[(size_t) i].header ? -1 : i;
                    y += h;
                }
                return -1;
            }

            void mouseMove (const MouseEvent& e) override
            {
                const int r = rowAt (e.position.y);
                const bool s = e.position.x >= 8.0f && e.position.x < 32.0f;
                if (r != hover || s != hoverStar)
                {
                    hover = r;
                    hoverStar = s;
                    repaint();
                }
            }

            void mouseExit (const MouseEvent&) override
            {
                hover = -1;
                repaint();
            }

            void mouseUp (const MouseEvent& e) override
            {
                if (e.mouseWasDraggedSinceMouseDown())
                    return;
                const int r = rowAt (e.position.y);
                if (r < 0)
                    return;
                const auto entry = (size_t) rows[(size_t) r].entry;
                if (e.position.x >= 8.0f && e.position.x < 32.0f)
                    owner.toggleStar (entry);
                else
                    owner.choose (entry);
            }

        private:
            static constexpr int headerH = 29, rowH = 30;
            PluginBrowser& owner;
            int hover = -1;
            bool hoverStar = false;
        };

        //==============================================================================
        Rectangle<float> searchBox() const
        {
            const float x = panel.getX() + 26.0f;
            return Rectangle<float> (x, panel.getY() + 18.0f + 44.0f, (float) rescan.getX() - 10.0f - x, 36.0f);
        }

        bool askedForFl() const
        {
            const auto q = search.getText().trim();
            return q.containsIgnoreCase ("fruity") || q.equalsIgnoreCase ("fl") || q.containsIgnoreCase ("gross beat")
                   || q.containsIgnoreCase ("edison") || q.containsIgnoreCase ("patcher");
        }

        TextLayout noteLayout() const
        {
            const bool err = error.isNotEmpty();
            AttributedString s;
            s.setLineSpacing (12.0f * 0.45f);
            const auto c = err || askedForFl() ? Colour (0xff8e1f17) : Colour (0xff26292d);
            s.append (err ? error + "\n" + PluginCatalog::flStudioNote() : PluginCatalog::flStudioNote(), font (Face::body, 12.0f), c);
            TextLayout tl;
            tl.createLayout (s, panel.getWidth() - 52.0f - 26.0f);
            return tl;
        }

        Rectangle<float> noteBox() const
        {
            const float h = std::ceil (noteLayout().getHeight());
            const float bottom = panel.getBottom() - 16.0f - 30.0f - 12.0f;
            return Rectangle<float> (panel.getX() + 26.0f, bottom - h, panel.getWidth() - 52.0f, h);
        }

        void filter()
        {
            const auto q = search.getText().trim();
            const auto& entries = proc.catalog.entries();
            std::vector<Row> rows;

            for (int pass = 0; pass < 2; ++pass)
            {
                std::vector<int> hits;
                for (int i = 0; i < (int) entries.size(); ++i)
                {
                    const auto& e = entries[(size_t) i];
                    if (e.favourite != (pass == 0))
                        continue;
                    if (q.isNotEmpty() && ! e.name.containsIgnoreCase (q))
                        continue;
                    hits.push_back (i);
                }
                // Favoriten (Stern) zuerst, sonst Reihenfolge des Katalogs
                std::stable_sort (hits.begin(), hits.end(), [&] (int a, int b) { return entries[(size_t) a].starred && ! entries[(size_t) b].starred; });
                if (hits.empty())
                    continue;
                rows.push_back ({ true, pb::tr (pass == 0 ? "browser.pb" : "browser.more"), (int) hits.size(), -1 });
                for (int i : hits)
                    rows.push_back ({ false, {}, 0, i });
            }
            const bool none = rows.empty();
            list.setSize (viewport.getMaximumVisibleWidth(), list.getHeight());
            list.rebuild (std::move (rows), none);
            repaint();
        }

        SplitProcessor& proc;
        int band = 0;
        String error;
        const Rectangle<float> panel { 250.0f, 52.0f, 680.0f, 600.0f };
        ds::AluLookAndFeel keyLnf;   // Textknöpfe auf dem hellen Alu, Hell fest (vor den Tasten)
        RackKey closeKey { {} }, closeBottom { {} }, rescan { {} };
        TextEditor search;
        ScreenFrame screen;
        Viewport viewport;
        List list;
        Screw screws[4] { Screw (10.0f), Screw (10.0f), Screw (10.0f), Screw (10.0f) };
        Cached frame;
    };

    //==============================================================================
    /** Die ganze Rack-Ansicht in Grundgröße 1180 × 704. */
    class RackView : public Component,
                     public DragAndDropContainer,
                     private ChangeListener,
                     private Timer,
                     private pb::i18n::Listener
    {
    public:
        explicit RackView (SplitProcessor& p)
            : proc (p), spectrum (p), browser (p),
              sens (rangedParam ("sens"), headColour()),
              modeAtt (*proc.params.getParameter ("mode"), [this] (float) { updateKeys(); }),
              bandsAtt (*proc.params.getParameter ("bands"), [this] (float) { updateKeys(); }),
              phaseAtt (*proc.params.getParameter ("phase"), [this] (float) { updateKeys(); }),
              bypassAtt (*dynamic_cast<RangedAudioParameter*> (proc.getBypassParameter()), [this] (float) { updateBypass(); })
        {
            setWantsKeyboardFocus (true);
            isTest = String (JucePlugin_Name).contains ("(test)");

            // Alu-Bedienelemente im silbernen Kopf (Schema §7d): Hell-Tokens, Licht in der Kopffarbe
            fixAlu (headLnf, false, headColour());
            fixAlu (powerLnf, false, col::ledOn);
            for (auto* w : { &modeWell, &countWell, &phaseWell })
            {
                w->setLookAndFeel (&headLnf);
                addAndMakeVisible (*w);
            }
            const char* modeLabels[] = { "FREQ", "M/S", "L/R", "T/S" };
            for (int i = 0; i < 4; ++i)
            {
                auto* k = modeKeys.add (new RackKey (modeLabels[i]));
                k->onClick = [this, i] { modeAtt.setValueAsCompleteGesture ((float) i); };
                addAndMakeVisible (k);
            }
            for (int i = 0; i < 3; ++i)
            {
                auto* k = countKeys.add (new RackKey (String (i + 2)));
                k->onClick = [this, i] { bandsAtt.setValueAsCompleteGesture ((float) i); };
                addAndMakeVisible (k);
            }
            const char* phaseLabels[] = { "MIN", "LIN" };
            for (int i = 0; i < 2; ++i)
            {
                auto* k = phaseKeys.add (new RackKey (phaseLabels[i]));
                k->onClick = [this, i] { phaseAtt.setValueAsCompleteGesture ((float) i); };
                addAndMakeVisible (k);
            }
            for (auto* keys : { &modeKeys, &countKeys, &phaseKeys })
                for (auto* k : *keys)
                {
                    k->inWell = true;
                    k->setLookAndFeel (&headLnf);
                }
            sens.setLookAndFeel (&headLnf);
            power.setLookAndFeel (&powerLnf);
            presetBar.setLookAndFeel (&headLnf);
            pb::setTooltipKey (sens, "tip.sens");
            sens.onValueChange = [this] { repaint (46, 120, 300, 20); };
            addChildComponent (sens);

            power.onClick = [this] { bypassAtt.setValueAsCompleteGesture (power.getToggleState() ? 0.0f : 1.0f); };
            addAndMakeVisible (power);
            latency.fontSize = 15.0f;
            latency.justification = Justification::centredRight;
            addAndMakeVisible (latency);
            addAndMakeVisible (presetBar);   // Presets: Aufteilung und Band-Regler (die Plugin-Ketten bleiben)

            // Kein Sprachknopf: die Sprache kommt aus der Faderhaus-App (%APPDATA%\Faderhaus\settings.json, pluginLanguage)

            addAndMakeVisible (spectrum);

            for (int b = 0; b < split::maxBands; ++b)
            {
                auto* m = modules.add (new BandModule (proc, b));
                m->add.onClick = [this, b] { browser.show (b); };
                addChildComponent (m);
            }

            addChildComponent (browser);

            proc.engine.addChangeListener (this);
            applyTexts();
            modeAtt.sendInitialUpdate();
            bandsAtt.sendInitialUpdate();
            phaseAtt.sendInitialUpdate();
            bypassAtt.sendInitialUpdate();
            refreshChains();
            layoutBands();
            startTimerHz (30);
        }

        ~RackView() override
        {
            stopTimer();
            proc.engine.removeChangeListener (this);
            for (auto* keys : { &modeKeys, &countKeys, &phaseKeys })
                for (auto* k : *keys)
                    k->setLookAndFeel (nullptr);
            for (auto* c : std::initializer_list<Component*> { &modeWell, &countWell, &phaseWell, &sens, &power, &presetBar })
                c->setLookAndFeel (nullptr);
        }

        static Colour headColour() { return Colour (0xfff5a524); }   // Schema §7d: Kopf #F5A524

        ds::AluLookAndFeel headLnf;    // Kopf: Hell-Tokens fest (vor den Bedienelementen)
        ds::AluLookAndFeel powerLnf;   // Bypass: Symbol leuchtet grün wie die LED „Aktiv“
        PluginBrowser browser;

        void paint (Graphics& g) override
        {
            const auto all = getLocalBounds().toFloat();
            background.draw (g, all, (isTest ? 1 : 0) + 2 * languageStamp(), [this, all] (Graphics& ig) { paintStatic (ig, all); });

            // Einheit 1 – Beschriftungen, die vom Zustand abhängen
            const bool ts = proc.mode() == split::Mode::transient;
            if (ts)
            {
                eng (g, pb::tr ("label.sens"), Rectangle<float> (182.0f, 122.0f, 120.0f, 14.0f));
                lcdSmall (g, 346.0f, 122.0f, String (roundToInt (sens.getValue() * 100.0f)) + " %", false);
            }
            else
            {
                eng (g, "Phase", Rectangle<float> (182.0f, 122.0f, 120.0f, 11.0f));
            }

            // LEDs Aktiv / Bypass
            const bool byp = power.getToggleState();
            ds::alu::drawLed (g, { 1011.5f, 42.5f }, ! byp, col::ledOn, headLnf.theme());
            ds::alu::drawLed (g, { 1011.5f, 61.5f }, byp, col::mute, headLnf.theme());
        }

        void resized() override
        {
            // Einheit 1 links
            // Tastenfeld-Reihen (Mulde mit erhabenen Tasten)
            modeWell.setBounds (44, 80, 304, 34);
            countWell.setBounds (44, 136, 124, 34);
            phaseWell.setBounds (180, 136, 168, 34);
            for (int i = 0; i < 4; ++i)
                modeKeys[i]->setBounds (KeyWell::keyBounds (modeWell.getBounds(), i, 4));
            for (int i = 0; i < 3; ++i)
                countKeys[i]->setBounds (KeyWell::keyBounds (countWell.getBounds(), i, 3));
            for (int i = 0; i < 2; ++i)
                phaseKeys[i]->setBounds (KeyWell::keyBounds (phaseWell.getBounds(), i, 2));
            sens.setBounds (180, 142, 168, 24);

            spectrum.setBounds (366, 22, 548, 184);
            power.setBounds (934, 22, 60, 60);
            latency.setBounds (934, 134, 200, 26);
            presetBar.setBounds (934, 168, 200, 30);

            layoutBands();
            browser.setBounds (getLocalBounds());
        }

    private:
        RangedAudioParameter& rangedParam (const String& id)
        {
            auto* p = dynamic_cast<RangedAudioParameter*> (proc.params.getParameter (id));
            jassert (p != nullptr);
            return *p;
        }

        /** Texte, die nicht über einen Schlüssel an der Komponente hängen (Platzhalter, Zahlen). */
        void applyTexts()
        {
            const char* modeTips[] = { "tip.modeFreq", "tip.modeMs", "tip.modeLr", "tip.modeTs" };
            for (int i = 0; i < modeKeys.size(); ++i)
                modeKeys[i]->setTooltip (pb::tr (modeTips[i]));
            for (int i = 0; i < countKeys.size(); ++i)
                countKeys[i]->setTooltip (pb::tr ("tip.bands", i + 2));
            phaseKeys[0]->setTooltip (pb::tr ("tip.phaseMin"));
            phaseKeys[1]->setTooltip (pb::tr ("tip.phaseLin", String (Splitter::linearLatency * 1000.0 / 48000.0, 0)));
            spectrum.setTooltip (pb::tr ("tip.spectrum"));
            power.setTooltip (pb::tr ("tip.power"));
        }

        void languageChanged() override
        {
            applyTexts();
            refreshChains();               // Plugin-Karten neu (Tooltips, Texte)
            pb::applyLanguage (*this);     // Schlüssel-Beschriftungen, resized(), repaint()
            repaint();
        }

        void paintStatic (Graphics& g, Rectangle<float> all)
        {
            drawRails (g, all);

            // Einheit 1
            const auto u1 = Rectangle<float> (6.0f, 6.0f, 1168.0f, 216.0f);
            drawAlu (g, u1);
            for (auto c : { Point<float> (22.5f, 26.5f), Point<float> (22.5f, 201.5f), Point<float> (1157.5f, 26.5f), Point<float> (1157.5f, 201.5f) })
                drawScrew (g, c, 13.0f);

            // Faderhaus-Marke (fh-kuerzel-20.svg, 24 px) statt "PB", geprägt wie der Name daneben
            {
                static const Path mark = Drawable::parseSVGPath (
                    "M2.5 8.35C2.5 7.88 2.83 7.3 3.23 7.06L9.38 3.37C9.72 3.17 10.28 3.17 10.62 3.37L16.77 7.06C17.17 7.3 17.5 7.88 17.5 8.35"
                    "V14.35C17.5 15.26 16.76 16 15.85 16H4.15C3.24 16 2.5 15.26 2.5 14.35ZM7 10.5C6.45 10.5 6 10.95 6 11.5C6 12.05 6.45 12.5 7 12.5"
                    "H13C13.55 12.5 14 12.05 14 11.5C14 10.95 13.55 10.5 13 10.5ZM11 17.25V18.5C11 19.05 10.55 19.5 10 19.5C9.45 19.5 9 19.05 9 18.5"
                    "V17.25ZM10 0.5C10.55 0.5 11 0.95 11 1.5V2.02L10.81 1.9C10.37 1.61 9.63 1.61 9.19 1.9L9 2.02V1.5C9 0.95 9.45 0.5 10 0.5Z");
                const auto mt = AffineTransform::scale (24.0f / 20.0f).translated (46.0f, 39.0f - 12.0f);
                g.setColour (Colours::white.withAlpha (0.55f));
                g.fillPath (mark, mt.translated (0.0f, 1.0f));
                g.setColour (col::ink);
                g.fillPath (mark, mt);
            }
            const float nameX = 46.0f + 24.0f + 9.0f;
            g.setFont (font (Face::condBold, 32.0f, 0.06f));
            rack::text (g, "SPLIT", Rectangle<float> (nameX, 22.0f, 200.0f, 34.0f), Justification::centredLeft, col::ink, Colours::white.withAlpha (0.55f), 1.0f);
            float lineX = nameX + std::ceil (textWidth (font (Face::condBold, 32.0f, 0.06f), "SPLIT")) + 10.0f;
            if (isTest)
            {
                const auto f = font (Face::condSemi, 10.0f, 0.14f);
                const float bw = std::ceil (textWidth (f, "TEST")) + 10.0f;
                const auto br = Rectangle<float> (lineX, 39.0f - 9.0f, bw, 18.0f);
                g.setColour (Colour (0xff5a5e63));
                g.drawRoundedRectangle (br.reduced (0.5f), 2.0f, 1.0f);
                eng (g, "TEST", br, Justification::centred, 10.0f, Colour (0xff33363a));
                lineX = br.getRight() + 10.0f;
            }
            g.setColour (Colours::black.withAlpha (0.25f));
            g.fillRect (lineX, 39.0f, 346.0f - lineX, 1.0f);
            g.setColour (Colours::white.withAlpha (0.5f));
            g.fillRect (lineX, 40.0f, 346.0f - lineX, 1.0f);

            eng (g, pb::tr ("label.split"), Rectangle<float> (46.0f, 66.0f, 200.0f, 11.0f));
            eng (g, pb::tr ("label.bands"), Rectangle<float> (46.0f, 122.0f, 120.0f, 11.0f));

            eng (g, pb::tr ("label.active"), Rectangle<float> (1022.0f, 37.0f, 80.0f, 11.0f));
            eng (g, "Bypass", Rectangle<float> (1022.0f, 56.0f, 80.0f, 11.0f));
            eng (g, pb::tr ("kit.latency"), Rectangle<float> (934.0f, 118.0f, 100.0f, 11.0f));

            // Einheit 2
            const auto u2 = Rectangle<float> (6.0f, 228.0f, 1168.0f, 470.0f);
            drawSteel (g, u2);
            for (auto c : { Point<float> (21.5f, 248.5f), Point<float> (21.5f, 677.5f), Point<float> (1158.5f, 248.5f), Point<float> (1158.5f, 677.5f) })
                drawScrew (g, c, 13.0f);
            drawChassisWell (g, Rectangle<float> (36.0f, 238.0f, 1108.0f, 450.0f));
        }

        void layoutBands()
        {
            const int n = proc.activeBands();
            const float x0 = 44.0f, total = 1092.0f, gap = 8.0f;
            const float w = (total - gap * (float) (n - 1)) / (float) n;
            for (int b = 0; b < split::maxBands; ++b)
            {
                modules[b]->setVisible (b < n);
                if (b < n)
                {
                    modules[b]->setBounds (Rectangle<float> (x0 + (float) b * (w + gap), 246.0f, w, 434.0f).toNearestInt());
                    modules[b]->setLook (n);
                }
            }
            shownBands = n;
            shownMode = proc.mode();
        }

        void updateKeys()
        {
            const int mode = jlimit (0, 3, roundToInt (proc.params.getRawParameterValue ("mode")->load()));
            const int bands = jlimit (0, 2, roundToInt (proc.params.getRawParameterValue ("bands")->load()));
            const int phase = jlimit (0, 1, roundToInt (proc.params.getRawParameterValue ("phase")->load()));
            const bool freq = mode == 0;
            for (int i = 0; i < 4; ++i)
                modeKeys[i]->setToggleState (i == mode, dontSendNotification);
            for (int i = 0; i < 3; ++i)
            {
                countKeys[i]->setLocked (! freq);
                countKeys[i]->setToggleState (freq && i == bands, dontSendNotification);
            }
            for (int i = 0; i < 2; ++i)
            {
                phaseKeys[i]->setLocked (! freq);
                phaseKeys[i]->setToggleState (freq && i == phase, dontSendNotification);
                phaseKeys[i]->setVisible (mode != 3);
            }
            phaseWell.setVisible (mode != 3);
            sens.setVisible (mode == 3);
            repaint (46, 118, 300, 52);
            spectrum.repaint();
            for (auto* m : modules)
                m->repaint();
        }

        void updateBypass()
        {
            const bool byp = proc.getBypassParameter()->getValue() > 0.5f;
            power.setToggleState (byp, dontSendNotification);
            for (auto* m : modules)
                m->setAlpha (byp ? 0.5f : 1.0f);
            repaint (1000, 30, 40, 40);
        }

        void changeListenerCallback (ChangeBroadcaster*) override { refreshChains(); }

        void refreshChains()
        {
            for (auto* m : modules)
                m->refreshChain();
        }

        void timerCallback() override
        {
            const auto s = proc.currentSettings();
            const int n = split::activeBands (s.split.mode, s.split.numBands);
            bool anySolo = false;
            for (int b = 0; b < n; ++b)
                anySolo = anySolo || s.bands[(size_t) b].solo;

            std::array<float, split::maxBands> pre {};
            for (int b = 0; b < split::maxBands; ++b)
            {
                pre[(size_t) b] = proc.engine.meters[(size_t) b].pre.exchange (0.0f);
                const float post = proc.engine.meters[(size_t) b].post.exchange (0.0f);
                const auto& bs = s.bands[(size_t) b];
                modules[b]->setLevels (pre[(size_t) b], post, bs.mute || (anySolo && ! bs.solo));
            }
            spectrum.pushLevels (pre);   // gezeichnet wird im Bildtakt

            const int lat = proc.getLatencySamples();
            const double sr = proc.getProcessingSampleRate();
            latency.setText (String (lat) + String::fromUTF8 (" SMP · ") + String (sr > 0.0 ? lat * 1000.0 / sr : 0.0, 2) + " ms");

            if (n != shownBands || proc.mode() != shownMode)
            {
                layoutBands();
                for (auto* m : modules)
                    m->repaint();
            }
        }

        SplitProcessor& proc;
        bool isTest = false;
        SpectrumDisplay spectrum;
        OwnedArray<RackKey> modeKeys, countKeys, phaseKeys;
        KeyWell modeWell, countWell, phaseWell;
        HFader sens;
        PowerButton power;
        LcdLabel latency { 15.0f };
        pb::PresetBar presetBar { proc.presets() };
        OwnedArray<BandModule> modules;
        ParameterAttachment modeAtt, bandsAtt, phaseAtt, bypassAtt;
        Cached background;
        int shownBands = 0;
        split::Mode shownMode = split::Mode::frequency;
    };

    //==============================================================================
    class RackEditor : public AudioProcessorEditor
    {
    public:
        explicit RackEditor (SplitProcessor& p) : AudioProcessorEditor (&p), view (p)
        {
            setLookAndFeel (&laf);
            addAndMakeVisible (view);
            view.setBounds (0, 0, baseW, baseH);
            setResizable (true, true);
            setResizeLimits (baseW / 2, baseH / 2, baseW * 2, baseH * 2);
            if (auto* c = getConstrainer())
                c->setFixedAspectRatio ((double) baseW / (double) baseH);
            setSize (baseW, baseH);

            // Nur für Vorschaubilder: Auswahl offen zeigen
            if (SystemStats::getEnvironmentVariable ("PB_SPLIT_BROWSER", {}) == "1")
                view.browser.show (0);
        }

        ~RackEditor() override { setLookAndFeel (nullptr); }

        void resized() override
        {
            view.setTransform (AffineTransform::scale ((float) getWidth() / (float) baseW));
        }

        void paint (Graphics& g) override { g.fillAll (Colour (0xff08090a)); }

    private:
        RackLookAndFeel laf;
        TooltipWindow tooltips { this, 600 };
        RackView view;
    };
}

juce::AudioProcessorEditor* createRackEditor (SplitProcessor& p)
{
    return new splitrack::RackEditor (p);
}
