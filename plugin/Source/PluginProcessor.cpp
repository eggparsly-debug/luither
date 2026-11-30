#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"

LuitherProcessor::LuitherProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    queue.reserve (256); working.reserve (256);
    // host parameters from params.json (generated from hostparams.js, the same list the page uses)
    auto defs = juce::JSON::parse (juce::String::fromUTF8 (BinaryData::params_json, BinaryData::params_jsonSize));
    pedalDefs = defs["pedals"];
    if (auto* arr = defs["params"].getArray())
        for (auto& d : *arr)
        {
            HostParam hp; hp.id = d["id"].toString(); auto path = juce::StringArray::fromTokens (d["path"].toString(), ".", "");
            hp.kind = path[0].toStdString(); hp.key = path.size() > 1 ? path[1].toStdString() : "";
            if (hp.kind == "amp" && path.size() > 2) { hp.kind = path[1] == "head" ? "head" : "cab"; hp.key = path[2].toStdString(); }
            if (hp.kind == "ped") { hp.slot = path[1].getIntValue(); if (path[2] == "on") hp.key = "on"; else hp.knob = path[2].getIntValue(); }
            float mn = (float) (double) d["min"], mx = (float) (double) d["max"], df = (float) (double) d["def"], st = (float) (double) d["step"];
            juce::ParameterID pid { hp.id, 1 };
            if ((bool) d["bool"]) { hp.isBool = true; hp.param = new juce::AudioParameterBool (pid, d["name"].toString(), df >= .5f); }
            else if ((bool) d["log"])
            {
                juce::NormalisableRange<float> r (mn, mx,
                    [] (float a, float b, float n) { return a * std::pow (b / a, n); },
                    [] (float a, float b, float v) { return std::log (v / a) / std::log (b / a); },
                    [st] (float a, float b, float v) { v = juce::jlimit (a, b, v); return st > 0 ? std::round (v / st) * st : v; });
                hp.param = new juce::AudioParameterFloat (pid, d["name"].toString(), r, juce::jlimit (mn, mx, df));
            }
            else hp.param = new juce::AudioParameterFloat (pid, d["name"].toString(), juce::NormalisableRange<float> (mn, mx, st), juce::jlimit (mn, mx, df));
            addParameter (hp.param); hostParams.push_back (hp);
        }
    for (auto& hp : hostParams) applied.push_back (hp.param->getValue());
    fromUi.assign (hostParams.size(), -1.f); gestureAt.assign (hostParams.size(), 0); inGesture.assign (hostParams.size(), 0);
}

// ── automation → engine (audio thread)
void LuitherProcessor::applyParam (HostParam& hp, double v)
{
    auto& e = *engine; const auto& k = hp.key;
    if (hp.kind == "syn") e.syn->p[k] = v;
    else if (hp.kind == "ex") { if (double* x = e.ex.key (k)) { *x = v; *e.exBase.key (k) = v; e.derive(); } }
    else if (hp.kind == "nk") { if (double* x = e.nk.key (k)) { *x = v; *e.nkBase.key (k) = v; e.derive(); if (k == "jawari") for (auto& s : e.S) s->calcG(); } }
    else if (hp.kind == "pk") { if (double* x = e.pk.key (k)) *x = v; }
    else if (hp.kind == "amp") { if (k == "on") e.rack->on = v >= .5; else if (k == "out") e.rack->out = luither::dbToLin (v); }
    else if (hp.kind == "head") { auto h = e.rack->head.h.isObject() ? e.rack->head.h.clone() : juce::var (new juce::DynamicObject()); h.getDynamicObject()->setProperty (juce::Identifier (k), k == "stages" ? std::round (v) : v); e.rack->head.set (h); }
    else if (hp.kind == "cab") { auto c = e.rack->cab.c.isObject() ? e.rack->cab.c.clone() : juce::var (new juce::DynamicObject()); c.getDynamicObject()->setProperty (juce::Identifier (k), v); e.rack->cab.set (c); }
    else if (hp.kind == "ped")
    {
        auto* p = e.rack->slot (hp.slot - 1); if (! p) return;
        if (k == "on") { p->on = v >= .5; return; }
        auto* defs = pedalDefs[juce::Identifier (p->type)].getArray(); if (! defs || hp.knob < 1 || hp.knob > defs->size()) return;
        auto& d = defs->getReference (hp.knob - 1); double mn = d["min"], mx = d["max"];
        double x = (bool) d["log"] ? mn * std::pow (mx / mn, v) : mn + (mx - mn) * v; if ((bool) d["round"]) x = std::round (x);
        p->p[d["key"].toString().toStdString()] = x; p->update();
    }
}

