#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // repeat divisions, in quarter notes: 1/4 1/8 1/16 1/32 1/64 1/8T 1/16T 1/32T
    const double repeatBeats[8] = { 1.0, 0.5, 0.25, 0.125, 0.0625, 1.0 / 3.0, 1.0 / 6.0, 1.0 / 12.0 };
    const char* const repeatNames[8] = { "1/4", "1/8", "1/16", "1/32", "1/64", "1/8T", "1/16T", "1/32T" };

    // stretch / speed factors for the Stretch action
    const double stretchRates[6] = { 0.25, 0.5, 0.75, 1.5, 2.0, 4.0 };
    const char* const rateNames[6] = { "x0.25", "x0.5", "x0.75", "x1.5", "x2", "x4" };

    int64_t mod64 (int64_t a, int64_t m) { return ((a % m) + m) % m; }
}

const char* BeatWarpProcessor::repeatName (int i) { return repeatNames[juce::jlimit (0, 7, i)]; }
const char* BeatWarpProcessor::rateName (int i)   { return rateNames[juce::jlimit (0, 5, i)]; }

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout BeatWarpProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    auto fl = [] (float lo, float hi) { return NormalisableRange<float> (lo, hi); };

    p.push_back (std::make_unique<AudioParameterInt> (ParameterID { "bars", 1 }, "Pattern Length (Bars)", 1, 4, 2));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mix", 1 }, "Mix", fl (0.f, 1.f), 1.0f));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "gain", 1 }, "Output Gain", NormalisableRange<float> (-24.f, 12.f, 0.1f), 0.0f,
                                                        AudioParameterFloatAttributes().withLabel ("dB")));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "stretchMode", 1 }, "Stretch Mode",
        StringArray { "Time Stretch (keeps pitch)", "Tape (pitch follows speed)" }, 0));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "repeatSource", 1 }, "Repeat Source",
        StringArray { "Slice at step start", "Slice before step" }, 1));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "repeatDecay", 1 }, "Repeat Decay", fl (0.f, 0.9f), 0.0f));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "repeatGate", 1 }, "Repeat Gate", fl (0.1f, 1.f), 1.0f));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "smooth", 1 }, "Volume Smoothing", fl (0.f, 1.f), 0.15f));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { "runStopped", 1 }, "Run When Transport Stopped", true));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "randAmount", 1 }, "Randomize Amount", fl (0.f, 1.f), 0.35f));

    return { std::make_move_iterator (p.begin()), std::make_move_iterator (p.end()) };
}

//==============================================================================
BeatWarpProcessor::BeatWarpProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    for (auto& c : cells) c.store (0);
    for (auto& v : inPeak) v.store (0.0f);
    for (auto& v : outPeak) v.store (0.0f);

    pBars         = apvts.getRawParameterValue ("bars");
    pMix          = apvts.getRawParameterValue ("mix");
    pGain         = apvts.getRawParameterValue ("gain");
    pStretchMode  = apvts.getRawParameterValue ("stretchMode");
    pRepeatSource = apvts.getRawParameterValue ("repeatSource");
    pRepeatDecay  = apvts.getRawParameterValue ("repeatDecay");
    pRepeatGate   = apvts.getRawParameterValue ("repeatGate");
    pSmooth       = apvts.getRawParameterValue ("smooth");
    pRunStopped   = apvts.getRawParameterValue ("runStopped");
    pRandAmount   = apvts.getRawParameterValue ("randAmount");

    for (int i = 0; i < (int) hannTable.size(); ++i)
        hannTable[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / 1024.0f);

    clearPattern();
    setDefaultPattern();
}

void BeatWarpProcessor::prepareToPlay (double sampleRate, int)
{
    bufSize = juce::nextPowerOfTwo ((int) (sampleRate * 20.0));
    mask = bufSize - 1;
    hist.setSize (2, bufSize);
    hist.clear();
    writeCount = 0;

    curK = std::numeric_limits<int64_t>::min();
    for (auto& g : grains) g.active = false;
    stretchSpawn = 0;
    curBin = -1;
    freeRunPpq = 0.0;
    playPos = -1.0f;

    mixSm.reset (sampleRate, 0.02);
    mixSm.setCurrentAndTargetValue (pMix->load());
    gainSm.reset (sampleRate, 0.02);
    gainSm.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pGain->load()));
}

