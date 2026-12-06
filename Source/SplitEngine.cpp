#include "SplitEngine.h"
#include "PbI18n.h"

using namespace juce;

namespace split
{
    //==============================================================================
    struct Engine::Snapshot
    {
        struct Entry
        {
            AudioPluginInstance* plugin = nullptr;
            int channels = 2;
            bool monoIn = false, monoOut = false;   // Mono-Plugin: bekommt die Mitte, Ausgang auf beide Seiten
        };
        std::array<std::vector<Entry>, maxBands> chains;
        std::array<int, maxBands> latency {};
        std::vector<std::shared_ptr<Slot>> keep;      // hält die Plugins am Leben, solange der Snapshot lebt
        uint64 seq = 0;
    };

    namespace
    {
        /** Latenz, mit der ein Platz in der Kette zählt: übersprungene Plätze (fehlt, oder Bypass ohne
            eigenen Bypass-Parameter des Plugins) zählen nicht. */
        bool isProcessed (const Slot& s)
        {
            if (s.plugin == nullptr)
                return false;
            return ! s.bypassed.load() || s.plugin->getBypassParameter() != nullptr;
        }

    }

    //==============================================================================
    void Engine::DelayLine::prepare()
    {
        for (auto& b : buf)
            b.assign ((size_t) size, 0.0f);
        pos = 0;
    }

    void Engine::DelayLine::reset()
    {
        for (auto& b : buf)
            std::fill (b.begin(), b.end(), 0.0f);
        pos = 0;
    }

    void Engine::DelayLine::process (float* const* io, int n, int delay)
    {
        delay = jlimit (0, size - 1, delay);
        if (delay == 0)
        {
            // trotzdem schreiben, damit ein späterer Wechsel auf > 0 sauberen Verlauf hat
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i)
                    buf[(size_t) ch][(size_t) ((pos + i) & mask)] = io[ch][i];
            pos = (pos + n) & mask;
            return;
        }