// ── page → host: real values; gestures so Cakewalk can record them
void LuitherProcessor::uiParams (const juce::var& list, bool silent)
{
    auto* arr = list.getArray(); if (! arr) return;
    auto now = juce::Time::getMillisecondCounter();
    for (auto& it : *arr)
    {
        auto id = it[0].toString(); double v = it[1];
        for (size_t i = 0; i < hostParams.size(); i++) if (hostParams[i].id == id)
        {
            auto* p = hostParams[i].param; float n = p->convertTo0to1 ((float) v); fromUi[i] = n;
            if (std::abs (p->getValue() - n) < 1e-7f) break;
            if (! silent && ! inGesture[i]) { p->beginChangeGesture(); inGesture[i] = 1; }
            p->setValueNotifyingHost (n); gestureAt[i] = now; break;
        }
    }
    paramsSynced = true;
}
void LuitherProcessor::endIdleGestures()
{
    auto now = juce::Time::getMillisecondCounter();
    for (size_t i = 0; i < hostParams.size(); i++) if (inGesture[i] && now - gestureAt[i] > 250) { hostParams[i].param->endChangeGesture(); inGesture[i] = 0; }
}
juce::var LuitherProcessor::currentParams() const
{
    juce::Array<juce::var> out; for (auto& hp : hostParams) { juce::Array<juce::var> pr { hp.id, realValue (hp) }; out.add (pr); } return out;
}
int LuitherProcessor::popParamChanges (std::pair<int, float>* out, int max)
{
    int s1, n1, s2, n2; pFifo.prepareToRead (max, s1, n1, s2, n2);
    for (int i = 0; i < n1; i++) out[i] = pBuf[(size_t) (s1 + i)];
    for (int i = 0; i < n2; i++) out[n1 + i] = pBuf[(size_t) (s2 + i)];
    pFifo.finishedRead (n1 + n2); return n1 + n2;
}

bool LuitherProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    auto o = l.getMainOutputChannelSet();
    return o == juce::AudioChannelSet::stereo() || o == juce::AudioChannelSet::mono();
}

// the messages that make up an instrument, in the order they're replayed into a fresh engine
static const char* STATE_KEYS[] = { "sdefs", "ex", "nk", "pk", "strings", "modes", "synth", "amp" };

void LuitherProcessor::prepareToPlay (double sampleRate, int)
{
    if (engine && std::abs (sampleRate - currentRate) < 1) return;
    currentRate = sampleRate;
    engine = std::make_unique<luither::Engine> (sampleRate);
    const juce::ScopedLock sl (stateLock);
    for (auto* k : STATE_KEYS) if (auto it = lastMsg.find (k); it != lastMsg.end()) engine->msg (it->second);
    if (paramsSynced) for (size_t i = 0; i < hostParams.size(); i++) { applied[i] = hostParams[i].param->getValue(); applyParam (hostParams[i], hostParams[i].param->convertFrom0to1 (applied[i])); }
}

void LuitherProcessor::uiMessage (const juce::var& m)
{
    auto t = m["t"].toString();
    if (t == "purity")
    {
        auto v = m["v"]; purityRoot = (int) v["root"];
        std::array<bool, 12> sc {}; if (auto* a = v["set"].getArray()) for (auto& x : *a) { int i = ((int) x % 12 + 12) % 12; sc[(size_t) i] = true; }
        purityScale = sc; purityOn = (bool) v["on"];
        const juce::ScopedLock sl (stateLock); lastMsg["purity"] = m; return;
    }
    if (t == "synth")
    {   // the page sends whole patches and single-knob updates; keep the merged patch for saving
        const juce::ScopedLock sl (stateLock); auto& st = lastMsg["synth"];
        if (! st.isObject()) { auto* o = new juce::DynamicObject(); auto* v = new juce::DynamicObject(); v->setProperty ("p", new juce::DynamicObject()); v->setProperty ("o", new juce::DynamicObject()); v->setProperty ("mods", juce::Array<juce::var>()); o->setProperty ("t", "synth"); o->setProperty ("v", juce::var (v)); st = juce::var (o); }
        auto v = m["v"], sv = st["v"];
        for (auto* part : { "p", "o" }) if (auto* src = v[part].getDynamicObject()) for (auto& kv : src->getProperties()) sv[part].getDynamicObject()->setProperty (kv.name, kv.value);
        if (v.hasProperty ("mods")) sv.getDynamicObject()->setProperty ("mods", v["mods"]);
    }
    else if (t != "on" && t != "off" && t != "sus" && t != "bend" && t != "panic" && t != "mw")
    { const juce::ScopedLock sl (stateLock); lastMsg[t.toStdString()] = m; }
    const juce::SpinLock::ScopedLockType sl (queueLock);
    queue.push_back (m);
}

