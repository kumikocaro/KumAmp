#pragma once

#include "Widgets.h"
#include "../Rig/RigChain.h"
#include "../Tuner/Tuner.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace kumamp
{
/**
    RIG: one complete rig in fixed pages instead of a free grid. PRE (gate, wah, comp,
    drive), AMP (three channels, each its own NAM model and knobs), CAB (cabinet, two mics,
    where the mic points, cuts) and POST (EQ, repeat, delay, reverb). A strip at the bottom
    shows the whole chain and jumps to its page; scenes and the tuner sit on top.

    It works on the grid's own blocks (see rig::find): changing a knob here changes it
    in the grid. "Armar rig" replaces the grid with the rig chain, undoable.
*/
class RigView final : public juce::Component, private juce::Timer
{
public:
    enum Page { Pre, Amp, Cab, Post, NumPages };

    RigView (GridEngine& engine, juce::AudioProcessorValueTreeState& parameters);
    ~RigView() override;

    std::function<void (int)> onSceneSelected;
    std::function<void (std::shared_ptr<ParamStore>, juce::Component&)> onBrowseTone3000;
    std::function<void (const juce::String&)> onMessage;

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

    void setPage (int page);
    int getPage() const noexcept { return page; }
    /** Replaces the grid with the rig chain. */
    bool buildRig();
    void selectChannel (int channel);
    int getActiveChannel() const;
    const rig::Rig& getRig() const noexcept { return rig; }
    void setTunerReading (const Tuner::Reading& reading);
    void setActiveScene (int scene, const juce::String& name);
    /** Re-reads the engine, as the timer does. */
    void refresh();

    class Module;
    class AmpPage;
    class CabPage;
    class ChainStrip;

private:
    void timerCallback() override;
    void rebuild();
    void layoutPage();

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    GridEngine& engine;
    juce::AudioProcessorValueTreeState& parameters;
    rig::Rig rig;
    int page = Amp;
    int shownVersion = -1;
    int shownChannel = -1;
    int activeScene = 0;
    juce::String sceneName;
    Tuner::Reading tuner;

    std::array<juce::TextButton, NumPages> pageButtons;
    std::array<juce::TextButton, 4> sceneButtons;
    juce::TextButton buildButton;
    juce::Slider inputKnob, outputKnob;
    std::unique_ptr<SliderAttachment> inputAttachment, outputAttachment;

    std::vector<std::unique_ptr<Module>> preModules, postModules;
    std::unique_ptr<AmpPage> ampPage;
    std::unique_ptr<CabPage> cabPage;
    std::unique_ptr<ChainStrip> strip;
    juce::Rectangle<int> topBar, pageArea, tunerArea;
};
} // namespace kumamp
