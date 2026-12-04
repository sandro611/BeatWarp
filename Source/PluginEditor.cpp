#include "PluginEditor.h"

namespace
{
    using APVTS = juce::AudioProcessorValueTreeState;
    using Action = BeatWarpProcessor;

    const juce::Colour accent (0xffff9b3d);

    juce::Colour actionColour (int a)
    {
        switch (a)
        {
            case Action::Repeat:  return juce::Colour (0xffff9b3d);
            case Action::Reverse: return juce::Colour (0xffa371f7);
            case Action::Stretch: return juce::Colour (0xff30c4c9);
            case Action::Mute:    return juce::Colour (0xffe5484d);
            default:              return juce::Colour (0xff3a4250);
        }
    }

    struct Brush { int action = BeatWarpProcessor::Repeat; int div = 2; int rate = 1; };

    //==========================================================================
    // The grid editor: waveform (input grey, output orange) on top, the action row in the middle
    // and the volume lane at the bottom. Painting on the waveform or the action row sets actions.
    class StepGrid : public juce::Component
    {
    public:
        StepGrid (BeatWarpProcessor& p, Brush& b) : proc (p), brush (b) {}

        int page = 0;
        bool follow = true;

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff111418));

            const int cols = proc.getStepsPerBar();
            const int beatLen = juce::jmax (1, cols / 4);
            const float w = (float) getWidth(), h = (float) getHeight();
            const float cw = w / (float) cols;
            const float waveH = h * 0.46f, actionH = h * 0.22f;
            const float gainTop = waveH + actionH, gainH = h - gainTop;
            const float mid = waveH * 0.5f;
            const int total = proc.getTotalSteps();
            const int bins = BeatWarpProcessor::binsPerStep;

            for (int c = 0; c < cols; ++c)
            {
                const int idx = page * cols + c;
                const bool inRange = idx < total;
                const float x0 = (float) c * cw;

                g.setColour (! inRange ? juce::Colour (0xff0d0f12)
                                       : ((c / beatLen) % 2 == 0 ? juce::Colour (0xff1c2026) : juce::Colour (0xff171b20)));
                g.fillRect (x0, 0.0f, cw, h);
                if (! inRange) continue;

                const auto st = proc.getStep (idx);
                const auto col = actionColour (st.action);

                if (st.action != Action::Play)
                {
                    g.setColour (col.withAlpha (0.16f));
                    g.fillRect (x0, 0.0f, cw, waveH);
                }

                const float bw = cw / (float) bins;
                for (int j = 0; j < bins; ++j)
                {
                    const float inPk = juce::jlimit (0.0f, 1.0f, proc.getInPeak (idx * bins + j));
                    const float outPk = juce::jlimit (0.0f, 1.0f, proc.getOutPeak (idx * bins + j));
                    const float bx = x0 + (float) j * bw;

                    g.setColour (juce::Colour (0xff7b8794).withAlpha (0.55f));
                    g.fillRect (bx, mid - inPk * mid * 0.95f, bw + 0.5f, inPk * mid * 1.9f);

                    g.setColour (accent.withAlpha (0.9f));
                    g.fillRect (bx + bw * 0.2f, mid - outPk * mid * 0.95f, bw * 0.6f, outPk * mid * 1.9f);
                }

                // action cell
                auto cell = juce::Rectangle<float> (x0, waveH, cw, actionH).reduced (1.0f);
                g.setColour (st.action == Action::Play ? juce::Colour (0xff262c35) : col);
                g.fillRect (cell);

                if (cw >= 20.0f && st.action != Action::Play)
                {
                    juce::String label;
                    if (st.action == Action::Repeat)       label = BeatWarpProcessor::repeatName (st.param);
                    else if (st.action == Action::Stretch) label = BeatWarpProcessor::rateName (st.param);
                    else if (st.action == Action::Reverse) label = cw >= 34.0f ? "REV" : "R";
                    else                                   label = "M";

                    g.setColour (juce::Colours::black.withAlpha (0.85f));
                    g.setFont (juce::FontOptions (cw >= 30.0f ? 12.0f : 10.0f, juce::Font::bold));
                    g.drawText (label, cell.toNearestInt(), juce::Justification::centred);
                }

                // volume lane
                g.setColour (juce::Colour (0xff20252c));
                g.fillRect (x0 + 1.0f, gainTop + 1.0f, cw - 2.0f, gainH - 2.0f);
                const float gh = (gainH - 2.0f) * (float) st.gain / 100.0f;
                g.setColour (juce::Colours::white.withAlpha (st.gain >= 100 ? 0.35f : 0.7f));
                g.fillRect (x0 + 1.0f, h - 1.0f - gh, cw - 2.0f, gh);
            }

            // lane separators, beat lines and captions
            g.setColour (juce::Colours::white.withAlpha (0.14f));
            g.drawHorizontalLine ((int) waveH, 0.0f, w);
            g.drawHorizontalLine ((int) gainTop, 0.0f, w);

            for (int c = 0; c < cols; c += beatLen)
            {
                g.setColour (juce::Colours::white.withAlpha (0.10f));
                g.fillRect ((float) c * cw - 0.5f, 0.0f, 1.0f, h);
            }

            g.setFont (juce::FontOptions (11.0f));
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.drawText ("waveform: input (grey) / output (orange) - paint actions here or on the action row", 6, 3, 520, 14, juce::Justification::left);
            g.drawText ("volume - drag", 6, (int) gainTop + 3, 120, 14, juce::Justification::left);

            const float pp = proc.getPlayPos();
            if (pp >= 0.0f && (int) pp / cols == page)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.fillRect ((pp - (float) (page * cols)) * cw - 1.0f, 0.0f, 2.0f, h);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override { edit (e); }
        void mouseDrag (const juce::MouseEvent& e) override { edit (e); }

    private:
        void edit (const juce::MouseEvent& e)
        {
            const int cols = proc.getStepsPerBar();
            const float w = (float) getWidth(), h = (float) getHeight();
            if (w <= 0.0f || h <= 0.0f) return;

            const int col = juce::jlimit (0, cols - 1, (int) ((float) e.x / (w / (float) cols)));
            const int idx = page * cols + col;
            if (idx >= proc.getTotalSteps()) return;

            const float gainTop = h * 0.68f;
            const bool inGain = (float) e.y >= gainTop;
            auto st = proc.getStep (idx);

            if (inGain)
            {
                if (e.mods.isRightButtonDown())
                    st.gain = 100;
                else
                    st.gain = juce::jlimit (0, 100, (int) ((1.0f - ((float) e.y - gainTop) / (h - gainTop)) * 100.0f));
            }
            else if (e.mods.isRightButtonDown() || brush.action == Action::Play)
            {
                st.action = Action::Play;
                st.param = 0;
            }
            else
            {
                st.action = brush.action;
                st.param = brush.action == Action::Repeat ? brush.div : (brush.action == Action::Stretch ? brush.rate : 0);
            }

            proc.setStep (idx, st);
        }

        BeatWarpProcessor& proc;
        Brush& brush;
    };

    //==========================================================================
    class BeatWarpEditor : public juce::AudioProcessorEditor,
                           private juce::Timer
    {
    public:
        explicit BeatWarpEditor (BeatWarpProcessor& p)
            : AudioProcessorEditor (&p), proc (p), grid (p, brush)
        {
            // ---- row 1: grid, length, mix, output, stretch mode, repeat source ----
            initLabel (gridLabel, "Grid");
            gridBox.addItemList ({ "1/8", "1/16", "1/32", "1/8 Triplet", "1/16 Triplet", "1/32 Triplet" }, 1);
            gridBox.setSelectedItemIndex (proc.getGridRate(), juce::dontSendNotification);
            gridBox.onChange = [this] { proc.setGridRate (gridBox.getSelectedItemIndex()); grid.repaint(); };
            addAndMakeVisible (gridBox);

            initLabel (barsLabel, "Bars");
            addSpinner (barsSlider, "bars");
            initLabel (mixLabel, "Mix");
            addBar (mixSlider, "mix");
            initLabel (outLabel, "Output");
            addBar (gainSlider, "gain");
            addCombo (stretchBox, "stretchMode");
            addCombo (sourceBox, "repeatSource");

            // ---- row 2: repeat shaping, volume smoothing, run when stopped ----
            initLabel (decayLabel, "Repeat decay");
            addBar (decaySlider, "repeatDecay");
            initLabel (gateLabel, "Repeat gate");
            addBar (gateSlider, "repeatGate");
            initLabel (smoothLabel, "Volume smooth");
            addBar (smoothSlider, "smooth");
            addToggle (runBtn, "Run when transport stopped", "runStopped");

            // ---- row 3: brush + pages ----
            static const char* brushNames[5] = { "Play (erase)", "Repeat / Stutter", "Reverse", "Stretch", "Mute" };
            for (int i = 0; i < 5; ++i)
            {
                auto& b = brushBtns[(size_t) i];
                b.setButtonText (brushNames[i]);
                b.setClickingTogglesState (true);
                b.setRadioGroupId (201);
                b.setColour (juce::TextButton::buttonOnColourId, actionColour (i));
                b.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
                b.onClick = [this, i] { brush.action = i; };
                addAndMakeVisible (b);
            }
            brushBtns[Action::Repeat].setToggleState (true, juce::dontSendNotification);

            initLabel (divLabel, "Repeat:");
            for (int i = 0; i < BeatWarpProcessor::numRepeatDivs; ++i)
                divBox.addItem (BeatWarpProcessor::repeatName (i), i + 1);
            divBox.setSelectedItemIndex (brush.div, juce::dontSendNotification);
            divBox.onChange = [this] { brush.div = divBox.getSelectedItemIndex(); };
            addAndMakeVisible (divBox);

            initLabel (rateLabel, "Stretch:");
            for (int i = 0; i < BeatWarpProcessor::numRates; ++i)
                rateBox.addItem (BeatWarpProcessor::rateName (i), i + 1);
            rateBox.setSelectedItemIndex (brush.rate, juce::dontSendNotification);
            rateBox.onChange = [this] { brush.rate = rateBox.getSelectedItemIndex(); };
            addAndMakeVisible (rateBox);

            initLabel (pageLabel, "Bar");
            for (int i = 0; i < 4; ++i)
            {
                auto& b = pageBtns[(size_t) i];
                b.setButtonText (juce::String (i + 1));
                b.setClickingTogglesState (true);
                b.setRadioGroupId (202);
                b.onClick = [this, i]
                {
                    grid.page = i;
                    grid.follow = false;
                    followBtn.setToggleState (false, juce::dontSendNotification);
                };
                addAndMakeVisible (b);
            }
            pageBtns[0].setToggleState (true, juce::dontSendNotification);

            followBtn.setButtonText ("Follow");
            followBtn.setToggleState (true, juce::dontSendNotification);
            followBtn.onClick = [this] { grid.follow = followBtn.getToggleState(); };
            addAndMakeVisible (followBtn);

            // ---- bottom: generator ----
            styleBox.addItemList ({ "Mixed", "Beat repeat", "Stutter", "Glitch" }, 1);
            styleBox.setSelectedItemIndex (0, juce::dontSendNotification);
            addAndMakeVisible (styleBox);
            initLabel (amountLabel, "Amount");
            addBar (amountSlider, "randAmount");
            randomBtn.setButtonText ("Randomize");
            randomBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2e6b3a));
            randomBtn.onClick = [this] { proc.randomizePattern (styleBox.getSelectedItemIndex()); grid.repaint(); };
            clearBtn.setButtonText ("Clear");
            clearBtn.onClick = [this] { proc.clearPattern(); grid.repaint(); };
            defaultBtn.setButtonText ("Default");
            defaultBtn.onClick = [this] { proc.clearPattern(); proc.setDefaultPattern(); grid.repaint(); };

            hintLabel.setText ("Click or drag to paint with the selected brush. Right-click erases. Drag in the volume lane to draw gain per step.",
                               juce::dontSendNotification);
            hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.5f));
            hintLabel.setFont (juce::Font (juce::FontOptions (12.0f)));

            for (juce::Component* c : std::initializer_list<juce::Component*> {
                     &grid, &randomBtn, &clearBtn, &defaultBtn, &hintLabel })
                addAndMakeVisible (*c);

            setResizable (true, true);
            setResizeLimits (980, 560, 1900, 1100);
            setSize (1180, 700);
            startTimerHz (30);
        }

        ~BeatWarpEditor() override { stopTimer(); }

        void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff0b0d10)); }

        void resized() override
        {
            auto b = getLocalBounds().reduced (8);
            auto place = [] (juce::Rectangle<int>& row, juce::Component& c, int w)
            {
                c.setBounds (row.removeFromLeft (w));
                row.removeFromLeft (6);
            };

            auto r1 = b.removeFromTop (30);
            place (r1, gridLabel, 32);    place (r1, gridBox, 112);
            place (r1, barsLabel, 34);    place (r1, barsSlider, 96);
            place (r1, mixLabel, 28);     place (r1, mixSlider, 110);
            place (r1, outLabel, 46);     place (r1, gainSlider, 110);
            place (r1, stretchBox, 190);
            place (r1, sourceBox, 160);
            b.removeFromTop (4);

            auto r2 = b.removeFromTop (30);
            place (r2, decayLabel, 86);   place (r2, decaySlider, 110);
            place (r2, gateLabel, 76);    place (r2, gateSlider, 110);
            place (r2, smoothLabel, 94);  place (r2, smoothSlider, 110);
            place (r2, runBtn, 220);
            b.removeFromTop (4);

            auto r3 = b.removeFromTop (32);
            for (auto& bt : brushBtns) place (r3, bt, 120);
            r3.removeFromLeft (10);
            place (r3, divLabel, 56);     place (r3, divBox, 80);
            place (r3, rateLabel, 58);    place (r3, rateBox, 80);
            r3.removeFromLeft (10);
            place (r3, pageLabel, 28);
            for (auto& bt : pageBtns) place (r3, bt, 36);
            place (r3, followBtn, 80);
            b.removeFromTop (6);

            auto bottom = b.removeFromBottom (58);
            b.removeFromBottom (6);
            grid.setBounds (b);

            auto br = bottom.removeFromTop (30);
            place (br, styleBox, 130);
            place (br, amountLabel, 56);  place (br, amountSlider, 130);
            place (br, randomBtn, 100);
            place (br, clearBtn, 70);
            place (br, defaultBtn, 80);
            hintLabel.setBounds (bottom);
        }

    private:
        void initLabel (juce::Label& l, const juce::String& text)
        {
            l.setText (text, juce::dontSendNotification);
            l.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
            addAndMakeVisible (l);
        }

        void addCombo (juce::ComboBox& box, const juce::String& id)
        {
            if (auto* cp = dynamic_cast<juce::AudioParameterChoice*> (proc.apvts.getParameter (id)))
                box.addItemList (cp->choices, 1);
            comboAtts.push_back (std::make_unique<APVTS::ComboBoxAttachment> (proc.apvts, id, box));
            addAndMakeVisible (box);
        }

        void addBar (juce::Slider& s, const juce::String& id)
        {
            s.setSliderStyle (juce::Slider::LinearBar);
            sliderAtts.push_back (std::make_unique<APVTS::SliderAttachment> (proc.apvts, id, s));
            addAndMakeVisible (s);
        }

        void addSpinner (juce::Slider& s, const juce::String& id)
        {
            s.setSliderStyle (juce::Slider::IncDecButtons);
            s.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 40, 24);
            sliderAtts.push_back (std::make_unique<APVTS::SliderAttachment> (proc.apvts, id, s));
            addAndMakeVisible (s);
        }

        void addToggle (juce::ToggleButton& b, const juce::String& text, const juce::String& id)
        {
            b.setButtonText (text);
            buttonAtts.push_back (std::make_unique<APVTS::ButtonAttachment> (proc.apvts, id, b));
            addAndMakeVisible (b);
        }

        void timerCallback() override
        {
            const int bars = proc.getBars();
            for (int i = 0; i < 4; ++i)
                pageBtns[(size_t) i].setEnabled (i < bars);

            if (grid.page >= bars) grid.page = bars - 1;

            const float pp = proc.getPlayPos();
            if (grid.follow && pp >= 0.0f)
                grid.page = juce::jlimit (0, bars - 1, (int) pp / proc.getStepsPerBar());

            pageBtns[(size_t) grid.page].setToggleState (true, juce::dontSendNotification);

            if (gridBox.getSelectedItemIndex() != proc.getGridRate())   // e.g. after a project was loaded
                gridBox.setSelectedItemIndex (proc.getGridRate(), juce::dontSendNotification);

            grid.repaint();
        }

        // ---- members (components first, attachments last) ----
        BeatWarpProcessor& proc;
        Brush brush;

        juce::ComboBox gridBox, stretchBox, sourceBox, divBox, rateBox, styleBox;
        juce::Slider barsSlider, mixSlider, gainSlider, decaySlider, gateSlider, smoothSlider, amountSlider;
        juce::Label gridLabel, barsLabel, mixLabel, outLabel, decayLabel, gateLabel, smoothLabel,
                    divLabel, rateLabel, pageLabel, amountLabel, hintLabel;
        juce::ToggleButton runBtn, followBtn;
        std::array<juce::TextButton, 5> brushBtns;
        std::array<juce::TextButton, 4> pageBtns;
        juce::TextButton randomBtn, clearBtn, defaultBtn;

        StepGrid grid;

        std::vector<std::unique_ptr<APVTS::ComboBoxAttachment>> comboAtts;
        std::vector<std::unique_ptr<APVTS::SliderAttachment>> sliderAtts;
        std::vector<std::unique_ptr<APVTS::ButtonAttachment>> buttonAtts;
    };
}

juce::AudioProcessorEditor* createBeatWarpEditor (BeatWarpProcessor& p)
{
    return new BeatWarpEditor (p);
}
