#pragma once
#include <array>
#include <atomic>
#include <limits>
#include <juce_audio_processors/juce_audio_processors.h>

// Beat Warp: a grid-based time effect. The audio is recorded continuously; every step of the
// pattern decides what happens to it: pass through, beat repeat / stutter, reverse,
// time-stretch / tape speed, or mute. A per-step volume lane shapes the result.
class BeatWarpProcessor : public juce::AudioProcessor
{
public:
    enum Action { Play = 0, Repeat, Reverse, Stretch, Mute, numActions };

    struct Step { int action = Play; int param = 0; int gain = 100; };   // param: repeat division / stretch rate index

    static constexpr int maxSteps = 192;        // 4 bars x up to 48 steps
    static constexpr int binsPerStep = 8;       // waveform resolution per step

    BeatWarpProcessor();
    ~BeatWarpProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Beat Warp"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- pattern (message thread writes, audio thread reads; every step is one atomic) ----
    Step getStep (int index) const;
    void setStep (int index, const Step& s);
    void clearPattern();
    void randomizePattern (int style);
    void setDefaultPattern();

    // ---- grid: 0 = 1/8, 1 = 1/16, 2 = 1/32, 3 = 1/8T, 4 = 1/16T, 5 = 1/32T ----
    static int stepsPerBarFor (int rate);
    int getGridRate() const { return gridRate.load(); }
    int getStepsPerBar() const { return stepsPerBarFor (gridRate.load()); }
    int getBars() const;
    int getTotalSteps() const { return getBars() * getStepsPerBar(); }
    void setGridRate (int newRate);              // resamples the pattern to the new grid

    // ---- display data ----
    float getPlayPos() const { return playPos.load(); }              // step index + fraction, -1 when idle
    float getInPeak (int bin) const  { return inPeak[(size_t) juce::jlimit (0, maxSteps * binsPerStep - 1, bin)].load(); }
    float getOutPeak (int bin) const { return outPeak[(size_t) juce::jlimit (0, maxSteps * binsPerStep - 1, bin)].load(); }

    static const char* repeatName (int index);
    static const char* rateName (int index);
    static constexpr int numRepeatDivs = 8;
    static constexpr int numRates = 6;

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    static uint32_t pack (const Step& s);
    static Step unpack (uint32_t v);

    std::array<std::atomic<uint32_t>, (size_t) maxSteps> cells;
    std::atomic<int> gridRate { 1 };
    std::atomic<float> playPos { -1.0f };
    std::array<std::atomic<float>, (size_t) (maxSteps * binsPerStep)> inPeak, outPeak;

    std::atomic<float> *pBars, *pMix, *pGain, *pStretchMode, *pRepeatSource, *pRepeatDecay,
        *pRepeatGate, *pSmooth, *pRunStopped, *pRandAmount;

    // ---- audio thread state ----
    juce::AudioBuffer<float> hist;
    int bufSize = 0, mask = 0;
    int64_t writeCount = 0;

    int64_t curK = std::numeric_limits<int64_t>::min();
    int64_t stepStart = 0, repRunStart = 0;
    int idxLocal = 0;
    Step curStep, prevStep, nextStep;
    bool prevIsNormal = true, nextIsNormal = true, contSame = false, nextSame = false;
    int prevGain = 100;
    double freeRunPpq = 0.0;

    struct Grain { bool active = false; double src = 0.0; int age = 0; };
    std::array<Grain, 8> grains;
    int stretchSpawn = 0;

    int curBin = -1;
    float curInMax = 0.0f, curOutMax = 0.0f;

    std::array<float, 1026> hannTable {};
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> mixSm, gainSm;
    juce::Random rng;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BeatWarpProcessor)
};
