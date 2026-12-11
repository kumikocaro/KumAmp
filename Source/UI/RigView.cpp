#include "RigView.h"

#include "../DSP/Cab/FactoryCabs.h"
#include "../Graph/DSPBlock.h"

#include <algorithm>
#include <cmath>

namespace kumamp
{
namespace
{
    juce::String utf8 (const char* text) { return juce::String (juce::CharPointer_UTF8 (text)); }

    const juce::Colour kChannelColours[] { juce::Colour (0xff3f9c93), theme::warn, theme::accent };

    juce::Colour colourFor (BlockType type) { return theme::categoryColour (type); }

    void styleRotary (juce::Slider& s)
    {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        s.setColour (juce::Slider::trackColourId, theme::accent);
    }

    juce::String formatValue (const ParamInfo& p, float value)
    {
        const juce::String unit (p.unit);
        if (p.isDiscrete && unit.containsChar ('|'))
            return juce::StringArray::fromTokens (unit, "|", "")[juce::roundToInt (value - p.minValue)];
        const int decimals = ! p.isDiscrete && std::abs (value) < 10.0f ? 1 : 0;
        const auto number = juce::String (value, decimals);
        return unit.isEmpty() ? number : number + " " + unit;
    }

    juce::String fileTitle (const std::shared_ptr<ParamStore>& store, int slot)
    {
        if (auto* block = dynamic_cast<DSPBlock*> (store.get()))
        {
            const auto path = block->getFilePath (slot);
            if (path.empty())
                return {};
            if (cabs::isFactoryPath (path))
                return utf8 (cabs::displayName (path).c_str());
            return juce::File (juce::String (path)).getFileNameWithoutExtension();
        }
        return {};
    }

    void loadFile (const std::shared_ptr<ParamStore>& store, int slot, const std::string& path)
    {
        if (auto* block = dynamic_cast<DSPBlock*> (store.get()); block != nullptr && ! path.empty())
            block->loadFile (slot, path);
    }

    /** Where a factory mic sits on the speaker, as a fraction of its radius. */
    float micRadius (int mic)
    {
        if (mic < 0 || mic >= (int) cabs::mics().size())
            return 0.0f;
        const juce::String id (cabs::mics()[(size_t) mic].id);
        if (id == "din-borde")   return 0.72f;
        if (id == "cinta")       return 0.38f;
        if (id == "condensador") return 0.55f;
        return 0.0f;
    }

    int cabIndex (const char* id)
    {
        for (int c = 0; c < (int) cabs::cabinets().size(); ++c)
            if (juce::String (cabs::cabinets()[(size_t) c].id) == id)
                return c;
        return 0;
    }

    int micIndex (const char* id)
    {
        for (int m = 0; m < (int) cabs::mics().size(); ++m)
            if (juce::String (cabs::mics()[(size_t) m].id) == id)
                return m;
        return 0;
    }
} // namespace

//==============================================================================
/** A pedal / section card: title, on/off and its knobs, on a block's own values
    (or on the plugin's global parameters, for the gate). */
class RigView::Module final : public juce::Component
{
public:
    struct Knob { const char* paramId; const char* label; };   // label: UTF-8, nullptr = the param's name

    Module (const juce::String& titleText, juce::Colour colourToUse, std::shared_ptr<ParamStore> blockStore,
            const std::vector<Knob>& knobs, bool verticalSliders = false)
        : title (titleText), colour (colourToUse), store (std::move (blockStore)), vertical (verticalSliders)
    {
        if (store == nullptr)
            return;

        addAndMakeVisible (power);
        power.setTooltip ("Prender / apagar");
        power.onClick = [this] { store->setBypassed (! power.getToggleState()); repaint(); };

        for (const auto& k : knobs)
        {
            const int index = store->findParam (k.paramId);
            if (index < 0)
                continue;
            const auto& info = store->getParamInfo (index);
            auto control = std::make_unique<Control>();
            control->param = index;
            control->label = k.label != nullptr ? utf8 (k.label) : juce::String (info.name);
            auto& s = control->slider;
            if (vertical)
            {
                s.setSliderStyle (juce::Slider::LinearVertical);
                s.setColour (juce::Slider::trackColourId, colour);
            }
            else
            {
                styleRotary (s);
            }
            s.setRange (info.minValue, info.maxValue, info.isDiscrete ? 1.0 : 0.0);
            s.setDoubleClickReturnValue (true, info.defaultValue);
            s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            s.setValue (store->getParam (index), juce::dontSendNotification);
            auto* raw = control.get();
            s.onValueChange = [this, raw] { store->setParam (raw->param, (float) raw->slider.getValue()); repaint(); };
            addAndMakeVisible (s);
            controls.push_back (std::move (control));
        }
        sync();
    }

