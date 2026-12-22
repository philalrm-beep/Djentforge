#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
using namespace juce;

// section : 0 ampli, 1 EQ, 2 chorus, 3 delay
struct Def { const char* id; const char* name; int section; float lo, hi, def; const char* unit; };
static const Def defs[] = {
    {"in","Entrée",0,-24,24,0," dB"}, {"gate","Gate",0,-90,-20,-55," dB"}, {"tight","Tight",0,0,10,5,""},
    {"push","Push",0,0,10,5,""}, {"gain","Gain",0,0,10,6,""}, {"bass","Bass",0,0,10,5,""},
    {"middle","Middle",0,0,10,5,""}, {"treble","Treble",0,0,10,5,""}, {"presence","Presence",0,0,10,5,""},
    {"supercut","Super Cut",0,0,10,3,""}, {"master","Master",0,-36,12,0," dB"}, {"out","Sortie",0,-24,24,-6," dB"},
    {"lowcut","Low cut",1,20,250,70," Hz"}, {"lomid","400 Hz",1,-12,12,-2," dB"},
    {"himid","1,6 kHz",1,-12,12,1," dB"}, {"hicut","High cut",1,3000,20000,12000," Hz"},
    {"chrate","Vitesse",2,0.1f,5,0.8f," Hz"}, {"chdepth","Profondeur",2,0,1,0.25f,""}, {"chmix","Mix",2,0,1,0.3f,""},
    {"dltime","Temps",3,40,1200,380," ms"}, {"dlfb","Feedback",3,0,0.9f,0.3f,""}, {"dlmix","Mix",3,0,1,0.2f,""}
};
static const char* switches[] = { "eqon", "chon", "dlon" };

static AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    for (auto& d : defs)
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{d.id, 1}, d.name,
              NormalisableRange<float>(d.lo, d.hi, 0.01f), d.def));
    for (int i = 0; i < 3; ++i)
        l.add(std::make_unique<AudioParameterBool>(ParameterID{switches[i], 1}, switches[i], i == 0));
    return l;
}

class Djent : public AudioProcessor
{
public:
    AudioProcessorValueTreeState state { *this, nullptr, "DjentForge", layout() };

    // Accordeur : signal d'entrée sous-échantillonné, lu par l'interface.
    static constexpr int ringSize = 2048;
    std::atomic<float> ring[ringSize] {};
    std::atomic<int> writePos { 0 };
    std::atomic<float> tunerRate { 12000.0f };
    std::atomic<bool> mute { false };

    Djent() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
                                              .withOutput("Out", AudioChannelSet::stereo(), true)) {}

    float v(const char* id) const { return state.getRawParameterValue(id)->load(); }

    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        return b.getMainOutputChannelSet() == AudioChannelSet::stereo()
            && (b.getMainInputChannelSet() == AudioChannelSet::mono()
             || b.getMainInputChannelSet() == AudioChannelSet::stereo());
    }

    void prepareToPlay(double rate, int block) override
    {
        sr = rate; maxBlock = jmax(1, block);
        step = jmax(1, roundToInt(sr / 12000.0));
        tunerRate = (float) (sr / step); acc = 0.0f; count = 0;
        for (auto& r : ring) r = 0.0f;
        dsp::ProcessSpec mono { sr, (uint32) maxBlock, 1 }, stereo { sr, (uint32) maxBlock, 2 };
        os.initProcessing((size_t) maxBlock); os.reset();
        setLatencySamples(roundToInt(os.getLatencyInSamples()));
        for (auto* g : { &inGain, &master, &outGain }) { g->prepare(mono); g->setRampDurationSeconds(0.02); }
        gate.prepare(mono); gate.setRatio(8.0f); gate.setAttack(1.0f); gate.setRelease(60.0f);
        conv.prepare(stereo); chorus.prepare(stereo); chorus.setCentreDelay(8.0f); chorus.setFeedback(0.0f);
        delay.setMaximumDelayInSamples((int) (sr * 1.3)); delay.prepare(stereo);
        time.reset(sr, 0.15); time.setCurrentAndTargetValue(v("dltime") * 0.001f * (float) sr);
        update();
        for (auto& f : pre) f.reset();
        for (auto& ch : post) for (auto& f : ch) f.reset();
    }
    void releaseResources() override {}

    void processBlock(AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        ScopedNoDenormals noDenormals;
        update();
        dsp::AudioBlock<float> all(buffer);
        for (size_t pos = 0; pos < all.getNumSamples(); pos += (size_t) maxBlock)
            render(all.getSubBlock(pos, jmin((size_t) maxBlock, all.getNumSamples() - pos)));
    }

    void loadIR(const File& f)
    {
        if (! f.existsAsFile()) return;
        AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(f));
        if (reader == nullptr) return;
        conv.loadImpulseResponse(f, dsp::Convolution::Stereo::yes, dsp::Convolution::Trim::yes, 0,
                                 dsp::Convolution::Normalise::yes);
        state.state.setProperty("ir", f.getFullPathName(), nullptr);
        hasIR = true;
    }
    void clearIR() { hasIR = false; state.state.removeProperty("ir", nullptr); }
    String irName() const
    {
        auto p = state.state.getProperty("ir").toString();
        if (p.isEmpty()) return "Aucune IR (simulation de baffle interne)";
        return File(p).existsAsFile() ? File(p).getFileName() : "IR introuvable : " + File(p).getFileName();
    }

    void getStateInformation(MemoryBlock& m) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary(*xml, m);
    }
    void setStateInformation(const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary(data, size))
        {
            state.replaceState(ValueTree::fromXml(*xml));
            hasIR = false;
            loadIR(File(state.state.getProperty("ir").toString()));
        }
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "DjentForge"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 5.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}