bool BeatWarpProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

//==============================================================================
uint32_t BeatWarpProcessor::pack (const Step& s)
{
    return (uint32_t) juce::jlimit (0, numActions - 1, s.action)
         | ((uint32_t) juce::jlimit (0, 15, s.param) << 8)
         | ((uint32_t) juce::jlimit (0, 100, s.gain) << 16);
}

BeatWarpProcessor::Step BeatWarpProcessor::unpack (uint32_t v)
{
    Step s;
    s.action = juce::jlimit (0, numActions - 1, (int) (v & 0xFF));
    s.param  = juce::jlimit (0, 15, (int) ((v >> 8) & 0xFF));
    s.gain   = juce::jlimit (0, 100, (int) ((v >> 16) & 0xFF));
    return s;
}

BeatWarpProcessor::Step BeatWarpProcessor::getStep (int index) const
{
    if (index < 0 || index >= maxSteps) return {};
    return unpack (cells[(size_t) index].load());
}

void BeatWarpProcessor::setStep (int index, const Step& s)
{
    if (index < 0 || index >= maxSteps) return;
    cells[(size_t) index].store (pack (s));
}

void BeatWarpProcessor::clearPattern()
{
    for (int i = 0; i < maxSteps; ++i) setStep (i, {});
}

int BeatWarpProcessor::stepsPerBarFor (int rate)
{
    static const int spb[6] = { 8, 16, 32, 12, 24, 48 };
    return spb[juce::jlimit (0, 5, rate)];
}

int BeatWarpProcessor::getBars() const { return juce::jlimit (1, 4, (int) pBars->load()); }

void BeatWarpProcessor::setGridRate (int newRate)
{
    newRate = juce::jlimit (0, 5, newRate);
    const int oldRate = gridRate.load();
    if (newRate == oldRate) return;

    const int oldS = stepsPerBarFor (oldRate), newS = stepsPerBarFor (newRate);
    std::array<Step, (size_t) maxSteps> fresh {};

    for (int b = 0; b < 4; ++b)
        for (int j = 0; j < newS; ++j)
        {
            const int i = juce::jmin (oldS - 1, (int) std::floor ((j + 0.5) * oldS / newS));
            fresh[(size_t) (b * newS + j)] = getStep (b * oldS + i);
        }

    for (int i = 0; i < maxSteps; ++i) setStep (i, fresh[(size_t) i]);
    gridRate = newRate;
}

void BeatWarpProcessor::setDefaultPattern()
{
    const int S = getStepsPerBar();
    for (int b = 0; b < 4; ++b)
        for (int s = S * 3 / 4; s < S; ++s)
        {
            Step st;
            st.action = Repeat;
            st.param = 2;               // 1/16 beat repeat on the last beat of every bar
            setStep (b * S + s, st);
        }
}

// styles: 0 mixed, 1 beat repeat, 2 stutter, 3 glitch
void BeatWarpProcessor::randomizePattern (int style)
{
    juce::Random r ((juce::int64) juce::Time::getMillisecondCounter());
    const int total = getTotalSteps();
    const float amount = pRandAmount->load();

    clearPattern();

    int i = 1;   // the first step of the pattern stays untouched
    while (i < total)
    {
        if (r.nextFloat() >= amount) { ++i; continue; }

        Step s;
        int maxRun = 4;

        switch (style)
        {
            case 1:   // beat repeat
                s.action = Repeat;
                s.param = r.nextInt (3);
                break;

            case 2:   // stutter
            {
                static const int divs[4] = { 3, 4, 6, 7 };
                s.action = Repeat;
                s.param = divs[r.nextInt (4)];
                maxRun = 2;
                break;
            }

            case 3:   // glitch
            {
                const int pick = r.nextInt (4);
                s.action = pick == 0 ? Repeat : (pick == 1 ? Reverse : (pick == 2 ? Stretch : Mute));
                s.param = s.action == Repeat ? 2 + r.nextInt (3) : r.nextInt (numRates);
                maxRun = 2;
                break;
            }

            default:  // mixed
            {
                const float v = r.nextFloat();
                if (v < 0.4f)       { s.action = Repeat;  s.param = 1 + r.nextInt (3); }
                else if (v < 0.55f) { s.action = Reverse; }
                else if (v < 0.8f)  { s.action = Stretch; s.param = r.nextInt (numRates); }
                else                { s.action = Mute; maxRun = 2; }
                break;
            }
        }

        if (r.nextFloat() < 0.15f) s.gain = 55 + r.nextInt (35);

        const int run = 1 + r.nextInt (maxRun);
        for (int j = 0; j < run && i < total; ++j, ++i)
            setStep (i, s);
    }
}