        for (int ch = 0; ch < 2; ++ch)
        {
            auto* b = buf[(size_t) ch].data();
            for (int i = 0; i < n; ++i)
            {
                const int w = (pos + i) & mask;
                b[w] = io[ch][i];
                io[ch][i] = b[(w - delay) & mask];
            }
        }
        pos = (pos + n) & mask;
    }

    //==============================================================================
    Engine::Engine()
    {
        prepare (44100.0, 512);
    }

    Engine::~Engine()
    {
        // Audio läuft nicht mehr: alles freigeben (Plugins zuletzt, sie hängen an den Snapshots/dem Modell)
        pending.store (nullptr);
        current = nullptr;
        published.clear();
        for (auto& band : model)
            band.clear();
    }

    void Engine::prepare (double newSampleRate, int maxBlockSize)
    {
        const ScopedLock sl (modelLock);

        sampleRate.store (newSampleRate);
        blockSize = jmax (16, maxBlockSize);

        splitter.prepare (newSampleRate, blockSize);
        for (auto& b : bandIn)
            b.setSize (2, blockSize, false, true, false);
        work.setSize (maxPluginChannels, blockSize, false, true, false);
        dryBuf.setSize (2, blockSize, false, true, false);
        out.setSize (2, blockSize, false, true, false);
        midi.ensureSize (2048);

        for (auto& bs : bandState)
        {
            bs.dry.prepare();
            bs.comp.prepare();
            for (auto* v : { &bs.gain, &bs.panL, &bs.panR, &bs.width, &bs.mix, &bs.gate })
                v->reset (newSampleRate, 0.03);
            for (auto* v : { &bs.delta, &bs.bypass })
                v->reset (newSampleRate, 0.02);
            bs.gain.setCurrentAndTargetValue (1.0f);
            bs.panL.setCurrentAndTargetValue (1.0f);
            bs.panR.setCurrentAndTargetValue (1.0f);
            bs.width.setCurrentAndTargetValue (1.0f);
            bs.mix.setCurrentAndTargetValue (1.0f);
            bs.gate.setCurrentAndTargetValue (1.0f);
            bs.delta.setCurrentAndTargetValue (0.0f);
            bs.bypass.setCurrentAndTargetValue (0.0f);
        }
        snapSmoothers.store (true);

        // geladene Plugins auf die neue Rate/Blockgröße
        for (auto& band : model)
            for (auto& slot : band)
                if (slot->plugin != nullptr)
                {
                    slot->plugin->releaseResources();
                    String ignored;
                    prepareInstance (*slot->plugin, newSampleRate, blockSize, ignored);
                }
    }

    void Engine::reset()
    {
        snapSmoothers.store (true);
        splitter.reset();
        for (auto& bs : bandState)
        {
            bs.dry.reset();
            bs.comp.reset();
        }
        const ScopedLock sl (modelLock);
        for (auto& band : model)
            for (auto& slot : band)
                if (slot->plugin != nullptr)
                    slot->plugin->reset();
    }

    //==============================================================================
    // Audio-Thread

    void Engine::process (AudioBuffer<float>& io, const EngineSettings& s)
    {
        if (auto* next = pending.exchange (nullptr))
        {
            current = next;
            acknowledged.store (next->seq);
        }

        const int numChannels = jmin (2, io.getNumChannels());
        const int total = io.getNumSamples();
        if (numChannels == 0 || total == 0)
            return;

        analyzer.push (Analyzer::input, io);

        const int numBands = split::activeBands (s.split.mode, s.split.numBands);
        bool anySolo = false;
        for (int b = 0; b < numBands; ++b)
            anySolo = anySolo || s.bands[(size_t) b].solo;

        std::array<int, maxBands> latency {};
        int maxLatency = 0;
        for (int b = 0; b < numBands; ++b)
        {
            latency[(size_t) b] = current != nullptr ? current->latency[(size_t) b] : 0;
            maxLatency = jmax (maxLatency, latency[(size_t) b]);
        }

        for (int b = 0; b < numBands; ++b)
        {
            const auto& set = s.bands[(size_t) b];
            auto& st = bandState[(size_t) b];
            const float p = jlimit (-1.0f, 1.0f, set.pan);
            st.gain.setTargetValue (Decibels::decibelsToGain (set.gainDb, -100.0f));
            st.panL.setTargetValue (p > 0.0f ? 1.0f - p : 1.0f);   // Balance: Mitte = beide Seiten unverändert
            st.panR.setTargetValue (p < 0.0f ? 1.0f + p : 1.0f);
            st.width.setTargetValue (jlimit (0.0f, 2.0f, set.width));
            st.mix.setTargetValue (jlimit (0.0f, 1.0f, set.mix));
            st.gate.setTargetValue (set.mute || (anySolo && ! set.solo) ? 0.0f : 1.0f);
            st.delta.setTargetValue (set.delta ? 1.0f : 0.0f);
            st.bypass.setTargetValue (set.bypass ? 1.0f : 0.0f);
        }

        // nach prepare/reset ohne Überblendung starten
        if (snapSmoothers.exchange (false))
            for (auto& st : bandState)
                for (auto* v : { &st.gain, &st.panL, &st.panR, &st.width, &st.mix, &st.gate, &st.delta, &st.bypass })
                    v->setCurrentAndTargetValue (v->getTargetValue());

        std::array<float, maxBands> prePeak {}, postPeak {};

        for (int start = 0; start < total; start += blockSize)
        {
            const int n = jmin (blockSize, total - start);
            const float* in[2] = { io.getReadPointer (0, start), io.getReadPointer (numChannels > 1 ? 1 : 0, start) };

            splitter.process (in, n, bandIn, s.split);
            out.clear (0, 0, n);
            out.clear (1, 0, n);

            for (int b = 0; b < numBands; ++b)
            {
                auto& src = bandIn[(size_t) b];
                auto& st = bandState[(size_t) b];
                prePeak[(size_t) b] = jmax (prePeak[(size_t) b], src.getMagnitude (0, 0, n), src.getMagnitude (1, 0, n));

                // Kette
                work.copyFrom (0, 0, src, 0, 0, n);
                work.copyFrom (1, 0, src, 1, 0, n);
                if (current != nullptr)
                    for (auto& e : current->chains[(size_t) b])
                    {
                        for (int ch = 2; ch < e.channels; ++ch)
                            work.clear (ch, 0, n);
                        AudioBuffer<float> view (work.getArrayOfWritePointers(), e.channels, n);
                        midi.clear();
                        if (e.monoIn)
                        {
                            work.addFrom (0, 0, work, 1, 0, n);
                            work.applyGain (0, 0, n, 0.5f);
                        }
                        e.plugin->processBlock (view, midi);
                        if (e.monoOut)
                            work.copyFrom (1, 0, work, 0, 0, n);
                    }

                // trockenes Band, um die Kettenlatenz verzögert (für Mix, Delta, Bypass)
                dryBuf.copyFrom (0, 0, src, 0, 0, n);
                dryBuf.copyFrom (1, 0, src, 1, 0, n);
                st.dry.process (dryBuf.getArrayOfWritePointers(), n, latency[(size_t) b]);

                auto* w0 = work.getWritePointer (0);
                auto* w1 = work.getWritePointer (1);
                const auto* d0 = dryBuf.getReadPointer (0);
                const auto* d1 = dryBuf.getReadPointer (1);

                for (int i = 0; i < n; ++i)
                {
                    const float g = st.gain.getNextValue() * st.gate.getNextValue();
                    const float pl = st.panL.getNextValue(), pr = st.panR.getNextValue();
                    const float wd = st.width.getNextValue(), mx = st.mix.getNextValue();
                    const float dl = st.delta.getNextValue(), bp = st.bypass.getNextValue();

                    float a = w0[i], c = w1[i];
                    if (! std::isfinite (a)) a = 0.0f;   // ein Plugin, das NaN liefert, legt nicht alles lahm
                    if (! std::isfinite (c)) c = 0.0f;

                    // Veränderung durch die Kette, mit Mix und Bypass; Delta = nur die Veränderung
                    const float k = mx * (1.0f - bp);
                    float y0 = d0[i] * (1.0f - dl) + k * (a - d0[i]);
                    float y1 = d1[i] * (1.0f - dl) + k * (c - d1[i]);

                    if (wd != 1.0f)
                    {
                        const float mid = 0.5f * (y0 + y1), side = 0.5f * (y0 - y1) * wd;
                        y0 = mid + side;
                        y1 = mid - side;
                    }
                    w0[i] = y0 * pl * g;
                    w1[i] = y1 * pr * g;
                }

                postPeak[(size_t) b] = jmax (postPeak[(size_t) b], work.getMagnitude (0, 0, n), work.getMagnitude (1, 0, n));

                // Latenzausgleich: auf die längste Kette auffüllen
                st.comp.process (work.getArrayOfWritePointers(), n, maxLatency - latency[(size_t) b]);

                out.addFrom (0, 0, work, 0, 0, n);
                out.addFrom (1, 0, work, 1, 0, n);
            }

            if (numChannels == 2)
            {
                io.copyFrom (0, start, out, 0, 0, n);
                io.copyFrom (1, start, out, 1, 0, n);
            }
            else
            {
                io.copyFrom (0, start, out.getReadPointer (0), n, 0.5f);
                io.addFrom (0, start, out.getReadPointer (1), n, 0.5f);
            }
        }

        for (int b = 0; b < maxBands; ++b)
        {
            auto& m = meters[(size_t) b];
            if (prePeak[(size_t) b] > m.pre.load()) m.pre.store (prePeak[(size_t) b]);
            if (postPeak[(size_t) b] > m.post.load()) m.post.store (postPeak[(size_t) b]);
        }

        analyzer.push (Analyzer::output, io);
    }

    //==============================================================================
    // Message-Thread: Ketten

    bool Engine::prepareInstance (AudioPluginInstance& p, double sr, int bs, String& error)
    {
        if (p.getBusCount (true) == 0 || p.getBusCount (false) == 0)
        {
            error = pb::tr ("error.noIo");
            return false;
        }

        // Stereo bevorzugt; reine Mono-Plugins gehen auch (bekommen die Mitte, ihr Ausgang auf beide Seiten)
        const auto original = p.getBusesLayout();
        const auto tryLayout = [&p, &original] (const AudioChannelSet& in, const AudioChannelSet& out, bool disableAux)
        {
            auto layout = original;
            layout.inputBuses.getReference (0) = in;
            layout.outputBuses.getReference (0) = out;
            if (disableAux)
            {
                for (int i = 1; i < layout.inputBuses.size(); ++i)  layout.inputBuses.getReference (i) = AudioChannelSet::disabled();
                for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference (i) = AudioChannelSet::disabled();
            }
            return p.setBusesLayout (layout);
        };
        const auto stereo = AudioChannelSet::stereo(), mono = AudioChannelSet::mono();

        bool ok = false;
        for (auto [in, out] : { std::pair { stereo, stereo }, std::pair { mono, stereo }, std::pair { mono, mono } })
            for (bool disableAux : { true, false })
                ok = ok || tryLayout (in, out, disableAux);

        if (! ok)
            p.setBusesLayout (original);   // z.B. VST2 mit festem Layout: so lassen, wenn es passt

        const int mainIn = p.getMainBusNumInputChannels(), mainOut = p.getMainBusNumOutputChannels();
        if (mainIn < 1 || mainIn > 2 || mainOut < 1 || mainOut > 2)
        {
            error = pb::tr ("error.channels", mainIn, mainOut);
            return false;
        }

        if (p.getTotalNumInputChannels() > maxPluginChannels || p.getTotalNumOutputChannels() > maxPluginChannels)
        {
            error = pb::tr ("error.tooManyChannels");
            return false;
        }

        p.setRateAndBufferSizeDetails (sr, bs);
        p.prepareToPlay (sr, bs);
        return true;
    }

    std::shared_ptr<Slot> Engine::addPlugin (int band, std::unique_ptr<AudioPluginInstance> plugin, int index, String& error)
    {
        if (plugin == nullptr || ! isPositiveAndBelow (band, maxBands))
        {
            error = pb::tr ("error.noPlugin");
            return {};
        }

        std::shared_ptr<Slot> slot;
        {
            const ScopedLock sl (modelLock);
            if (! prepareInstance (*plugin, sampleRate.load(), blockSize, error))
                return {};

            slot = std::make_shared<Slot> (nextSlotId++);
            slot->description = plugin->getPluginDescription();
            slot->latency = plugin->getLatencySamples();
            slot->plugin = std::move (plugin);

            auto& chainRef = model[(size_t) band];
            if (index < 0 || index > (int) chainRef.size())
                index = (int) chainRef.size();
            chainRef.insert (chainRef.begin() + index, slot);
        }
        publish();
        return slot;
    }

    std::shared_ptr<Slot> Engine::takeSlot (int slotId)
    {
        const ScopedLock sl (modelLock);
        for (auto& band : model)
            for (auto it = band.begin(); it != band.end(); ++it)
                if ((*it)->id == slotId)
                {
                    auto slot = *it;
                    band.erase (it);
                    return slot;
                }
        return {};
    }

    void Engine::removeSlot (int slotId)
    {
        if (findSlot (slotId) == nullptr)
            return;
        if (onSlotRemoved)
            onSlotRemoved (slotId);

        takeSlot (slotId);
        publish();   // das Plugin selbst wird freigegeben, sobald der Audio-Thread den alten Snapshot losgelassen hat
    }

    void Engine::moveSlot (int slotId, int band, int index)
    {
        if (! isPositiveAndBelow (band, maxBands))
            return;
        auto slot = takeSlot (slotId);
        if (slot == nullptr)
            return;
        {
            const ScopedLock sl (modelLock);
            auto& chainRef = model[(size_t) band];
            index = jlimit (0, (int) chainRef.size(), index < 0 ? (int) chainRef.size() : index);
            chainRef.insert (chainRef.begin() + index, slot);
        }
        publish();
    }

    void Engine::setBypassed (int slotId, bool shouldBypass)
    {
        auto slot = findSlot (slotId);
        if (slot == nullptr)
            return;
        slot->bypassed.store (shouldBypass);
        if (slot->plugin != nullptr)
            if (auto* bp = slot->plugin->getBypassParameter())
                bp->setValueNotifyingHost (shouldBypass ? 1.0f : 0.0f);   // eigener Bypass des Plugins: Latenz bleibt gleich
        publish();
    }

    void Engine::clearAll()
    {
        std::vector<int> ids;
        {
            const ScopedLock sl (modelLock);
            for (auto& band : model)
                for (auto& slot : band)
                    ids.push_back (slot->id);
        }
        if (onSlotRemoved)
            for (auto id : ids)
                onSlotRemoved (id);
        {
            const ScopedLock sl (modelLock);
            for (auto& band : model)
                band.clear();
        }
        publish();
    }

    std::vector<std::shared_ptr<Slot>> Engine::chain (int band) const
    {
        const ScopedLock sl (modelLock);
        return isPositiveAndBelow (band, maxBands) ? model[(size_t) band] : std::vector<std::shared_ptr<Slot>>();
    }

    std::shared_ptr<Slot> Engine::findSlot (int slotId) const
    {
        const ScopedLock sl (modelLock);
        for (auto& band : model)
            for (auto& slot : band)
                if (slot->id == slotId)
                    return slot;
        return {};
    }

    int Engine::bandOf (int slotId) const
    {
        const ScopedLock sl (modelLock);
        for (int b = 0; b < maxBands; ++b)
            for (auto& slot : model[(size_t) b])
                if (slot->id == slotId)
                    return b;
        return -1;
    }

    int Engine::chainLatency (int band) const
    {
        const ScopedLock sl (modelLock);
        int sum = 0;
        if (isPositiveAndBelow (band, maxBands))
            for (auto& slot : model[(size_t) band])
                if (isProcessed (*slot))
                    sum += slot->latency;
        return jmin (sum, maxChainLatency);
    }

    int Engine::totalLatency (const Splitter::Settings& s) const
    {
        int longest = 0;
        for (int b = 0; b < split::activeBands (s.mode, s.numBands); ++b)
            longest = jmax (longest, chainLatency (b));
        return Splitter::latencyFor (s) + longest;
    }

    //==============================================================================
    // Snapshots

    void Engine::publish()
    {
        auto snap = std::make_unique<Snapshot>();
        snap->seq = nextSeq++;
        double longestTail = 0.0;

        {
            const ScopedLock sl (modelLock);
            for (int b = 0; b < maxBands; ++b)
            {
                int lat = 0;
                for (auto& slot : model[(size_t) b])
                {
                    snap->keep.push_back (slot);
                    if (! isProcessed (*slot))
                        continue;

                    Snapshot::Entry e;
                    e.plugin = slot->plugin.get();
                    e.monoIn = e.plugin->getMainBusNumInputChannels() == 1;
                    e.monoOut = e.plugin->getMainBusNumOutputChannels() == 1;
                    e.channels = jlimit (2, maxPluginChannels,
                                         jmax (e.plugin->getTotalNumInputChannels(), e.plugin->getTotalNumOutputChannels()));
                    snap->chains[(size_t) b].push_back (e);
                    lat += slot->latency;
                    longestTail = jmax (longestTail, e.plugin->getTailLengthSeconds());
                }
                snap->latency[(size_t) b] = jmin (lat, maxChainLatency);
            }

        }
        tail.store (longestTail);

        auto* raw = snap.get();
        published.push_back (std::move (snap));
        if (auto* old = pending.exchange (raw))
        {
            // nie beim Audio-Thread angekommen -> sofort weg
            published.erase (std::remove_if (published.begin(), published.end(),
                                             [old] (const std::unique_ptr<Snapshot>& p) { return p.get() == old; }),
                             published.end());
        }
        collectGarbage();
        sendChangeMessage();
    }

    void Engine::collectGarbage()
    {
        const auto ack = acknowledged.load();
        const auto* waiting = pending.load();
        published.erase (std::remove_if (published.begin(), published.end(),
                                         [ack, waiting] (const std::unique_ptr<Snapshot>& p)
                                         { return p->seq < ack && p.get() != waiting; }),
                         published.end());
    }

    bool Engine::poll()
    {
        bool changed = false;
        {
            const ScopedLock sl (modelLock);
            for (auto& band : model)
                for (auto& slot : band)
                    if (slot->plugin != nullptr)
                    {
                        const int lat = slot->plugin->getLatencySamples();
                        if (lat != slot->latency)
                        {
                            slot->latency = lat;
                            changed = true;
                        }
                    }
        }
        if (changed)
            publish();
        else
            collectGarbage();
        return changed;
    }

    //==============================================================================
    // Zustand

    std::unique_ptr<XmlElement> Engine::saveState() const
    {
        auto xml = std::make_unique<XmlElement> ("SPLITCHAINS");
        xml->setAttribute ("version", 1);

        const ScopedLock sl (modelLock);
        for (int b = 0; b < maxBands; ++b)
        {
            auto* bandXml = xml->createNewChildElement ("BAND");
            bandXml->setAttribute ("index", b);
            for (auto& slot : model[(size_t) b])
            {
                auto* s = bandXml->createNewChildElement ("SLOT");
                s->setAttribute ("id", slot->id);
                s->setAttribute ("bypass", slot->bypassed.load());
                s->addChildElement (slot->description.createXml().release());

                MemoryBlock state;
                if (slot->plugin != nullptr)
                    slot->plugin->getStateInformation (state);
                else
                    state = slot->missingState;   // Platzhalter: Daten unverändert zurückschreiben
                s->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
            }
        }

        return xml;
    }

    void Engine::restoreState (const XmlElement& xml, const Factory& factory)
    {
        clearAll();

        const double sr = sampleRate.load();

        for (auto* bandXml : xml.getChildWithTagNameIterator ("BAND"))
        {
            const int b = bandXml->getIntAttribute ("index", -1);
            if (! isPositiveAndBelow (b, maxBands))
                continue;

            for (auto* s : bandXml->getChildWithTagNameIterator ("SLOT"))
            {
                PluginDescription desc;
                if (auto* d = s->getChildByName ("PLUGIN"))
                    desc.loadFromXml (*d);

                MemoryBlock state;
                if (auto* st = s->getChildByName ("STATE"))
                    state.fromBase64Encoding (st->getAllSubText().trim());

                String error;
                std::unique_ptr<AudioPluginInstance> instance;
                if (factory != nullptr && desc.fileOrIdentifier.isNotEmpty())
                    instance = factory (desc, sr, blockSize, error);

                std::shared_ptr<Slot> slot;
                if (instance != nullptr)
                {
                    if (state.getSize() > 0)
                        instance->setStateInformation (state.getData(), (int) state.getSize());
                    slot = addPlugin (b, std::move (instance), -1, error);
                }

                if (slot == nullptr)
                {
                    // Platzhalter: Name und Daten bleiben, nichts wird verarbeitet
                    const ScopedLock sl (modelLock);
                    slot = std::make_shared<Slot> (nextSlotId++);
                    slot->description = desc;
                    slot->missingState = state;
                    slot->problem = desc.pluginFormatName == "Demo" ? String()   // nur für Vorschaubilder
                                  : error.isNotEmpty() ? error : pb::tr ("error.notFound");
                    model[(size_t) b].push_back (slot);
                }

                slot->bypassed.store (s->getBoolAttribute ("bypass"));
                if (slot->plugin != nullptr && slot->bypassed.load())
                    if (auto* bp = slot->plugin->getBypassParameter())
                        bp->setValueNotifyingHost (1.0f);
            }
        }

        // Ältere Projekte enthalten noch MACRO-Einträge (Makros gibt es nicht mehr): werden übergangen.
        publish();
    }
}