private:
    using Coef = dsp::IIR::ArrayCoefficients<float>;
    double sr = 44100; int maxBlock = 512;
    int step = 4, count = 0; float acc = 0.0f;
    std::atomic<bool> hasIR { false };
    dsp::Gain<float> inGain, master, outGain;
    dsp::NoiseGate<float> gate;
    dsp::Oversampling<float> os { 1, 2, dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true };
    dsp::IIR::Filter<float> pre[4];      // tight, push, inter-étage HP, inter-étage LP
    dsp::IIR::Filter<float> post[2][11]; // tonalité 0-4, baffle 5-6, EQ 7-10
    dsp::Convolution conv;
    dsp::Chorus<float> chorus;
    dsp::DelayLine<float, dsp::DelayLineInterpolationTypes::Linear> delay;
    SmoothedValue<float> time;

    void update()
    {
        auto db = [](float x) { return Decibels::decibelsToGain(x); };
        inGain.setGainDecibels(v("in")); master.setGainDecibels(v("master")); outGain.setGainDecibels(v("out"));
        gate.setThreshold(v("gate"));
        const double hr = sr * 4.0;
        *pre[0].coefficients = Coef::makeHighPass(sr, 30.0f + v("tight") * 37.0f, 0.707f);
        *pre[1].coefficients = Coef::makePeakFilter(sr, 800.0f, 0.6f, db(v("push") * 1.2f));
        *pre[2].coefficients = Coef::makeHighPass(hr, 140.0f, 0.707f);
        *pre[3].coefficients = Coef::makeLowPass(hr, 9000.0f, 0.707f);
        auto set = [this](int i, const std::array<float, 6>& c)
        {
            *post[0][i].coefficients = c;
            post[1][i].coefficients = post[0][i].coefficients;
        };
        set(0, Coef::makeLowShelf(sr, 130.0f, 0.707f, db((v("bass") - 5) * 2.4f)));
        set(1, Coef::makePeakFilter(sr, 650.0f, 0.8f, db((v("middle") - 5) * 2.4f)));
        set(2, Coef::makeHighShelf(sr, 2500.0f, 0.707f, db((v("treble") - 5) * 2.0f)));
        set(3, Coef::makePeakFilter(sr, 4500.0f, 0.7f, db((v("presence") - 5) * 2.0f)));
        set(4, Coef::makeLowPass(sr, 18000.0f * std::pow(0.25f, v("supercut") * 0.1f), 0.707f));
        set(5, Coef::makeHighPass(sr, 80.0f, 0.9f));
        set(6, Coef::makeLowPass(sr, 5000.0f, 0.8f));
        set(7, Coef::makeHighPass(sr, v("lowcut"), 0.707f));
        set(8, Coef::makePeakFilter(sr, 400.0f, 1.0f, db(v("lomid"))));
        set(9, Coef::makePeakFilter(sr, 1600.0f, 1.0f, db(v("himid"))));
        set(10, Coef::makeLowPass(sr, jmin(v("hicut"), (float) sr * 0.45f), 0.707f));
        chorus.setRate(v("chrate")); chorus.setDepth(v("chdepth")); chorus.setMix(v("chmix"));
        time.setTargetValue(v("dltime") * 0.001f * (float) sr);
    }

    void render(dsp::AudioBlock<float> io)
    {
        // La guitare est prise sur le canal gauche, l'ampli travaille en mono.
        auto mono = io.getSingleChannelBlock(0);
        const int n = (int) io.getNumSamples();
        auto* x = mono.getChannelPointer(0);
        for (int i = 0; i < n; ++i)
        {
            acc += x[i];
            if (++count >= step)
            {
                const int w = writePos.load();
                ring[w] = acc / (float) step;
                writePos = (w + 1) % ringSize;
                acc = 0.0f; count = 0;
            }
        }
        inGain.process(dsp::ProcessContextReplacing<float>(mono));
        for (int i = 0; i < n; ++i)
            x[i] = pre[1].processSample(pre[0].processSample(gate.processSample(0, x[i])));

        const float g = v("gain") * 0.1f;
        const float d1 = Decibels::decibelsToGain(6.0f + 28.0f * g + v("push") * 0.8f);
        const float d2 = Decibels::decibelsToGain(4.0f + 20.0f * g);
        auto up = os.processSamplesUp(mono);
        auto* u = up.getChannelPointer(0);
        for (size_t i = 0; i < up.getNumSamples(); ++i)
        {
            float a = std::tanh(d1 * u[i] + 0.15f) - std::tanh(0.15f); // écrêtage asymétrique
            a = pre[3].processSample(pre[2].processSample(a));
            u[i] = 0.3f * std::tanh(d2 * a);
        }
        os.processSamplesDown(mono);

        for (int i = 0; i < n; ++i)
            for (int f = 0; f < 5; ++f) x[i] = post[0][f].processSample(x[i]);
        master.process(dsp::ProcessContextReplacing<float>(mono));
        io.getSingleChannelBlock(1).copyFrom(mono);

        if (hasIR) conv.process(dsp::ProcessContextReplacing<float>(io));

        const bool cab = ! hasIR, eq = v("eqon") > 0.5f;
        for (int c = 0; c < 2; ++c)
        {
            auto* s = io.getChannelPointer((size_t) c);
            for (int i = 0; i < n; ++i)
            {
                if (cab) s[i] = post[c][6].processSample(post[c][5].processSample(s[i]));
                if (eq) for (int f = 7; f < 11; ++f) s[i] = post[c][f].processSample(s[i]);
            }
        }
        if (v("chon") > 0.5f) chorus.process(dsp::ProcessContextReplacing<float>(io));

        const bool on = v("dlon") > 0.5f;
        const float fb = v("dlfb"), mix = v("dlmix");
        for (int i = 0; i < n; ++i)
        {
            const float t = time.getNextValue();
            for (int c = 0; c < 2; ++c)
            {
                auto* s = io.getChannelPointer((size_t) c);
                const float wet = delay.popSample(c, t);
                delay.pushSample(c, on ? s[i] + wet * fb : 0.0f);
                if (on) s[i] += wet * mix;
            }
        }
        outGain.process(dsp::ProcessContextReplacing<float>(io));
        if (mute) io.clear();
    }
};