    /** The global gate: the plugin's own parameters. */
    Module (const juce::String& titleText, juce::Colour colourToUse, juce::AudioProcessorValueTreeState& apvts)
        : title (titleText), colour (colourToUse), global (true)
    {
        addAndMakeVisible (power);
        power.onClick = [this] { repaint(); };
        powerAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "gate_on", power);
        const std::pair<const char*, const char*> knobs[] { { "gate_threshold", "Umbral" }, { "gate_release", "Release" } };
        for (const auto& [id, label] : knobs)
        {
            auto control = std::make_unique<Control>();
            control->label = label;
            styleRotary (control->slider);
            control->slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            control->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, id, control->slider);
            control->slider.onValueChange = [this] { repaint(); };
            addAndMakeVisible (control->slider);
            controls.push_back (std::move (control));
        }
        controls[0]->format = [] (double v) { return juce::String (juce::roundToInt (v)) + " dB"; };
        controls[1]->format = [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; };
    }

    bool isOn() const { return global ? power.getToggleState() : (store != nullptr && ! store->isBypassed()); }
    ParamStore* getStore() const noexcept { return store.get(); }
    int getNumKnobs() const noexcept { return (int) controls.size(); }
    juce::Slider& getKnob (int index) { return controls[(size_t) index]->slider; }
    void setSubtitle (const juce::String& text) { if (text != subtitle) { subtitle = text; repaint(); } }

    void sync()
    {
        if (store == nullptr || global)
            return;
        const bool on = ! store->isBypassed();
        if (power.getToggleState() != on)
        {
            power.setToggleState (on, juce::dontSendNotification);
            repaint();
        }
        for (auto& c : controls)
        {
            if (! c->slider.isMouseButtonDown() && ! juce::approximatelyEqual ((float) c->slider.getValue(), store->getParam (c->param)))
            {
                c->slider.setValue (store->getParam (c->param), juce::dontSendNotification);
                repaint();
            }
            c->slider.setAlpha (on ? 1.0f : 0.45f);
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const bool on = isOn();
        g.setColour (theme::panel);
        g.fillRect (area);
        g.setColour (theme::border);
        g.drawRect (area, 1.0f);
        g.setColour (on ? colour : theme::border);
        g.fillRect (area.withHeight (5.0f));

        auto header = getLocalBounds().reduced (14, 0).withTrimmedTop (12).removeFromTop (32);
        g.setColour (theme::text.withAlpha (on ? 1.0f : 0.55f));
        g.setFont (theme::display (26.0f));
        g.drawText (title.toUpperCase(), header.withTrimmedRight (44), juce::Justification::centredLeft);
        if (subtitle.isNotEmpty())
        {
            g.setColour (theme::textDim);
            g.setFont (theme::mono (11.0f));
            g.drawText (subtitle.toUpperCase(), getLocalBounds().reduced (14, 0).withY (44).withHeight (16), juce::Justification::centredLeft);
        }

        if (store == nullptr && ! global)
        {
            g.setColour (theme::textDim);
            g.setFont (juce::FontOptions (15.0f));
            g.drawFittedText (utf8 ("No est\xc3\xa1" " en esta cadena. Arm\xc3\xa1" " el rig para tenerlo."),
                              getLocalBounds().reduced (16).withTrimmedTop (50), juce::Justification::centred, 3);
            return;
        }

        for (auto& c : controls)
        {
            const auto b = c->slider.getBounds();
            const auto value = c->format ? c->format (c->slider.getValue())
                                         : formatValue (store->getParamInfo (c->param), (float) c->slider.getValue());
            g.setColour (theme::text.withAlpha (on ? 1.0f : 0.5f));
            g.setFont (theme::mono (vertical ? 10.0f : 13.0f, true));
            if (vertical)
            {
                g.drawText (c->label, b.getX() - 6, b.getBottom() + 2, b.getWidth() + 12, 14, juce::Justification::centred);
            }
            else
            {
                g.drawText (value, b.getX() - 10, b.getBottom() - 2, b.getWidth() + 20, 16, juce::Justification::centred);
                g.setColour (theme::textDim);
                g.setFont (theme::mono (10.5f));
                g.drawText (c->label.toUpperCase(), b.getX() - 14, b.getBottom() + 14, b.getWidth() + 28, 14, juce::Justification::centred);
            }
        }
    }

    void resized() override
    {
        power.setBounds (getWidth() - 46, 12, 32, 32);
        auto area = getLocalBounds().reduced (14).withTrimmedTop (subtitle.isNotEmpty() || vertical ? 54 : 44);
        const int n = (int) controls.size();
        if (n == 0)
            return;

        if (vertical)
        {
            const int w = area.getWidth() / n;
            for (int i = 0; i < n; ++i)
                controls[(size_t) i]->slider.setBounds (area.getX() + i * w + w / 2 - 14, area.getY(), 28, area.getHeight() - 20);
            return;
        }

        // Two columns for four knobs in a narrow pedal, one row otherwise; as big as the card allows.
        const int columns = n > 3 && area.getWidth() < n * 120 ? (n + 1) / 2 : n;
        const int rows = (n + columns - 1) / columns;
        const int cellW = std::min (170, area.getWidth() / columns);
        const int cellH = std::min (190, area.getHeight() / rows);
        const int knob = std::clamp (std::min (cellW - 34, cellH - 52), 40, 104);
        const int top = area.getY() + (area.getHeight() - rows * cellH) / 2;
        for (int i = 0; i < n; ++i)
        {
            const int row = i / columns, col = i % columns;
            const int inRow = std::min (columns, n - row * columns);
            const int left = area.getX() + (area.getWidth() - inRow * cellW) / 2;
            controls[(size_t) i]->slider.setBounds (left + col * cellW + (cellW - knob) / 2,
                                                    top + row * cellH + (cellH - knob - 34) / 2, knob, knob);
        }
    }

private:
    struct Control
    {
        juce::Slider slider;
        juce::String label;
        int param = -1;
        std::function<juce::String (double)> format;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    juce::String title, subtitle;
    juce::Colour colour;
    std::shared_ptr<ParamStore> store;
    bool vertical = false, global = false;
    PowerButton power;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> powerAttachment;
    std::vector<std::unique_ptr<Control>> controls;
};

//==============================================================================
/** Three channel buttons over the amp's faceplate. */
class RigView::AmpPage final : public juce::Component
{
public:
    std::function<void (int)> onChannel;
    std::function<void (std::shared_ptr<ParamStore>, juce::Component&)> onBrowseTone3000;

    AmpPage()
    {
        for (int c = 0; c < rig::kNumChannels; ++c)
        {
            auto& b = channelButtons[(size_t) c];
            b.onClick = [this, c] { if (onChannel) onChannel (c); };
            b.setTooltip ("Canal " + juce::String (rig::channelName (c)));
            addChildComponent (b);
        }
        loadButton.setButtonText ("Cargar modelo");
        loadButton.setTooltip (utf8 ("Elegir un archivo .nam para este canal"));
        loadButton.onClick = [this] { chooseModel(); };
        tone3000Button.setButtonText ("TONE3000");
        tone3000Button.setTooltip ("Elegir un amp en tone3000.com y cargarlo en este canal");
        tone3000Button.setColour (juce::TextButton::buttonColourId, theme::accent.withAlpha (0.35f));
        tone3000Button.onClick = [this] { if (onBrowseTone3000 && amp != nullptr) onBrowseTone3000 (amp, tone3000Button); };
        // Attribution required by the TONE3000 API terms.
        credit.setFont (juce::FontOptions (12.0f), false, juce::Justification::centredLeft);
        credit.setColour (juce::HyperlinkButton::textColourId, theme::textDim);
        for (auto* c : std::initializer_list<juce::Component*> { &loadButton, &tone3000Button, &credit })
            addChildComponent (c);
    }

    void setRig (const rig::Rig& newRig)
    {
        rig = newRig;
        shownChannel = -1;
        sync();
    }

    void sync()
    {
        const int numChannels = rig.getNumChannels();
        const int channel = rig::activeChannel (rig);
        for (int c = 0; c < rig::kNumChannels; ++c)
        {
            auto& b = channelButtons[(size_t) c];
            b.setVisible (c < numChannels);
            b.setToggleState (c == channel, juce::dontSendNotification);
            b.setButtonText (numChannels > 1 ? juce::String (rig::channelName (c)).toUpperCase() : juce::String ("AMP"));
            b.setColour (juce::TextButton::buttonOnColourId, kChannelColours[c]);
            b.setColour (juce::TextButton::textColourOnId, theme::ink);
            b.setColour (juce::TextButton::buttonColourId, theme::panel);
        }

        if (channel != shownChannel || amp != rig.amps[(size_t) channel])
        {
            shownChannel = channel;
            amp = rig.amps[(size_t) channel];
            faceplate.reset();
            if (amp != nullptr)
            {
                faceplate = std::make_unique<Module> (numChannels > 1 ? juce::String (rig::channelName (channel)) : juce::String ("Amp"),
                                                      kChannelColours[numChannels > 1 ? channel : 2], amp,
                                                      std::vector<Module::Knob> { { "input", "Gain" }, { "bass", "Bass" }, { "mid", "Mid" },
                                                                                  { "treble", "Treble" }, { "presence", "Presence" }, { "output", "Master" } });
                addAndMakeVisible (*faceplate);
            }
            for (auto* c : std::initializer_list<juce::Component*> { &loadButton, &tone3000Button, &credit })
                c->setVisible (amp != nullptr);
            resized();
            repaint();
        }
        if (faceplate != nullptr)
        {
            faceplate->sync();
            const auto model = fileTitle (amp, 0);
            faceplate->setSubtitle (model.isEmpty() ? juce::String ("Sin modelo") : model);
        }
    }

    Module* getFaceplate() const noexcept { return faceplate.get(); }

    void paint (juce::Graphics& g) override
    {
        if (amp == nullptr)
        {
            g.setColour (theme::textDim);
            g.setFont (juce::FontOptions (17.0f));
            g.drawFittedText (utf8 ("No hay amplificador en esta cadena. Toc\xc3\xa1" " \xc2\xab" "Armar rig\xc2\xbb" " para empezar con tres canales."),
                              getLocalBounds().reduced (40), juce::Justification::centred, 3);
            return;
        }

        // The grille under the faceplate: rows of dots, lit in the channel's colour.
        const int channel = rig.getNumChannels() > 1 ? rig::activeChannel (rig) : 2;
        theme::drawCard (g, grille.toFloat());
        auto dots = grille.reduced (22, 20);
        g.setColour (kChannelColours[channel].withAlpha (0.55f));
        for (int y = dots.getY(); y < dots.getBottom(); y += 12)
            for (int x = dots.getX() + ((y / 12) % 2) * 6; x < dots.getRight(); x += 12)
                g.fillEllipse ((float) x, (float) y, 3.0f, 3.0f);
        auto label = grille.withSizeKeepingCentre (std::min (520, grille.getWidth() - 40), 70);
        g.setColour (theme::ink);
        g.fillRect (label);
        g.setColour (theme::bone);
        g.setFont (theme::display (52.0f));
        g.drawText ("KUMAMP", label, juce::Justification::centred);

        if (rig.getNumChannels() == 1)
        {
            g.setColour (theme::textDim);
            g.setFont (juce::FontOptions (14.0f));
            g.drawText (utf8 ("Una sola cabeza. Con \xc2\xab" "Armar rig\xc2\xbb" " ten\xc3\xa9" "s tres canales (Limpio, Crunch y Lead)."),
                        channelRow.withTrimmedLeft (150), juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        channelRow = area.removeFromTop (64);
        auto row = channelRow.reduced (0, 6);
        for (auto& b : channelButtons)
        {
            b.setBounds (row.removeFromLeft (180));
            row.removeFromLeft (10);
        }
        auto buttons = channelRow.removeFromRight (420).reduced (0, 12);
        credit.setBounds (buttons.removeFromRight (140));
        tone3000Button.setBounds (buttons.removeFromRight (120));
        buttons.removeFromRight (8);
        loadButton.setBounds (buttons.removeFromRight (140));

        area.removeFromTop (8);
        const auto plate = area.removeFromTop (std::max (230, area.getHeight() * 55 / 100));
        if (faceplate != nullptr)
            faceplate->setBounds (plate);
        area.removeFromTop (10);
        grille = area;
    }

private:
    void chooseModel()
    {
        auto* block = dynamic_cast<DSPBlock*> (amp.get());
        if (block == nullptr)
            return;
        chooser = std::make_unique<juce::FileChooser> ("Cargar modelo para " + juce::String (amp->getName()),
                                                       juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("KumAmp"),
                                                       juce::String (block->getFileSlotPattern (0)));
        std::weak_ptr<ParamStore> target = amp;
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [target] (const juce::FileChooser& fc)
                              {
                                  const auto file = fc.getResult();
                                  if (auto locked = target.lock(); locked != nullptr && file.existsAsFile())
                                      loadFile (locked, 0, file.getFullPathName().toStdString());
                              });
    }

    rig::Rig rig;
    std::shared_ptr<ParamStore> amp;
    int shownChannel = -1;
    std::array<juce::TextButton, rig::kNumChannels> channelButtons;
    juce::TextButton loadButton, tone3000Button;
    juce::HyperlinkButton credit { "Powered by TONE3000", juce::URL ("https://www.tone3000.com") };
    std::unique_ptr<Module> faceplate;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> channelRow, grille;
};

//==============================================================================
/** Cabinet, two mics and where mic A points on the speaker (click it: centre or edge). */
class RigView::CabPage final : public juce::Component
{
public:
    CabPage()
    {
        const auto& cabList = cabs::cabinets();
        for (int c = 0; c < (int) cabList.size(); ++c)
            cabBox.addItem (juce::String (cabList[(size_t) c].size) + " " + utf8 (cabList[(size_t) c].name), c + 1);
        cabBox.addItem ("IR propia", kOwnIrId);
        cabBox.setItemEnabled (kOwnIrId, false);
        micA.addItem ("IR propia", kOwnIrId);
        micA.setItemEnabled (kOwnIrId, false);
        micB.addItem ("Apagado", kOffId);
        for (int m = 0; m < (int) cabs::mics().size(); ++m)
        {
            micA.addItem (utf8 (cabs::mics()[(size_t) m].name), m + 1);
            micB.addItem (utf8 (cabs::mics()[(size_t) m].name), m + 1);
        }
        cabBox.onChange = [this] { if (! syncing) applyFactory(); };
        micA.onChange   = [this] { if (! syncing) applyFactory(); };
        micB.onChange   = [this] { if (! syncing) applyFactory(); };
        cabBox.setTooltip ("El gabinete: KumAmp trae los suyos, sin archivos");
        micA.setTooltip (utf8 ("El micr\xc3\xb3" "fono principal. En el parlante de la izquierda, toc\xc3\xa1" " el centro o el borde para moverlo"));
        micB.setTooltip (utf8 ("Un segundo micr\xc3\xb3" "fono para mezclar con el primero"));
        ownIrButton.setButtonText (utf8 ("IR propia\xe2\x80\xa6"));
        ownIrButton.setTooltip ("Cargar tu propio archivo de IR en el mic A");
        ownIrButton.onClick = [this] { chooseIr(); };
        for (auto* c : std::initializer_list<juce::Component*> { &cabBox, &micA, &micB, &ownIrButton })
            addChildComponent (c);
    }

    void setStore (std::shared_ptr<ParamStore> cabStore)
    {
        store = std::move (cabStore);
        knobs.reset();
        if (store != nullptr)
        {
            knobs = std::make_unique<Module> ("Gabinete", colourFor (BlockType::IrLoader), store,
                                              std::vector<Module::Knob> { { "level_a", "Mic A" }, { "level_b", "Mic B" },
                                                                          { "low_cut", "Low cut" }, { "high_cut", "High cut" } });
            addAndMakeVisible (*knobs);
        }
        for (auto* c : std::initializer_list<juce::Component*> { &cabBox, &micA, &micB, &ownIrButton })
            c->setVisible (store != nullptr);
        resized();
        sync();
    }

    void sync()
    {
        if (store == nullptr)
            return;
        if (knobs != nullptr)
            knobs->sync();

        auto* block = dynamic_cast<DSPBlock*> (store.get());
        const auto pathA = block != nullptr ? block->getFilePath (0) : std::string();
        const auto pathB = block != nullptr ? block->getFilePath (1) : std::string();
        int cab = -1, mic = -1, cabB = -1, mic2 = -1;
        const bool factoryA = cabs::parsePath (pathA, cab, mic);
        const bool factoryB = cabs::parsePath (pathB, cabB, mic2);
        const bool bOn = store->getParam (store->findParam ("enable_b")) > 0.5f;

        syncing = true;
        if (! cabBox.isPopupActive()) cabBox.setSelectedId (factoryA ? cab + 1 : kOwnIrId, juce::dontSendNotification);
        if (! micA.isPopupActive())   micA.setSelectedId (factoryA ? mic + 1 : kOwnIrId, juce::dontSendNotification);
        if (! micB.isPopupActive())   micB.setSelectedId (bOn && factoryB ? mic2 + 1 : kOffId, juce::dontSendNotification);
        syncing = false;

        const float radiusA = factoryA ? micRadius (mic) : -1.0f;
        const float radiusB = bOn && factoryB ? micRadius (mic2) : -1.0f;
        if (! juce::approximatelyEqual (radiusA, shownRadiusA) || ! juce::approximatelyEqual (radiusB, shownRadiusB) || pathA != shownPath)
        {
            shownRadiusA = radiusA;
            shownRadiusB = radiusB;
            shownPath = pathA;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        if (store == nullptr)
        {
            g.setColour (theme::textDim);
            g.setFont (juce::FontOptions (17.0f));
            g.drawFittedText (utf8 ("No hay gabinete en esta cadena. Toc\xc3\xa1" " \xc2\xab" "Armar rig\xc2\xbb" " para tenerlo."),
                              getLocalBounds().reduced (40), juce::Justification::centred, 3);
            return;
        }

        theme::drawCard (g, speakerCard.toFloat());
        const auto centre = speaker.getCentre().toFloat();
        const float r = (float) speaker.getWidth() * 0.5f;
        g.setColour (theme::panelRaised);
        g.fillEllipse (speaker.toFloat());
        g.setColour (theme::border);
        for (float f : { 1.0f, 0.86f, 0.66f, 0.46f })
            g.drawEllipse (juce::Rectangle<float> (r * 2 * f, r * 2 * f).withCentre (centre), 1.2f);
        g.setColour (theme::ink);
        g.fillEllipse (juce::Rectangle<float> (r * 0.5f, r * 0.5f).withCentre (centre));
        g.setColour (theme::border);
        g.drawEllipse (juce::Rectangle<float> (r * 0.5f, r * 0.5f).withCentre (centre), 1.0f);

        const auto drawMic = [&] (float radius, float angle, juce::Colour colour, const char* name)
        {
            if (radius < 0.0f)
                return;
            const auto at = centre + juce::Point<float> (std::cos (angle), std::sin (angle)) * (radius * r);
            g.setColour (colour.withAlpha (0.25f));
            g.fillEllipse (juce::Rectangle<float> (34.0f, 34.0f).withCentre (at));
            g.setColour (colour);
            g.fillEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (at));
            g.setFont (theme::mono (11.0f, true));
            g.drawText (name, juce::Rectangle<float> (60.0f, 16.0f).withCentre (at.translated (0.0f, 24.0f)), juce::Justification::centred);
        };
        drawMic (shownRadiusB, juce::MathConstants<float>::pi * 0.75f, theme::bone, "MIC B");
        drawMic (shownRadiusA, -juce::MathConstants<float>::pi * 0.25f, theme::accent, "MIC A");

        g.setColour (theme::textDim);
        g.setFont (theme::mono (11.0f));
        const auto hint = shownRadiusA < 0.0f ? juce::String ("IR PROPIA: ") + juce::File (juce::String (shownPath)).getFileName()
                                              : utf8 ("TOC\xc3\x81" " EL CENTRO O EL BORDE PARA MOVER EL MIC A");
        g.drawText (hint.toUpperCase(), speakerCard.reduced (14).removeFromBottom (18), juce::Justification::centred);

        g.setColour (theme::textDim);
        g.setFont (theme::mono (11.0f));
        for (auto [box, text] : { std::pair { &cabBox, "GABINETE" }, std::pair { &micA, "MIC A" }, std::pair { &micB, "MIC B" } })
            g.drawText (text, box->getBounds().translated (0, -18).withHeight (16), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        speakerCard = area.removeFromLeft (std::min (area.getHeight(), area.getWidth() / 2));
        speaker = speakerCard.reduced (40).withTrimmedBottom (10);
        speaker = speaker.withSizeKeepingCentre (std::min (speaker.getWidth(), speaker.getHeight()), std::min (speaker.getWidth(), speaker.getHeight()));
        area.removeFromLeft (14);

        auto controls = area.removeFromTop (96).withTrimmedTop (26);
        const int w = (controls.getWidth() - 3 * 10) / 4;
        cabBox.setBounds (controls.removeFromLeft (w + 60).withHeight (36));
        controls.removeFromLeft (10);
        micA.setBounds (controls.removeFromLeft (w - 20).withHeight (36));
        controls.removeFromLeft (10);
        micB.setBounds (controls.removeFromLeft (w - 20).withHeight (36));
        controls.removeFromLeft (10);
        ownIrButton.setBounds (controls.withHeight (36));
        area.removeFromTop (10);
        if (knobs != nullptr)
            knobs->setBounds (area);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (store == nullptr || ! speaker.contains (e.getPosition()))
            return;
        const float distance = e.position.getDistanceFrom (speaker.getCentre().toFloat()) / ((float) speaker.getWidth() * 0.5f);
        syncing = true;
        micA.setSelectedId (micIndex (distance < 0.4f ? "din-centro" : "din-borde") + 1, juce::dontSendNotification);
        if (cabBox.getSelectedId() == kOwnIrId)
            cabBox.setSelectedId (cabIndex ("4x12-moderno") + 1, juce::dontSendNotification);
        syncing = false;
        applyFactory();
    }

    Module* getKnobs() const noexcept { return knobs.get(); }

private:
    static constexpr int kOwnIrId = 1000, kOffId = 999;

    void applyFactory()
    {
        const int cab = cabBox.getSelectedId() - 1;
        if (cab < 0 || cab >= (int) cabs::cabinets().size())
            return;
        const int mic = micA.getSelectedId() == kOwnIrId ? micIndex ("din-centro") : micA.getSelectedId() - 1;
        loadFile (store, 0, cabs::pathFor (cab, mic));
        const bool bOn = micB.getSelectedId() != kOffId && micB.getSelectedId() > 0;
        if (bOn)
            loadFile (store, 1, cabs::pathFor (cab, micB.getSelectedId() - 1));
        if (const int p = store->findParam ("enable_b"); p >= 0)
            store->setParam (p, bOn ? 1.0f : 0.0f);
    }

    void chooseIr()
    {
        auto* block = dynamic_cast<DSPBlock*> (store.get());
        if (block == nullptr)
            return;
        chooser = std::make_unique<juce::FileChooser> ("Cargar IR", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                       juce::String (block->getFileSlotPattern (0)));
        std::weak_ptr<ParamStore> target = store;
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [target] (const juce::FileChooser& fc)
                              {
                                  const auto file = fc.getResult();
                                  if (auto locked = target.lock(); locked != nullptr && file.existsAsFile())
                                      loadFile (locked, 0, file.getFullPathName().toStdString());
                              });
    }

    std::shared_ptr<ParamStore> store;
    std::unique_ptr<Module> knobs;
    juce::ComboBox cabBox, micA, micB;
    juce::TextButton ownIrButton;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> speakerCard, speaker;
    float shownRadiusA = -2.0f, shownRadiusB = -2.0f;
    std::string shownPath;
    bool syncing = false;
};

//==============================================================================
/** The whole chain, left to right: click a block to go to its page, its corner to switch it. */
class RigView::ChainStrip final : public juce::Component
{
public:
    struct Item
    {
        juce::String name;
        std::shared_ptr<ParamStore> store;   // null + gate = the global gate
        int page;
        juce::Colour colour;
        bool gate = false;
    };

    std::function<void (int)> onPage;
    std::function<juce::String()> ampText;
    juce::RangedAudioParameter* gateParam = nullptr;
    int currentPage = Amp;

    void setItems (std::vector<Item> newItems) { items = std::move (newItems); repaint(); }
    int getNumItems() const noexcept { return (int) items.size(); }

    bool isOn (const Item& item) const
    {
        if (item.gate)
            return gateParam != nullptr && gateParam->getValue() > 0.5f;
        return item.store != nullptr && ! item.store->isBypassed();
    }

    void paint (juce::Graphics& g) override
    {
        const auto boxes = layout();
        g.setColour (theme::border);
        g.fillRect (0, getHeight() / 2, getWidth(), 1);
        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto& item = items[i];
            const auto box = boxes[i].toFloat();
            const bool present = item.gate || item.store != nullptr;
            const bool on = present && isOn (item);
            const bool here = item.page == currentPage;
            g.setColour (theme::panel);
            g.fillRect (box);
            g.setColour (here ? theme::bone : theme::border);
            g.drawRect (box, here ? 2.0f : 1.0f);
            g.setColour (on ? item.colour : theme::border);
            g.fillRect (box.withHeight (4.0f));
            if (present)
            {
                const auto led = powerArea (boxes[i]).toFloat();
                g.setColour (on ? item.colour : theme::panelRaised);
                g.fillEllipse (led);
            }
            g.setColour (theme::text.withAlpha (present ? (on ? 1.0f : 0.6f) : 0.3f));
            g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
            auto text = boxes[i].reduced (8, 6).withTrimmedTop (4);
            g.drawFittedText (item.name.toUpperCase(), text.removeFromTop (20).withTrimmedRight (14), juce::Justification::centredLeft, 1, 0.8f);
            g.setColour (theme::textDim);
            g.setFont (theme::mono (10.0f));
            const auto sub = item.page == Amp && ampText ? ampText() : juce::String (present ? (on ? "ON" : "OFF") : "-");
            g.drawFittedText (sub.toUpperCase(), text.removeFromTop (16), juce::Justification::centredLeft, 1, 0.8f);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        const auto boxes = layout();
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (! boxes[i].contains (e.getPosition()))
                continue;
            auto& item = items[i];
            if (powerArea (boxes[i]).expanded (6).contains (e.getPosition()))
            {
                if (item.gate && gateParam != nullptr)
                    gateParam->setValueNotifyingHost (gateParam->getValue() > 0.5f ? 0.0f : 1.0f);
                else if (item.store != nullptr)
                    item.store->setBypassed (! item.store->isBypassed());
                repaint();
                return;
            }
            if (onPage)
                onPage (item.page);
            return;
        }
    }

private:
    std::vector<juce::Rectangle<int>> layout() const
    {
        std::vector<juce::Rectangle<int>> out;
        const int n = std::max (1, (int) items.size());
        const int gap = 8;
        const int w = (getWidth() - gap * (n - 1)) / n;
        for (int i = 0; i < (int) items.size(); ++i)
            out.emplace_back (i * (w + gap), 0, w, getHeight());
        return out;
    }

    static juce::Rectangle<int> powerArea (juce::Rectangle<int> box) { return { box.getRight() - 18, box.getY() + 12, 10, 10 }; }

    std::vector<Item> items;
};

//==============================================================================
RigView::RigView (GridEngine& e, juce::AudioProcessorValueTreeState& p) : engine (e), parameters (p)
{
    const char* pageNames[] { "PRE", "AMP", "CAB", "POST" };
    for (int i = 0; i < NumPages; ++i)
    {
        auto& b = pageButtons[(size_t) i];
        b.setButtonText (pageNames[i]);
        b.setColour (juce::TextButton::buttonColourId, theme::panel);
        b.setColour (juce::TextButton::buttonOnColourId, theme::bone);
        b.setColour (juce::TextButton::textColourOnId, theme::ink);
        b.onClick = [this, i] { setPage (i); };
        addAndMakeVisible (b);
    }
    for (int i = 0; i < 4; ++i)
    {
        auto& b = sceneButtons[(size_t) i];
        b.setButtonText (juce::String::charToString ((juce::juce_wchar) ('A' + i)));
        b.setColour (juce::TextButton::buttonColourId, theme::panel);
        b.setColour (juce::TextButton::buttonOnColourId, theme::accent);
        b.setColour (juce::TextButton::textColourOnId, theme::ink);
        b.setTooltip ("Escena " + b.getButtonText());
        b.onClick = [this, i] { if (onSceneSelected) onSceneSelected (i); };
        addAndMakeVisible (b);
    }
    buildButton.setButtonText ("Armar rig");
    buildButton.setTooltip (utf8 ("Reemplaza la cadena del Grid por el rig: pre, tres canales de amp, gabinete y post. "
                                  "Tu amp y tu gabinete pasan al rig. Se puede deshacer."));
    buildButton.setColour (juce::TextButton::buttonColourId, theme::accent.withAlpha (0.35f));
    buildButton.onClick = [this] { buildRig(); };
    addChildComponent (buildButton);

    for (auto* knob : { &inputKnob, &outputKnob })
    {
        styleRotary (*knob);
        knob->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
        knob->setTextValueSuffix (" dB");
        addAndMakeVisible (*knob);
    }
    inputAttachment = std::make_unique<SliderAttachment> (parameters, "input_gain", inputKnob);
    outputAttachment = std::make_unique<SliderAttachment> (parameters, "output_gain", outputKnob);

    ampPage = std::make_unique<AmpPage>();
    ampPage->onChannel = [this] (int channel) { selectChannel (channel); };
    ampPage->onBrowseTone3000 = [this] (std::shared_ptr<ParamStore> store, juce::Component& source)
    {
        if (onBrowseTone3000)
            onBrowseTone3000 (std::move (store), source);
    };
    addChildComponent (*ampPage);
    cabPage = std::make_unique<CabPage>();
    addChildComponent (*cabPage);

    strip = std::make_unique<ChainStrip>();
    strip->gateParam = parameters.getParameter ("gate_on");
    strip->onPage = [this] (int newPage) { setPage (newPage); };
    strip->ampText = [this]
    {
        if (rig.getNumChannels() == 0)
            return juce::String ("-");
        const int channel = rig::activeChannel (rig);
        return rig.getNumChannels() > 1 ? juce::String (rig::channelName (channel)) : juce::String ("1 canal");
    };
    addAndMakeVisible (*strip);

    rebuild();
    setPage (Amp);
}

RigView::~RigView()
{
    stopTimer();
}

void RigView::visibilityChanged()
{
    if (isVisible())
    {
        refresh();
        startTimerHz (15);
    }
    else
    {
        stopTimer();
    }
}

void RigView::timerCallback()
{
    refresh();
}

void RigView::refresh()
{
    if (engine.getModelVersion() != shownVersion || rig::activeChannel (rig) != shownChannel)
        rebuild();
    for (auto* list : { &preModules, &postModules })
        for (auto& m : *list)
            m->sync();
    ampPage->sync();
    cabPage->sync();
    strip->repaint();
}

void RigView::rebuild()
{
    shownVersion = engine.getModelVersion();
    rig = rig::find (engine);
    shownChannel = rig::activeChannel (rig);

    preModules.clear();
    postModules.clear();
    using K = Module::Knob;
    preModules.push_back (std::make_unique<Module> ("Gate", colourFor (BlockType::NoiseGate), parameters));
    preModules.push_back (std::make_unique<Module> ("Wah", colourFor (BlockType::Wah), rig.wah,
                                                    std::vector<K> { { "position", "Posici\xc3\xb3" "n" }, { "resonance", "Resonancia" }, { "level", "Nivel" } }));
    preModules.push_back (std::make_unique<Module> ("Comp", colourFor (BlockType::Compressor), rig.comp,
                                                    std::vector<K> { { "threshold", "Umbral" }, { "ratio", "Ratio" }, { "attack", "Ataque" }, { "makeup", "Makeup" } }));
    preModules.push_back (std::make_unique<Module> ("Drive", colourFor (BlockType::Overdrive), rig.drive,
                                                    std::vector<K> { { "drive", "Drive" }, { "tone", "Tono" }, { "level", "Nivel" }, { "model", "Modelo" } }));

    postModules.push_back (std::make_unique<Module> ("EQ", colourFor (BlockType::GraphicEq), rig.eq,
                                                     std::vector<K> { { "b31", "31" }, { "b62", "62" }, { "b125", "125" }, { "b250", "250" }, { "b500", "500" },
                                                                      { "b1k", "1k" }, { "b2k", "2k" }, { "b4k", "4k" }, { "b8k", "8k" }, { "b16k", "16k" }, { "level", "Nivel" } },
                                                     true));
    postModules.push_back (std::make_unique<Module> ("Repeat", colourFor (BlockType::RepeatPercussion), rig.repeat,
                                                     std::vector<K> { { "rate", "Rate" }, { "decay", "Golpe" }, { "depth", "Depth" }, { "feedback", "Cortina" } }));
    postModules.push_back (std::make_unique<Module> ("Delay", colourFor (BlockType::AnalogDelay), rig.delay,
                                                     std::vector<K> { { "time", "Tiempo" }, { "feedback", "Feedback" }, { "mix", "Mezcla" } }));
    postModules.push_back (std::make_unique<Module> ("Reverb", colourFor (BlockType::PlateReverb), rig.reverb,
                                                     std::vector<K> { { "decay", "Decay" }, { "mix", "Mezcla" } }));
    for (auto* list : { &preModules, &postModules })
        for (auto& m : *list)
            addChildComponent (*m);

    ampPage->setRig (rig);
    cabPage->setStore (rig.cab);

    const auto amps = rig.amps[0];
    strip->setItems ({
        { "Gate",   nullptr,     Pre,  colourFor (BlockType::NoiseGate), true },
        { "Wah",    rig.wah,     Pre,  colourFor (BlockType::Wah) },
        { "Comp",   rig.comp,    Pre,  colourFor (BlockType::Compressor) },
        { "Drive",  rig.drive,   Pre,  colourFor (BlockType::Overdrive) },
        { "Amp",    rig.hasChannels() ? rig.amps[(size_t) rig::activeChannel (rig)] : amps, Amp, theme::accent },
        { "Cab",    rig.cab,     Cab,  colourFor (BlockType::IrLoader) },
        { "EQ",     rig.eq,      Post, colourFor (BlockType::GraphicEq) },
        { "Repeat", rig.repeat,  Post, colourFor (BlockType::RepeatPercussion) },
        { "Delay",  rig.delay,   Post, colourFor (BlockType::AnalogDelay) },
        { "Reverb", rig.reverb,  Post, colourFor (BlockType::PlateReverb) },
    });

    buildButton.setVisible (! rig.hasChannels());
    setPage (page);
}

void RigView::setPage (int newPage)
{
    page = std::clamp (newPage, 0, NumPages - 1);
    for (int i = 0; i < NumPages; ++i)
        pageButtons[(size_t) i].setToggleState (i == page, juce::dontSendNotification);
    for (auto& m : preModules)  m->setVisible (page == Pre);
    for (auto& m : postModules) m->setVisible (page == Post);
    ampPage->setVisible (page == Amp);
    cabPage->setVisible (page == Cab);
    strip->currentPage = page;
    strip->repaint();
    layoutPage();
}

bool RigView::buildRig()
{
    juce::String error;
    if (! rig::build (engine, &error))
    {
        if (onMessage)
            onMessage ("Error: no se pudo armar el rig (" + error + ")");
        return false;
    }
    rebuild();
    if (onSceneSelected)
        onSceneSelected (0);
    setPage (Amp);
    if (onMessage)
        onMessage (utf8 ("Rig armado: eleg\xc3\xad" " un modelo para cada canal. Se puede deshacer en el Grid."));
    return true;
}

void RigView::selectChannel (int channel)
{
    rig::selectChannel (rig, channel);
    refresh();
}

int RigView::getActiveChannel() const
{
    return rig::activeChannel (rig);
}

void RigView::setTunerReading (const Tuner::Reading& reading)
{
    if (reading.sequence == tuner.sequence && reading.valid == tuner.valid)
        return;
    tuner = reading;
    repaint (tunerArea);
}

void RigView::setActiveScene (int scene, const juce::String& name)
{
    if (scene == activeScene && name == sceneName)
        return;
    activeScene = scene;
    sceneName = name;
    for (int i = 0; i < 4; ++i)
        sceneButtons[(size_t) i].setToggleState (i == scene, juce::dontSendNotification);
    repaint (topBar);
}

void RigView::paint (juce::Graphics& g)
{
    g.fillAll (theme::background);
    g.setColour (theme::border);
    g.fillRect (topBar.getX(), topBar.getBottom() + 6, topBar.getWidth(), 1);

    // Scene name, next to the scene buttons.
    g.setColour (theme::text);
    g.setFont (theme::mono (13.0f, true));
    g.drawText (sceneName.toUpperCase(), sceneButtons[3].getBounds().withX (sceneButtons[3].getRight() + 12).withWidth (190),
                juce::Justification::centredLeft);

    // Tuner.
    auto t = tunerArea;
    g.setColour (theme::textDim);
    g.setFont (theme::mono (10.0f));
    g.drawText ("AFINADOR", t.removeFromLeft (70), juce::Justification::centredLeft);
    if (tuner.valid && tuner.midiNote >= 0)
    {
        const bool inTune = std::abs (tuner.cents) < 3.0f;
        g.setColour (inTune ? theme::good : theme::text);
        g.setFont (theme::display (30.0f));
        g.drawText (juce::MidiMessage::getMidiNoteName (tuner.midiNote, true, false, 4), t.removeFromLeft (52), juce::Justification::centred);
        auto bar = t.reduced (6, 18).toFloat();
        g.setColour (theme::border);
        g.fillRect (bar.withHeight (1.0f).withY (bar.getCentreY()));
        g.fillRect (juce::Rectangle<float> (1.0f, bar.getHeight()).withCentre (bar.getCentre()));
        const float x = bar.getCentreX() + bar.getWidth() * 0.5f * juce::jlimit (-1.0f, 1.0f, tuner.cents / 50.0f);
        g.setColour (inTune ? theme::good : theme::accent);
        g.fillRect (juce::Rectangle<float> (4.0f, bar.getHeight()).withCentre ({ x, bar.getCentreY() }));
    }
    else
    {
        g.setColour (theme::textDim);
        g.setFont (theme::display (30.0f));
        g.drawText ("-", t.removeFromLeft (52), juce::Justification::centred);
    }

    // Labels of the ends of the chain.
    g.setColour (theme::textDim);
    g.setFont (theme::mono (10.0f));
    g.drawText ("ENTRADA", inputKnob.getBounds().translated (0, -14).withHeight (12), juce::Justification::centred);
    g.drawText ("SALIDA", outputKnob.getBounds().translated (0, -14).withHeight (12), juce::Justification::centred);
}

void RigView::resized()
{
    auto area = getLocalBounds().reduced (16);
    topBar = area.removeFromTop (44);
    auto bar = topBar;
    for (auto& b : pageButtons)
    {
        b.setBounds (bar.removeFromLeft (96));
        bar.removeFromLeft (6);
    }
    bar.removeFromLeft (30);
    for (auto& b : sceneButtons)
    {
        b.setBounds (bar.removeFromLeft (44));
        bar.removeFromLeft (4);
    }
    buildButton.setBounds (bar.removeFromRight (130));
    bar.removeFromRight (16);
    tunerArea = bar.removeFromRight (290);

    area.removeFromTop (18);
    auto bottom = area.removeFromBottom (78);
    inputKnob.setBounds (bottom.removeFromLeft (84).withTrimmedTop (12));
    outputKnob.setBounds (bottom.removeFromRight (84).withTrimmedTop (12));
    strip->setBounds (bottom.reduced (12, 6));
    area.removeFromBottom (14);
    pageArea = area;
    layoutPage();
}

void RigView::layoutPage()
{
    if (pageArea.isEmpty())
        return;
    ampPage->setBounds (pageArea);
    cabPage->setBounds (pageArea);

    const auto row = [] (std::vector<std::unique_ptr<Module>>& modules, juce::Rectangle<int> area, int first, int count)
    {
        const int gap = 12;
        const int w = (area.getWidth() - gap * (count - 1)) / std::max (1, count);
        for (int i = 0; i < count; ++i)
            modules[(size_t) (first + i)]->setBounds (area.getX() + i * (w + gap), area.getY(), w, area.getHeight());
    };

    if (preModules.size() == 4)
    {
        auto area = pageArea;
        row (preModules, area, 0, 4);
    }
    if (postModules.size() == 4)
    {
        auto area = pageArea;
        const auto eqArea = area.removeFromTop (area.getHeight() * 45 / 100);
        postModules[0]->setBounds (eqArea);
        area.removeFromTop (12);
        row (postModules, area, 1, 3);
    }
}
} // namespace kumamp