void LuitherProcessor::applyQueued()
{
    { const juce::SpinLock::ScopedTryLockType sl (queueLock); if (! sl.isLocked() || queue.empty()) return; working.swap (queue); }
    for (auto& m : working) engine->msg (m);
    working.clear();
}

double LuitherProcessor::snap (double n) const
{
    if (! purityOn) return n;
    auto in = [this] (double x) { int pc = (((int) x - purityRoot) % 12 + 12) % 12; return purityScale[(size_t) pc]; };
    for (int d = 0; d < 12; d++) { if (in (n + d)) return n + d; if (in (n - d)) return n - d; }
    return n;
}

// the mod wheel works even with the window closed: vibrato on plucked/struck strings, pressure on a bow, strength on e-bow / wind
void LuitherProcessor::modWheel (double v)
{
    auto& e = *engine; auto t = e.ex.type;
    if (t == luither::Ex::bow) e.ex.pressure = e.exBase.pressure = v;
    else if (t == luither::Ex::ebow) e.ex.ebow = e.exBase.ebow = v;
    else if (t == luither::Ex::wind) e.ex.wind = e.exBase.wind = v;
    else { e.ex.vibDepth = e.exBase.vibDepth = std::round (35 * v); e.ex.vibDelay = e.exBase.vibDelay = 0; }
    e.derive(); e.syn->src[luither::S_MW] = v;
}

void LuitherProcessor::handleMidi (const juce::MidiMessage& m)
{
    auto push = [this] (int kind, int a, float b) {
        int s1, n1, s2, n2; evFifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 > 0) evBuf[(size_t) s1] = { kind, a, b }; else if (n2 > 0) evBuf[(size_t) s2] = { kind, a, b };
        evFifo.finishedWrite (n1 + n2); };
    if (m.isNoteOn())
    {
        int k = m.getNoteNumber(); if (auto it = keyMap.find (k); it != keyMap.end()) engine->noteOff (it->second);
        double n = snap (k); keyMap[k] = n; engine->noteOn (n, m.getFloatVelocity()); push (0, k, m.getFloatVelocity());
    }
    else if (m.isNoteOff())
    {
        int k = m.getNoteNumber(); double n = k; if (auto it = keyMap.find (k); it != keyMap.end()) { n = it->second; keyMap.erase (it); }
        engine->noteOff (n); push (1, k, 0);
    }
    else if (m.isPitchWheel()) engine->bendSemis = ((m.getPitchWheelValue() - 8192) / 8192.0) * engine->nk.pbRange;
    else if (m.isController())
    {
        int cc = m.getControllerNumber(), val = m.getControllerValue();
        if (cc == 64) engine->setSus (val >= 64);
        else if (cc == 120 || cc == 123) { engine->panic(); keyMap.clear(); }
        else { if (cc == 1) modWheel (val / 127.0); push (2, cc, (float) val); }
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff()) { engine->panic(); keyMap.clear(); }
}

int LuitherProcessor::popHostEvents (HostEvent* out, int max)
{
    int s1, n1, s2, n2; evFifo.prepareToRead (max, s1, n1, s2, n2);
    for (int i = 0; i < n1; i++) out[i] = evBuf[(size_t) (s1 + i)];
    for (int i = 0; i < n2; i++) out[n1 + i] = evBuf[(size_t) (s2 + i)];
    evFifo.finishedRead (n1 + n2); return n1 + n2;
}

void LuitherProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int total = buffer.getNumSamples(), nch = buffer.getNumChannels();
    if (! engine) { buffer.clear(); return; }
    applyQueued();
    // synth tempo can follow the project ("DAW" box on the synth face)
    if (luither::flag (engine->syn->o, "tempo_daw"))
        if (auto* ph = getPlayHead()) if (auto pos = ph->getPosition()) if (auto bpm = pos->getBpm()) engine->syn->p["tempo"] = *bpm;
    for (size_t i = 0; i < hostParams.size(); i++)
    {
        float n = hostParams[i].param->getValue();
        if (n == applied[i]) continue;
        applied[i] = n; double v = hostParams[i].param->convertFrom0to1 (n); applyParam (hostParams[i], v);
        if (std::abs (n - fromUi[i]) > 1e-7f) // came from the host, not the page: show it there
        { int s1, n1, s2, n2; pFifo.prepareToWrite (1, s1, n1, s2, n2); if (n1 > 0) pBuf[(size_t) s1] = { (int) i, (float) v }; else if (n2 > 0) pBuf[(size_t) s2] = { (int) i, (float) v }; pFifo.finishedWrite (n1 + n2); }
    }
    float L[128], R[128];
    auto it = midi.begin(); int pos = 0;
    while (pos < total)
    {
        while (it != midi.end() && (*it).samplePosition <= pos) { handleMidi ((*it).getMessage()); ++it; }
        int next = it != midi.end() ? std::min (total, std::max (pos + 1, (*it).samplePosition)) : total;
        int n = std::min (128, next - pos);
        engine->process (L, R, n);
        if (nch >= 2) { buffer.copyFrom (0, pos, L, n); buffer.copyFrom (1, pos, R, n); }
        else if (nch == 1) { for (int i = 0; i < n; i++) L[i] = (L[i] + R[i]) * .5f; buffer.copyFrom (0, pos, L, n); }
        pos += n;
        if (++vizBlk >= 6) { vizBlk = 0; if (editorOpen) { auto v = engine->viz(); const juce::SpinLock::ScopedLockType sl (vizLock); vizPending = std::move (v); } }
    }
    for (; it != midi.end(); ++it) handleMidi ((*it).getMessage());
    for (int c = 2; c < nch; c++) buffer.clear (c, 0, total);
}

void LuitherProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto* o = new juce::DynamicObject(); auto* msgs = new juce::DynamicObject();
    { const juce::ScopedLock sl (stateLock); o->setProperty ("cfg", uiCfg); for (auto& [k, v] : lastMsg) msgs->setProperty (juce::Identifier (k), v); }
    o->setProperty ("msgs", juce::var (msgs)); o->setProperty ("version", 2);
    auto* pv = new juce::DynamicObject(); for (auto& hp : hostParams) pv->setProperty (hp.id, realValue (hp));
    o->setProperty ("params", juce::var (pv)); o->setProperty ("paramsValid", paramsSynced.load());
    juce::MemoryOutputStream out (destData, false); out << juce::JSON::toString (juce::var (o), true);
}

void LuitherProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto v = juce::JSON::parse (juce::String::fromUTF8 ((const char*) data, sizeInBytes));
    if (! v.isObject()) return;
    {
        const juce::ScopedLock sl (stateLock); uiCfg = v["cfg"].toString(); lastMsg.clear();
        if (auto* m = v["msgs"].getDynamicObject()) for (auto& kv : m->getProperties()) lastMsg[kv.name.toString().toStdString()] = kv.value;
    }
    // replay into the engine (queued, so it lands on the audio thread between blocks)
    for (auto* k : STATE_KEYS) { const juce::ScopedLock sl (stateLock); if (auto it = lastMsg.find (k); it != lastMsg.end()) { const juce::SpinLock::ScopedLockType ql (queueLock); queue.push_back (it->second); } }
    { juce::var p; { const juce::ScopedLock sl (stateLock); if (auto it = lastMsg.find ("purity"); it != lastMsg.end()) p = it->second; } if (! p.isVoid()) uiMessage (p); }
    // automatable values: these win over the saved messages (automation may have moved them last)
    if ((bool) v["paramsValid"])
    {
        for (auto& hp : hostParams) if (v["params"].hasProperty (hp.id)) hp.param->setValueNotifyingHost (hp.param->convertTo0to1 ((float) (double) v["params"][juce::Identifier (hp.id)]));
        paramsSynced = true;
    }
    restoreCount++;
}

juce::AudioProcessorEditor* LuitherProcessor::createEditor() { return new LuitherEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new LuitherProcessor(); }