static const Colour bg(0xff17131f), panel(0xff241e31), ink(0xffeee8f7), accent(0xffffb13d);

struct Look : LookAndFeel_V4
{
    Look()
    {
        setColour(Slider::textBoxTextColourId, ink);
        setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour(Label::textColourId, ink);
        setColour(ToggleButton::textColourId, ink);
        setColour(ToggleButton::tickColourId, accent);
        setColour(TextButton::buttonColourId, panel.brighter(0.2f));
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider&) override
    {
        auto c = Rectangle<int>(x, y, w, h).toFloat().getCentre();
        const float r = jmin(w, h) * 0.5f - 5.0f, a = a0 + pos * (a1 - a0);
        Path back, arc;
        back.addCentredArc(c.x, c.y, r, r, 0, a0, a1, true);
        arc.addCentredArc(c.x, c.y, r, r, 0, a0, a, true);
        g.setColour(bg); g.strokePath(back, PathStrokeType(4.0f));
        g.setColour(accent); g.strokePath(arc, PathStrokeType(4.0f));
        g.setColour(Colour(0xff0d0a12)); g.fillEllipse(Rectangle<float>(r * 1.5f, r * 1.5f).withCentre(c));
        g.setColour(ink); g.drawLine({ c.getPointOnCircumference(r * 0.3f, a), c.getPointOnCircumference(r * 0.7f, a) }, 3.0f);
    }
};