//==============================================================================
void BeatWarpProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (bufSize == 0 || buffer.getNumChannels() < 1) return;

    float* left = buffer.getWritePointer (0);
    float* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : left;
    float* histL = hist.getWritePointer (0);
    float* histR = hist.getWritePointer (1);

    // ---- transport ----
    bool playing = false;
    double hostPpq = 0.0, bpm = 0.0;

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto pp = pos->getPpqPosition()) hostPpq = *pp; else playing = false;
            bpm = pos->getBpm().orFallback (0.0);
        }

    if (bpm <= 0.0) bpm = 120.0;

    const bool active = playing || pRunStopped->load() > 0.5f;
    const double ppq0 = playing ? hostPpq : freeRunPpq;

    const double sr = getSampleRate();
    const double spp = sr * 60.0 / bpm;                  // samples per quarter note
    const int S = getStepsPerBar();
    const int total = getTotalSteps();
    const double stepBeats = 4.0 / (double) S;
    const double Ls = stepBeats * spp;                   // samples per step

    const bool tapeMode = (int) pStretchMode->load() == 1;
    const bool repeatBefore = (int) pRepeatSource->load() == 1;
    const float decay = pRepeatDecay->load();
    const float gate = pRepeatGate->load();
    const double smoothAmt = pSmooth->load();
    const double fadeLen = juce::jmax (8.0, 0.002 * sr);
    const double edgeLen = juce::jmax (8.0, 0.0015 * sr);

    mixSm.setTargetValue (pMix->load());
    gainSm.setTargetValue (juce::Decibels::decibelsToGain (pGain->load()));

    // linear-interpolated read from the history buffer (absolute sample position)
    auto rd = [&] (const float* h, double pos) -> float
    {
        if (pos < 0.0 || pos > (double) writeCount) return 0.0f;
        if (pos < (double) (writeCount - bufSize + 4)) return 0.0f;
        const int64_t i0 = (int64_t) pos;
        const float f = (float) (pos - (double) i0);
        return h[i0 & mask] * (1.0f - f) + h[(i0 + 1) & mask] * f;
    };

    auto beginStep = [&] (int64_t k, double ppq)
    {
        const bool consecutive = (curK != std::numeric_limits<int64_t>::min() && k == curK + 1);
        const int idx = (int) mod64 (k, total);
        const int prevIdx = (idx + total - 1) % total;
        const int nextIdx = (idx + 1) % total;

        const Step cur = getStep (idx), prev = getStep (prevIdx), next = getStep (nextIdx);

        stepStart = writeCount - (int64_t) std::llround ((ppq - (double) k * stepBeats) * spp);

        auto sameRun = [] (const Step& a, const Step& b)
        {
            return a.action == b.action
                && (a.action == Repeat || a.action == Mute)
                && (a.action == Mute || a.param == b.param);
        };

        contSame = consecutive && sameRun (prev, cur);
        nextSame = sameRun (next, cur);
        prevIsNormal = ! consecutive || prev.action == Play;
        nextIsNormal = next.action == Play;
        prevGain = consecutive ? prev.gain : cur.gain;

        if (cur.action == Repeat && ! contSame)
            repRunStart = stepStart;

        if (cur.action == Stretch)
        {
            for (auto& g : grains) g.active = false;
            stretchSpawn = 0;

            if (! tapeMode)   // pre-roll so the grain cloud is at full strength from the first sample
            {
                const double r = stretchRates[juce::jlimit (0, 5, cur.param)];
                const int G = juce::jmax (256, (int) (0.06 * sr));
                const int hop = juce::jmax (1, G / 4);
                for (int j = 1; j <= 3 && j < (int) grains.size(); ++j)
                {
                    auto& g = grains[(size_t) j];
                    g.active = true;
                    g.age = j * hop;
                    g.src = (double) stepStart - r * Ls - (double) (j * hop) * r;
                }
            }
        }

        curStep = cur;
        prevStep = prev;
        nextStep = next;
        idxLocal = idx;
        curK = k;
    };

    for (int i = 0; i < numSamples; ++i)
    {
        const float inL = left[i], inR = right[i];

        const int64_t wi = writeCount & mask;
        histL[wi] = inL;
        histR[wi] = inR;

        float procL = inL, procR = inR;      // what the effect engine outputs for this sample
        float outL = inL, outR = inR;
        double oc = 0.0;

        if (active)
        {
            const double ppq = ppq0 + (double) i / spp;
            const int64_t k = (int64_t) std::floor (ppq / stepBeats);
            if (k != curK) beginStep (k, ppq);

            oc = juce::jmax (0.0, (double) (writeCount - stepStart));
            const double stepStartD = (double) stepStart;

            float effL = inL, effR = inR;

            switch (curStep.action)
            {
                case Repeat:
                {
                    const double sliceLen = juce::jmax (64.0, repeatBeats[juce::jlimit (0, 7, curStep.param)] * spp);
                    const double tRel = juce::jmax (0.0, (double) writeCount - (double) repRunStart);
                    const double sliceStart = repeatBefore ? (double) repRunStart - sliceLen : (double) repRunStart;

                    if (! repeatBefore && tRel < sliceLen)
                    {
                        effL = inL; effR = inR;               // the first slice passes through live
                    }
                    else
                    {
                        const double p = std::fmod (tRel, sliceLen);
                        float e = (float) juce::jmin (1.0, juce::jmin (p / edgeLen, (sliceLen - p) / edgeLen));
                        if (p > sliceLen * (double) gate) e = 0.0f;
                        if (decay > 0.0f) e *= std::pow (1.0f - decay, (float) (int) (tRel / sliceLen));

                        effL = rd (histL, sliceStart + p) * e;
                        effR = rd (histR, sliceStart + p) * e;
                    }
                    break;
                }

                case Reverse:
                {
                    const double pos = stepStartD - 1.0 - oc;
                    effL = rd (histL, pos);
                    effR = rd (histR, pos);
                    break;
                }

                case Stretch:
                {
                    const double r = stretchRates[juce::jlimit (0, 5, curStep.param)];

                    if (tapeMode)
                    {
                        const double pos = stepStartD - r * Ls + oc * r;
                        effL = rd (histL, pos);
                        effR = rd (histR, pos);
                    }
                    else
                    {
                        const int G = juce::jmax (256, (int) (0.06 * sr));
                        const int hop = juce::jmax (1, G / 4);

                        if (--stretchSpawn <= 0)
                        {
                            for (auto& g : grains)
                                if (! g.active)
                                {
                                    g.active = true;
                                    g.age = 0;
                                    g.src = stepStartD - r * Ls + oc * r;
                                    break;
                                }
                            stretchSpawn = hop;
                        }

                        float aL = 0.0f, aR = 0.0f;
                        for (auto& g : grains)
                        {
                            if (! g.active) continue;

                            const float tIdx = (float) g.age / (float) G * 1024.0f;
                            const int ti = juce::jlimit (0, 1024, (int) tIdx);
                            const float w = hannTable[(size_t) ti] + (tIdx - (float) ti) * (hannTable[(size_t) ti + 1] - hannTable[(size_t) ti]);

                            aL += rd (histL, g.src + (double) g.age) * w;
                            aR += rd (histR, g.src + (double) g.age) * w;

                            if (++g.age >= G) g.active = false;
                        }
                        effL = aL * 0.5f;      // four overlapping Hann windows sum to 2
                        effR = aR * 0.5f;
                    }
                    break;
                }

                case Mute:
                    effL = effR = 0.0f;
                    break;

                default:
                    break;
            }

            if (curStep.action == Play)
            {
                procL = inL;
                procR = inR;
            }
            else
            {
                // short fades at the step edges; the dry signal is the crossfade partner next to "Play" steps
                const float startFade = contSame ? 1.0f : (float) juce::jlimit (0.0, 1.0, oc / fadeLen);
                const float endFade = nextSame ? 1.0f : (float) juce::jlimit (0.0, 1.0, (Ls - oc) / fadeLen);

                const float effAmt = startFade * endFade;
                const float dryAmt = (prevIsNormal ? 1.0f - startFade : 0.0f) + (nextIsNormal ? 1.0f - endFade : 0.0f);

                procL = effL * effAmt + inL * dryAmt;
                procR = effR * effAmt + inR * dryAmt;
            }

            // per-step volume, optionally ramped from the previous step
            const double rampLen = juce::jmax (fadeLen, smoothAmt * Ls);
            const float t = (float) juce::jlimit (0.0, 1.0, oc / rampLen);
            const float stepGain = ((float) prevGain + ((float) curStep.gain - (float) prevGain) * t) * 0.01f;
            procL *= stepGain;
            procR *= stepGain;
        }

        // ---- final mix ----
        const float m = mixSm.getNextValue();
        const float g = gainSm.getNextValue();
        outL = (inL * (1.0f - m) + procL * m) * g;
        outR = (inR * (1.0f - m) + procR * m) * g;
        left[i] = outL;
        right[i] = outR;

        // ---- waveform display bins ----
        if (active)
        {
            const int binInStep = juce::jlimit (0, binsPerStep - 1, (int) (oc / Ls * binsPerStep));
            const int bin = idxLocal * binsPerStep + binInStep;

            if (bin != curBin)
            {
                if (curBin >= 0 && curBin < maxSteps * binsPerStep)
                {
                    inPeak[(size_t) curBin].store (curInMax);
                    outPeak[(size_t) curBin].store (curOutMax);
                }
                curBin = bin;
                curInMax = curOutMax = 0.0f;
            }

            curInMax = juce::jmax (curInMax, std::abs (inL), std::abs (inR));
            curOutMax = juce::jmax (curOutMax, std::abs (procL), std::abs (procR));
            playPos.store ((float) idxLocal + (float) (oc / Ls));
        }

        ++writeCount;
    }

    if (! active)
    {
        playPos.store (-1.0f);
        curK = std::numeric_limits<int64_t>::min();
    }

    freeRunPpq = ppq0 + (double) numSamples / spp;
}