// Détection de hauteur (méthode YIN), d'environ 27 Hz à 1 kHz.
class Tuner : public Component, private Timer
{
    Djent& p;
    float freq = 0.0f;

    void timerCallback() override
    {
        constexpr int size = Djent::ringSize, window = 1024;
        float x[size];
        const int start = p.writePos.load();
        float energy = 0.0f;
        for (int i = 0; i < size; ++i)
        {
            x[i] = p.ring[(start + i) % size].load();
            energy += x[i] * x[i];
        }
        const float rate = p.tunerRate.load();
        const int lo = jmax(2, (int) (rate / 1000.0f)), hi = jmin(size - window - 1, (int) (rate / 27.0f));
        float d[size - window] {};
        float sum = 0.0f;
        for (int t = 1; t <= hi; ++t)
        {
            float diff = 0.0f;
            for (int i = size - window - hi; i < size - hi; ++i)
                diff += (x[i] - x[i + t]) * (x[i] - x[i + t]);
            sum += diff;
            d[t] = sum > 0.0f ? diff * (float) t / sum : 1.0f;
        }
        float found = 0.0f;
        if (std::sqrt(energy / size) > 0.003f)
            for (int t = lo; t < hi; ++t)
                if (d[t] < 0.15f)
                {
                    while (t + 1 < hi && d[t + 1] < d[t]) ++t;
                    const float den = d[t - 1] - 2.0f * d[t] + d[t + 1];
                    const float shift = den != 0.0f ? 0.5f * (d[t - 1] - d[t + 1]) / den : 0.0f;
                    found = rate / ((float) t + shift);
                    break;
                }
        freq = found;
        repaint();
    }

public:
    Tuner(Djent& proc) : p(proc) { startTimerHz(15); }

    void paint(Graphics& g) override
    {
        static const char* notes[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        auto r = getLocalBounds().toFloat();
        g.setColour(panel); g.fillRoundedRectangle(r, 8.0f);
        auto left = r.removeFromLeft(110.0f), right = r.removeFromRight(110.0f);
        auto bar = r.reduced(10.0f, 0.0f);
        const float mid = bar.getCentreX(), y = bar.getCentreY();
        g.setColour(ink.withAlpha(0.3f));
        for (int c = -50; c <= 50; c += 10)
            g.fillRect(mid + c * 0.01f * bar.getWidth() - 1.0f, y - (c == 0 ? 24.0f : 10.0f), 2.0f, c == 0 ? 48.0f : 20.0f);
        if (freq <= 0.0f)
        {
            g.setFont(FontOptions(22.0f)); g.drawText("Accordeur", left, Justification::centred);
            return;
        }
        const float midi = 69.0f + 12.0f * std::log2(freq / 440.0f);
        const int note = roundToInt(midi);
        const float cents = (midi - (float) note) * 100.0f;
        g.setColour(std::abs(cents) < 4.0f ? Colour(0xff55e08a) : accent);
        g.fillRoundedRectangle(mid + cents * 0.01f * bar.getWidth() - 4.0f, y - 26.0f, 8.0f, 52.0f, 3.0f);
        g.setFont(FontOptions(42.0f, Font::bold));
        g.drawText(String(notes[note % 12]) + String(note / 12 - 1), left, Justification::centred);
        g.setColour(ink); g.setFont(FontOptions(18.0f));
        g.drawText(String(freq, 1) + " Hz", right, Justification::centred);
    }
};

class Editor : public AudioProcessorEditor
{
    struct Body : Component
    {
        void paint(Graphics& g) override
        {
            g.fillAll(bg);
            g.setColour(panel);
            for (auto r : { Rectangle<int>(12, 56, 936, 270), {12, 338, 370, 170}, {394, 338, 272, 170}, {678, 338, 270, 170} })
                g.fillRoundedRectangle(r.toFloat(), 8.0f);
            g.setColour(accent); g.setFont(FontOptions(28.0f, Font::bold));
            g.drawText("DjentForge", 16, 10, 300, 36, Justification::centredLeft);
            g.setColour(ink); g.setFont(FontOptions(26.0f, Font::bold | Font::italic));
            g.drawText("PhilP", 644, 10, 300, 36, Justification::centredRight);
        }
    };
    Djent& p;
    Look look;
    Body body;
    Tuner tuner;
    ToggleButton muteButton { "Muet" };
    OwnedArray<Slider> knobs;
    OwnedArray<Label> names;
    ToggleButton toggles[3] { ToggleButton("EQ"), ToggleButton("Chorus"), ToggleButton("Delay") };
    OwnedArray<AudioProcessorValueTreeState::SliderAttachment> sa;
    OwnedArray<AudioProcessorValueTreeState::ButtonAttachment> ba;
    TextButton load { "Charger une IR" }, clear { "Retirer" };
    Label ir;
    std::unique_ptr<FileChooser> chooser;

public:
    Editor(Djent& proc) : AudioProcessorEditor(proc), p(proc), tuner(proc)
    {
        setLookAndFeel(&look);
        addAndMakeVisible(body);
        int index[4] {};
        for (auto& d : defs)
        {
            auto* s = knobs.add(new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow));
            auto* l = names.add(new Label({}, String::fromUTF8(d.name)));
            body.addAndMakeVisible(s); body.addAndMakeVisible(l);
            sa.add(new AudioProcessorValueTreeState::SliderAttachment(p.state, d.id, *s));
            s->setDoubleClickReturnValue(true, d.def);
            const String unit = d.unit;
            s->textFromValueFunction = [unit](double x) { return String(x, std::abs(x) >= 100 ? 0 : 1) + unit; };
            s->updateText();
            l->setJustificationType(Justification::centred);
            const int i = index[d.section]++;
            Rectangle<int> r;
            if (d.section == 0)      r = { 24 + (i % 6) * 152, 64 + (i / 6) * 130, 152, 126 };
            else if (d.section == 1) r = { 16 + i * 90, 374, 92, 122 };
            else if (d.section == 2) r = { 398 + i * 88, 374, 88, 122 };
            else                     r = { 681 + i * 88, 374, 88, 122 };
            l->setBounds(r.removeFromTop(20)); s->setBounds(r);
        }
        const int tx[] = { 24, 406, 690 };
        for (int i = 0; i < 3; ++i)
        {
            body.addAndMakeVisible(toggles[i]); toggles[i].setBounds(tx[i], 344, 120, 26);
            ba.add(new AudioProcessorValueTreeState::ButtonAttachment(p.state, switches[i], toggles[i]));
        }
        body.addAndMakeVisible(load); body.addAndMakeVisible(clear); body.addAndMakeVisible(ir);
        load.setBounds(12, 520, 150, 32); clear.setBounds(170, 520, 90, 32); ir.setBounds(272, 520, 670, 32);
        ir.setText(p.irName(), dontSendNotification);
        load.onClick = [this]
        {
            chooser = std::make_unique<FileChooser>("Choisir une IR", File(), "*.wav;*.aif;*.aiff");
            chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                [this](const FileChooser& fc)
                {
                    p.loadIR(fc.getResult());
                    ir.setText(p.irName(), dontSendNotification);
                });
        };
        clear.onClick = [this] { p.clearIR(); ir.setText(p.irName(), dontSendNotification); };
        body.addAndMakeVisible(tuner); tuner.setBounds(12, 564, 836, 84);
        body.addAndMakeVisible(muteButton); muteButton.setBounds(862, 592, 86, 28);
        muteButton.onClick = [this] { p.mute = muteButton.getToggleState(); };
        body.setBounds(0, 0, 960, 660);
        setResizable(true, true);
        setResizeLimits(720, 495, 1440, 990);
        getConstrainer()->setFixedAspectRatio(960.0 / 660.0);
        setSize(960, 660);
    }
    ~Editor() override { p.mute = false; setLookAndFeel(nullptr); }
    void resized() override { body.setTransform(AffineTransform::scale((float) getWidth() / 960.0f)); }
};

AudioProcessorEditor* Djent::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Djent(); }