//==============================================================================
juce::AudioProcessorEditor* BeatWarpProcessor::createEditor()
{
    return createBeatWarpEditor (*this);
}

void BeatWarpProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();

    auto old = state.getChildWithName ("PATTERN");
    if (old.isValid()) state.removeChild (old, nullptr);

    std::vector<juce::uint8> bytes;
    bytes.reserve ((size_t) (maxSteps * 3));
    for (int i = 0; i < maxSteps; ++i)
    {
        const Step s = getStep (i);
        bytes.push_back ((juce::uint8) s.action);
        bytes.push_back ((juce::uint8) s.param);
        bytes.push_back ((juce::uint8) s.gain);
    }

    juce::ValueTree pattern ("PATTERN");
    pattern.setProperty ("data", juce::Base64::toBase64 (bytes.data(), bytes.size()), nullptr);
    pattern.setProperty ("rate", gridRate.load(), nullptr);
    state.appendChild (pattern, nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void BeatWarpProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            apvts.replaceState (tree);

            auto pattern = tree.getChildWithName ("PATTERN");
            if (pattern.isValid())
            {
                juce::MemoryOutputStream out;
                if (juce::Base64::convertFromBase64 (out, pattern["data"].toString())
                    && out.getDataSize() == (size_t) (maxSteps * 3))
                {
                    const auto* b = static_cast<const juce::uint8*> (out.getData());
                    for (int i = 0; i < maxSteps; ++i)
                        setStep (i, { (int) b[i * 3], (int) b[i * 3 + 1], (int) b[i * 3 + 2] });
                }

                gridRate = juce::jlimit (0, 5, (int) pattern.getProperty ("rate", 1));
            }
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BeatWarpProcessor();
}
